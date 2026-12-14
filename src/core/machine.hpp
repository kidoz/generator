/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Machine - the complete emulated hardware aggregate.
 *
 * Owns the 68K, its bus, and the VDP, plus the Z80 address space (RAM,
 * YM2612, bank latch, PSG) and IO chip behaviour needed by 68K boot
 * code. The master-clock scheduler runs here: the 68K steps
 * instruction-by-instruction, each bus cycle advancing sibling domains
 * by master ticks through MasterClockSink; the VDP field counter defines
 * the frame.
 *
 * The seams below are the stable contract between the devices. */

#pragma once

#include "interfaces/audio_backend.hpp"
#include "interfaces/video_backend.hpp"
#include "interfaces/logger.hpp"
#include "state_error.hpp"

#include "bus/m68k_bus.hpp"
#include "emulator_machine.hpp"
#include "m68k/m68k.hpp"
#include "vdp/vdp.hpp"
#include "z80/z80.hpp"

#include "audio/ym3438.hpp"

#include "generator.h" /* t_cartinfo */

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace generator {

class SegaCd;
class X32;

class Machine : public EmulatorMachine,
                private BusDevices,
                private MasterClockSink {
public:
  Machine(std::unique_ptr<IAudioBackend> audio,
          std::unique_ptr<IVideoBackend> video,
          std::shared_ptr<ILogger> logger);
  Machine(IAudioBackend *audio, IVideoBackend *video,
          std::shared_ptr<ILogger> logger);

  ~Machine() override;

  Machine(const Machine &) = delete;
  Machine &operator=(const Machine &) = delete;
  Machine(Machine &&) = delete;
  Machine &operator=(Machine &&) = delete;

  // --- ROM handling ---

  std::expected<void, std::string> load_rom(std::string_view filename);
  std::expected<void, std::string>
  load_rom_mem(std::span<const uint8_t> rom_data,
               std::string_view filename = {});
  std::expected<void, StateError> unload_rom() override;
  bool rom_loaded() const;

  // --- Emulation ---

  void reset();
  void soft_reset();
  void run_frame();

  // --- Save states (format v3) ---

  std::expected<void, StateError> save_state(std::string_view filename);
  std::expected<void, StateError> load_state(std::string_view filename);
  /* The bytes save_state() would write, including the checksum. Slot
   * metadata is the free-path value, not a numbered slot. */
  std::expected<std::vector<uint8_t>, StateError> capture_state();

  /* Per-ROM slots under the user data directory. Slots are 0-9. */
  std::expected<void, StateError> save_state_slot(int slot);
  std::expected<void, StateError> load_state_slot(int slot);
  /* File mtime of the slot, or 0 when the slot does not exist. */
  time_t state_slot_date(int slot) const;

  /* Battery SRAM for the loaded cartridge. The file lives beside the
   * save-state slots at <data>/generator/states/<rom-id>/battery.sram.
   * Insertion loads it; a write flushes it at the end of the frame, and
   * cartridge changes and destruction flush it as well. */
  std::expected<void, StateError> save_sram();
  std::expected<void, StateError> load_sram();

  // --- Input (3-button protocol plus the 6-button TH burst) ---

  void set_input(int player, unsigned int up, unsigned int down,
                 unsigned int left, unsigned int right, unsigned int start,
                 unsigned int a, unsigned int b, unsigned int c, unsigned int x,
                 unsigned int y, unsigned int z, unsigned int mode);

  // --- Video mode ---

  void set_video_mode(int pal, int autodetect);
  int video_mode() const;
  unsigned int framerate() const;
  void screen_size(int *width, int *height) const;

  // --- Information ---

  void attach_sega_cd(std::unique_ptr<SegaCd> sega_cd);
  void attach_x32(std::unique_ptr<X32> x32);
  void attach_x32_cartridge(std::span<const uint8_t> master_boot,
                            std::span<const uint8_t> slave_boot);
  SystemKind system_kind() const override
  {
    return m_x32 && m_sega_cd ? SystemKind::SegaCdX32
           : m_x32            ? SystemKind::X32
           : m_sega_cd        ? SystemKind::SegaCd
                              : SystemKind::MegaDrive;
  }
  SegaCd *sega_cd_debug()
  {
    return m_sega_cd.get();
  }
  X32 *x32_debug()
  {
    flush_x32();
    return m_x32.get();
  }
  const t_cartinfo *rom_info() const;
  const char *rom_name() const;
  void set_debug(int enabled);
  void set_loglevel(int level);
  unsigned int frame_count() const;

  // --- Diagnostics ---

  /* Z80-RAM write log, one line per write (either master), formatted
   * "master_clocks addr data" for cross-core comparison. */
  void debug_log_zram_to(const char *path);

  const M68k::Fault &cpu_fault() const
  {
    return m_cpu.fault();
  }
  const M68k &cpu() const
  {
    return m_cpu;
  }
  /* Debug/diagnostic seam (cross-core comparisons): mutable CPU access. */
  M68k &cpu_debug()
  {
    return m_cpu;
  }
  const Z80Bus &z80_bus_debug() const
  {
    return m_z80bus;
  }
  const Z80Chip &z80_debug() const
  {
    return m_z80;
  }
  const Vdp &vdp() const
  {
    return m_vdp;
  }
  uint64_t master_clock() const
  {
    return m_mclk_total;
  }
  bool halted() const
  {
    return m_halted;
  }
  /* Debug/diagnostic seam (tests, cross-core comparisons): IO chip
     register access without a CPU driving the bus, and raw scheduler
     time for protocol timeout tests. */
  uint16_t io_debug_read(uint32_t addr)
  {
    return io_read(addr, true, true);
  }
  void io_debug_write(uint32_t addr, uint16_t data)
  {
    io_write(addr, data, true, true);
  }
  void debug_advance_mclk(uint64_t ticks)
  {
    advance_mclk(ticks);
    flush_x32();
  }

  // --- Backends ---

  IAudioBackend &audio() const
  {
    return *m_audio;
  }
  IVideoBackend &video() const
  {
    return *m_video;
  }
  ILogger &logger() const
  {
    return *m_logger;
  }

private:
  // BusDevices
  uint16_t vdp_read(uint32_t addr, bool upper, bool lower) override;
  void vdp_write(uint32_t addr, uint16_t data, bool upper, bool lower) override;
  uint16_t io_read(uint32_t addr, bool upper, bool lower) override;
  void io_write(uint32_t addr, uint16_t data, bool upper, bool lower) override;
  uint16_t z80_read(uint32_t addr, bool upper, bool lower) override;
  void z80_write(uint32_t addr, uint16_t data, bool upper, bool lower) override;
  void interrupt_ack(int level) override;

  // MasterClockSink
  void advance_68k_clocks(uint64_t clocks) override;
  void advance_mclk(uint64_t ticks);
  void flush_x32();

  void parse_rom_header();
  void update_expansion_bus();
  void update_pad_th(int port, bool th);
  uint16_t read_port(int port);
  void emit_audio_sample();
  void flush_audio();
  void power_on();           /* reset hold + vector fetch */
  void finish_frame_video(); /* emit the field through the video seam */
  void halt(const char *why);

  /* Identity of the loaded ROM, used for the per-ROM slot directory. */
  uint64_t rom_id() const;
  std::filesystem::path rom_state_dir() const;
  std::filesystem::path state_slot_path(int slot) const;
  std::filesystem::path readable_slot_path(int slot) const;
  std::filesystem::path battery_path() const;
  std::span<uint8_t> battery_ram();
  void clear_battery_dirty();
  std::expected<void, StateError> flush_battery() override;
  std::expected<std::vector<uint8_t>, StateError> capture_state(int slot);
  std::expected<void, StateError> save_state_impl(std::string_view filename,
                                                  int slot);
  static constexpr int kStateSlotCount = 10;

  struct FileCloser {
    void operator()(std::FILE *f) const
    {
      std::fclose(f);
    }
  };
  std::unique_ptr<std::FILE, FileCloser> m_zram_log;

  std::unique_ptr<IAudioBackend> m_owned_audio;
  std::unique_ptr<IVideoBackend> m_owned_video;
  IAudioBackend *m_audio;
  IVideoBackend *m_video;
  std::shared_ptr<ILogger> m_logger;

  /* The master crystals: 53.693175 MHz NTSC, 53.203424 MHz PAL. One
   * emulated second advances exactly this many master clocks (3420 per
   * line, 262-line NTSC fields at 59.92 Hz, 313-line PAL fields at
   * 49.70 Hz), keeping the audio sample stream locked to the emulated
   * field rather than to nominal 60/50 — the field-count approximations
   * that preceded this ran the PAL pitch ~0.3% low. */
  static constexpr uint64_t kMclkPerSecondNtsc = 53693175;
  static constexpr uint64_t kMclkPerSecondPal = 53203424;
  static constexpr int32_t kFmGain = 3;     /* +9.5 dB */
  static constexpr int32_t kPsgGainDiv = 5; /* -14.0 dB */
  static constexpr int64_t kMaxMix = 32768 * kFmGain + 32768 / kPsgGainDiv;

  std::vector<uint8_t> m_rom;
  uint64_t m_rom_id = 0;
  t_cartinfo m_cartinfo{};
  std::array<char, 128> m_leafname{};

  std::unique_ptr<SegaCd> m_sega_cd;
  std::unique_ptr<X32> m_x32;
  M68kBus m_bus;
  M68k m_cpu;
  Vdp m_vdp;
  Z80Bus m_z80bus;
  Z80Chip m_z80;

  std::array<uint8_t, 0x10000> m_ram{};
  std::array<uint8_t, 7> m_io_ctrl{}; /* direction registers A/B/C */
  std::array<uint8_t, 3> m_io_data{}; /* data output latches A/B/C */
  bool m_z80_busreq = false;
  struct InputState {
    /* Atomic because the UI thread writes these from key and gamepad
     * events while the emulation thread reads them mid-frame; each line
     * is independent, so relaxed ordering is enough. */
    std::atomic<unsigned int> up{0}, down{0}, left{0}, right{0}, start{0}, a{0},
        b{0}, c{0};
    std::atomic<unsigned int> x{0}, y{0}, z{0}, mode{0};

    void clear()
    {
      up.store(0, std::memory_order_relaxed);
      down.store(0, std::memory_order_relaxed);
      left.store(0, std::memory_order_relaxed);
      right.store(0, std::memory_order_relaxed);
      start.store(0, std::memory_order_relaxed);
      a.store(0, std::memory_order_relaxed);
      b.store(0, std::memory_order_relaxed);
      c.store(0, std::memory_order_relaxed);
      x.store(0, std::memory_order_relaxed);
      y.store(0, std::memory_order_relaxed);
      z.store(0, std::memory_order_relaxed);
      mode.store(0, std::memory_order_relaxed);
    }
  };
  std::array<InputState, 2> m_input{};
  /* Six-button handshake state per pad port. The pad counts TH rising
   * edges ((c+2)&6 so it walks 0,2,4,6); three quick toggles past the
   * normal poll reach counter==6, where the extra phase answers with
   * Z/Y/X/Mode instead of the direction lines. TH quiet for more than
   * the idle timeout resets the counter, so a game polling normally
   * always sees the plain 3-button phases. */
  std::array<uint8_t, 2> m_pad_counter{};
  std::array<uint8_t, 2> m_pad_th{1, 1}; /* line level; idles high */
  std::array<uint64_t, 2> m_pad_edge_mclk{};
  std::vector<uint8_t> m_sram; /* 8K save RAM */
  /* BUSACK resume latency: after the 68K releases BUSREQ, the Z80
   * takes ~3 68K cycles to actually resume (clock synchronisation).
   * During this window the 68K can execute a few more instructions —
   * Contra's staged driver upload depends on it (the Z80 must stay
   * behind the upload curve). */
  uint32_t m_z80_resume_delay = 0;

  bool m_pal = false;
  /* Which machine the cartridge is plugged into. Autodetected alongside
   * the video standard: a cartridge that only claims Japan boots on a
   * domestic machine, anything else on an overseas one. */
  bool m_domestic = false;
  bool m_autodetect = true;
  int m_debug = 0;
  int m_loglevel = 0;

  bool m_powered = false;
  bool m_halted = false;
  uint64_t m_mclk_total = 0;
  uint64_t m_x32_pending_mclk = 0;
  unsigned int m_frames = 0;
  std::vector<uint8_t> m_blank_line;
  std::array<uint32_t, 320> m_x32_line{};

  /* Audio is generated on the master clock, one output sample every
   * SOUND_SAMPLERATE-th of an emulated second, and handed to the backend
   * a field at a time. The chips hold staircase values between their
   * internal sample boundaries; each output sample is the mean of the
   * held mix over its own window (box-filter decimation), then a
   * first-order low-pass models the console's output RC stage. */
  std::vector<uint16_t> m_audio_left;
  std::vector<uint16_t> m_audio_right;
  uint64_t m_audio_acc = 0;
  int64_t m_mix_acc_l = 0;
  int64_t m_mix_acc_r = 0;
  uint64_t m_mix_ticks = 0;
  double m_lp_l = 0.0;
  double m_lp_r = 0.0;
  double m_lp_alpha = 0.0;
};

}  // namespace generator
