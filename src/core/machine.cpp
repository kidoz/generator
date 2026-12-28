/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "machine.hpp"
#include "segacd/sega_cd.hpp"
#include "x32/x32.hpp"
#include "gensoundp.h" /* SOUND_SAMPLERATE */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace generator {

namespace {

/* The board's power-on reset generator divides the master clock down, so
 * both CPUs stay in reset far longer than the external reset pulse: the
 * 68K's /RESET and /HALT release together 693,132 master clocks after
 * power-on, roughly three quarters of a field. Everything else — the VDP
 * counters above all — is already running by then, and the phase that
 * leaves between the CPU's code and the raster is what boot-time races
 * in game code are written against. */
constexpr uint64_t kResetHoldMclk = 693132;

/* Six-button pad TH idle reset. The pad lets go of its toggle counter
 * when TH stays high for more than ~1.5ms; 25 scanlines of 3420 master
 * clocks is the legacy core's measured equivalent (1.59ms NTSC). */
constexpr uint64_t kPadThIdleResetMclk = 25 * 3420;

}  // namespace

Machine::Machine(std::unique_ptr<IAudioBackend> audio,
                 std::unique_ptr<IVideoBackend> video,
                 std::shared_ptr<ILogger> logger)
    : Machine(audio.get(), video.get(), std::move(logger))
{
  m_owned_audio = std::move(audio);
  m_owned_video = std::move(video);
}

Machine::Machine(IAudioBackend *audio, IVideoBackend *video,
                 std::shared_ptr<ILogger> logger)
    : m_audio(audio), m_video(video), m_logger(std::move(logger)), m_bus(*this),
      m_cpu(m_bus, *this), m_z80bus(), m_z80(m_z80bus)
{
  m_z80bus.attach_68k(&m_bus);
  /* DMA source reads go through the real 68K bus (no direct pointers):
   * ROM, RAM mirrors and open bus all route naturally. */
  m_vdp.set_dma_reader(
      [this](uint32_t addr) {
        uint16_t word = 0;
        m_bus.read(addr, true, true, &word);
        return word;
      },
      [this](uint32_t addr) -> std::optional<uint16_t> {
        // CD Word RAM responds one DMA word late. The first destination
        // receives the held bus value; the final source word is not read.
        if (m_sega_cd && addr >= 0x200000 && addr < 0x400000)
          return m_bus.open_bus_value();
        return std::nullopt;
      });
  m_blank_line.assign(Vdp::kLineBufferWidth, 0);

  /* Output stage: the Mega Drive 2 puts a first-order RC low-pass ahead
   * of the audio jack — the muffled character the model 1 lacks.
   * Measured cutoffs land around 4.7-5 kHz across MD2 board revisions
   * (the model 1 stage is far gentler, ~9-13 kHz). One pole is enough to
   * place the slope; the DAC itself is already modelled in the chip. */
  m_lp_alpha = 1.0 - std::exp(-2.0 * 3.14159265358979323846 * 4700.0 /
                              (double)SOUND_SAMPLERATE);
}

Machine::~Machine()
{
  (void)flush_battery();
}

void Machine::attach_sega_cd(std::unique_ptr<SegaCd> sega_cd)
{
  m_sega_cd = std::move(sega_cd);
  update_expansion_bus();
}

void Machine::attach_x32(std::unique_ptr<X32> x32)
{
  m_x32_pending_mclk = 0;
  m_x32 = std::move(x32);
  if (m_x32) {
    m_x32->set_pal(m_pal);
    m_x32->set_sync_callback(
        [](void *ctx) { static_cast<Machine *>(ctx)->flush_x32(); }, this);
  }
  update_expansion_bus();
}

void Machine::attach_x32_cartridge(std::span<const uint8_t> master_boot,
                                   std::span<const uint8_t> slave_boot)
{
  attach_x32(std::make_unique<X32>(m_rom, master_boot, slave_boot));
}

void Machine::update_expansion_bus()
{
  if (m_sega_cd) {
    m_sega_cd->attach_main_expansion(m_x32 ? &m_x32->main_bus() : nullptr);
    m_bus.attach_expansion(&m_sega_cd->main_bus(), 0x020000, 0x040000,
                           m_x32 != nullptr);
  } else {
    m_bus.attach_expansion(m_x32 ? &m_x32->main_bus() : nullptr, 0, 0,
                           m_x32 != nullptr);
  }
}

void Machine::power_on()
{
  m_mclk_total = 0;
  m_bus.reset();
  m_bus.attach_rom(m_rom.data(), m_rom.size());
  m_bus.attach_ram(m_ram.data());
  m_ram.fill(0);
  m_z80bus.reset();
  m_io_ctrl = {};
  m_io_data = {};
  // Host buttons can already be held when the first field starts.
  // Only reset the emulated controller handshake here.
  m_pad_counter = {};
  m_pad_th = {1, 1};
  m_pad_edge_mclk = {};
  m_z80_busreq = false;
  m_z80_resume_delay = 0;
  m_z80.power_on_reset(); /* held from power-on; the ROM's boot code
                             releases it through 0xA11200 */
  m_vdp.reset(m_pal);
  m_halted = false;
  m_frames = 0;
  m_audio_acc = 0;
  m_mix_acc_l = 0;
  m_mix_acc_r = 0;
  m_mix_ticks = 0;
  m_lp_l = 0.0;
  m_lp_r = 0.0;
  m_audio_left.clear();
  m_audio_right.clear();
  if (m_sega_cd) {
    m_sega_cd->power_on();
  }
  m_x32_pending_mclk = 0;
  if (m_x32) {
    m_x32->power_on();
  }

  /* Every other domain ticks through the reset hold; only then does the
     CPU fetch its vectors. */
  advance_mclk(kResetHoldMclk);
  m_cpu.power_on_reset();
  m_powered = true;
}

void Machine::reset()
{
  m_powered = false;
  if (rom_loaded()) {
    power_on();
  }
  m_frames = 0;
}

void Machine::soft_reset()
{
  reset();
  if (m_x32)
    m_x32->request_reset();
}

void Machine::halt(const char *why)
{
  if (!m_halted) {
    m_logger->log(LogLevel::Critical, why);
    m_halted = true;
  }
}

/* BusDevices: VDP, IO, Z80 space                                      */
/* ------------------------------------------------------------------ */

uint16_t Machine::vdp_read(uint32_t addr, bool, bool)
{
  return m_vdp.port_read(addr);
}

void Machine::vdp_write(uint32_t addr, uint16_t data, bool, bool lower)
{
  /* The PSG sits in the VDP's address window at the odd byte of the
   * $10-$17 block. It is a chip of its own — it hangs off the low data
   * byte and never reaches the VDP, so an even-byte write there is lost. */
  const uint32_t port = (addr & 0x1C) >> 2;
  if (port == 4 || port == 5) {
    if (lower) {
      m_z80bus.psg().write((uint8_t)data);
    }
    return;
  }
  m_vdp.port_write(addr, data);
}

void Machine::update_pad_th(int port, bool th)
{
  if (port >= 2) {
    return;
  }
  const bool previous = m_pad_th[port] != 0;
  m_pad_th[port] = th ? 1 : 0;
  if (!th || previous) {
    return; /* only rising edges advance the handshake */
  }

  /* The pad counts TH rising edges ((c+2)&6: 0,2,4,6). An edge that
   * arrives after the line has been quiet for the idle timeout starts
   * a fresh count instead of continuing one — the real pad resets its
   * counter when TH stays high for more than ~1.5ms. */
  if (m_mclk_total - m_pad_edge_mclk[port] > kPadThIdleResetMclk) {
    m_pad_counter[port] = 2;
  } else {
    m_pad_counter[port] = (uint8_t)((m_pad_counter[port] + 2) & 6);
  }
  m_pad_edge_mclk[port] = m_mclk_total;
}

uint16_t Machine::read_port(int port)
{
  const uint8_t ctrl = m_io_ctrl[port];
  const uint8_t out = m_io_data[port];

  /* 3-button pad protocol. The console
   * drives TH (data bit 6) as an output and the pad multiplexes its six
   * buttons + start over the TL/TR/data lines, active low:
   *   TH=1: D0=up D1=down D2=left D3=right D4=B D5=C
   *   TH=0: D0=up D1=down D2=0  D3=0    D4=A D5=start
   * With TH set as an input the line is pulled high, so the pad sits in
   * the TH=1 phase. Port C has nothing attached; its input lines float
   * high (all released).
   *
   * A six-button pad keeps the same phases during a normal poll. After
   * three quick TH toggle pairs (counter==6, the legacy ControllerPorts
   * model: rising edges walk 0,2,4,6) it answers one extra pair instead
   * — the phase a game reads to detect and drive the shoulder buttons:
   *   TH=1: D0=z   D1=y   D2=x   D3=mode D4=B D5=C
   *   TH=0: D0-D3 = 0 (the six-button signature), D4=A D5=start
   * Counter==4 (one toggle pair into the burst) holds A/start without
   * the direction lines, matching the legacy table. */
  const bool th = (ctrl & 0x40) != 0 ? (out & 0x40) != 0 : true;
  uint8_t counter = 0;
  if (port < 2) {
    if (m_mclk_total - m_pad_edge_mclk[port] > kPadThIdleResetMclk) {
      m_pad_counter[port] = 0; /* quiet line: the pad has let go */
    }
    counter = m_pad_counter[port];
  }

  uint8_t pad = 0x3F; /* bits 0-5 released */
  if (port < 2) {
    const InputState &in = m_input[port];
    if (in.up.load(std::memory_order_relaxed) != 0) {
      pad &= (uint8_t)~0x01;
    }
    if (in.down.load(std::memory_order_relaxed) != 0) {
      pad &= (uint8_t)~0x02;
    }
    if (th) {
      if (counter == 6) { /* six-button extra phase */
        if (in.z.load(std::memory_order_relaxed) != 0) {
          pad &= (uint8_t)~0x01;
        }
        if (in.y.load(std::memory_order_relaxed) != 0) {
          pad &= (uint8_t)~0x02;
        }
        if (in.x.load(std::memory_order_relaxed) != 0) {
          pad &= (uint8_t)~0x04;
        }
        if (in.mode.load(std::memory_order_relaxed) != 0) {
          pad &= (uint8_t)~0x08;
        }
      } else {
        if (in.left.load(std::memory_order_relaxed) != 0) {
          pad &= (uint8_t)~0x04;
        }
        if (in.right.load(std::memory_order_relaxed) != 0) {
          pad &= (uint8_t)~0x08;
        }
      }
      if (in.b.load(std::memory_order_relaxed) != 0) {
        pad &= (uint8_t)~0x10;
      }
      if (in.c.load(std::memory_order_relaxed) != 0) {
        pad &= (uint8_t)~0x20;
      }
    } else {
      if (counter == 6) { /* six-button signature: low nibble forced 0 */
        pad &= (uint8_t)~0x0F;
      } else if (counter == 4) {
        pad &= (uint8_t)~0x0F; /* A/start only, no direction lines */
      } else {
        pad &= (uint8_t)~0x0C; /* left/right lines forced low */
      }
      if (in.a.load(std::memory_order_relaxed) != 0) {
        pad &= (uint8_t)~0x10;
      }
      if (in.start.load(std::memory_order_relaxed) != 0) {
        pad &= (uint8_t)~0x20;
      }
    }
  }

  /* Lines the console drives as outputs read back the written level;
   * input lines read the pad. TH as an input reads its pull-up. */
  uint8_t v = 0;
  for (int bit = 0; bit < 7; bit++) {
    const uint8_t mask = (uint8_t)(1u << bit);
    if ((ctrl & mask) != 0) {
      v |= out & mask;
    } else {
      v |= (bit < 6 ? pad : 0x40) & mask;
    }
  }
  return v; /* bit 7: no line, reads 0 */
}

uint16_t Machine::io_read(uint32_t addr, bool, bool)
{
  const uint32_t page = addr & 0x1F00;
  if (page == 0x0000) {
    /* IO data/version registers, index by (addr >> 1) & 7:
     * 0 version, 1 port A data, 2 port B data, 3 port C data,
     * 4 ctrl A, 5 ctrl B, 6 ctrl C. Version bits: bit0=1,
     * bit5=disk, bit6=PAL, bit7=Japan. */
    switch ((addr >> 1) & 7) {
    case 0:
      /* Version register. It describes the *console*, not the cartridge:
       * bit 7 is 0 for a domestic (Japanese) machine and 1 for an
       * overseas one, bit 6 is 0 NTSC / 1 PAL, bit 5 reads 1 while no
       * expansion (Mega CD) is attached, and the low nibble is the
       * hardware revision. Region-locked games branch on bits 7-6, so
       * reporting the cartridge's own flags here sends a Japan-only
       * cartridge down its foreign-machine path. */
      return (uint16_t)((m_sega_cd ? 0x01 : 0x21) | (m_pal ? 0x40 : 0) |
                        (m_domestic ? 0x00 : 0x80));
    case 1:
      /* port A data: player 1 pad through the TH multiplexer */
      return read_port(0);
    case 2:
      /* port B data: player 2 pad */
      return read_port(1);
    case 3:
      /* port C data: unattached, lines float high */
      return read_port(2);
    default:
      return m_io_ctrl[((addr >> 1) & 7) - 4];
    }
  }
  if (page == 0x1100) {
    /* BUSACK is bit 0 of the byte at $A11100 (D8 on the 68K bus).
     * The grant is immediate in this model and reads back as zero. */
    return m_z80_busreq ? 0x0000 : 0x0100;
  }
  return 0;
}

void Machine::io_write(uint32_t addr, uint16_t data, bool, bool)
{
  const uint32_t page = addr & 0x1F00;
  if (page == 0x0000) {
    const uint32_t reg = (addr >> 1) & 7;
    if (reg >= 1 && reg <= 3) {
      /* Data register: latches the output level of every line the ctrl
       * register has as an output. Games drive TH from here (bit 6) to
       * step the pad multiplexer through its phases; a driven TH edge
       * feeds the six-button handshake. Byte writes arrive normalised
       * into both halves by the CPU core. */
      const int port = (int)reg - 1;
      const uint8_t value = (uint8_t)(data & 0xFF);
      if (port < 2 && (m_io_ctrl[port] & 0x40) != 0) {
        update_pad_th(port, (value & 0x40) != 0);
      }
      m_io_data[port] = value;
    } else if (reg >= 4) {
      m_io_ctrl[reg - 4] = (uint8_t)(data & 0xFF);
    }
  } else if (page == 0x1100) {
    const bool was_requested = m_z80_busreq;
    m_z80_busreq = (data & 0x0100) != 0;
    if (was_requested && !m_z80_busreq) {
      /* release: the Z80 resumes after ~3 68K cycles of sync delay */
      m_z80_resume_delay = 3 * 7;
    }
  } else if (page == 0x1200) {
    /* ZRESET: bit 8 CLEAR holds the Z80 in reset (games write 0x0000 to
       assert, 0x0100 to release). */
    m_z80.reset_line((data & 0x0100) == 0);
  }
}

uint16_t Machine::z80_read(uint32_t addr, bool upper, bool lower)
{
  /* Mailbox protocols have the 68K peek Z80 RAM while the Z80 runs (no
   * BUSREQ), so reads are always served; the read-contention timing is
   * an arbiter-phase refinement. */
  return m_z80bus.read_word_68k(addr & 0xFFFF);
}

void Machine::z80_write(uint32_t addr, uint16_t data, bool upper, bool lower)
{
  m_z80bus.write_word_68k(addr & 0xFFFF, data, upper, lower);
}

void Machine::interrupt_ack(int level)
{
  /* The VDP is the only interrupt source on this board. */
  m_vdp.acknowledge_int(level);
}

/* ------------------------------------------------------------------ */
/* misc API                                                            */
/* ------------------------------------------------------------------ */

void Machine::set_input(int player, unsigned int up, unsigned int down,
                        unsigned int left, unsigned int right,
                        unsigned int start, unsigned int a, unsigned int b,
                        unsigned int c, unsigned int x, unsigned int y,
                        unsigned int z, unsigned int mode)
{
  if (player < 0 || player > 1) {
    return;
  }
  InputState &in = m_input[player];
  in.up.store(up != 0, std::memory_order_relaxed);
  in.down.store(down != 0, std::memory_order_relaxed);
  in.left.store(left != 0, std::memory_order_relaxed);
  in.right.store(right != 0, std::memory_order_relaxed);
  in.start.store(start != 0, std::memory_order_relaxed);
  in.a.store(a != 0, std::memory_order_relaxed);
  in.b.store(b != 0, std::memory_order_relaxed);
  in.c.store(c != 0, std::memory_order_relaxed);
  in.x.store(x != 0, std::memory_order_relaxed);
  in.y.store(y != 0, std::memory_order_relaxed);
  in.z.store(z != 0, std::memory_order_relaxed);
  in.mode.store(mode != 0, std::memory_order_relaxed);
}

void Machine::debug_log_zram_to(const char *path)
{
  if (path == nullptr) {
    return;
  }
  std::FILE *f = std::fopen(path, "w");
  if (f == nullptr) {
    return;
  }
  m_z80bus.set_ram_write_sink([this, f](uint16_t addr, uint8_t value) {
    std::fprintf(f, "%llu %04x %02x\n", (unsigned long long)m_mclk_total, addr,
                 value);
  });
  /* The sink closes with the machine; the Z80Bus clears it on reset. */
  m_zram_log.reset(f);
}

void Machine::set_video_mode(int pal, int autodetect)
{
  m_autodetect = autodetect != 0;
  if (!m_autodetect) {
    m_pal = pal != 0;
    m_vdp.reset(m_pal);
    if (m_x32) {
      flush_x32();
      m_x32->set_pal(m_pal);
    }
  }
}

int Machine::video_mode() const
{
  return m_pal ? 1 : 0;
}

unsigned int Machine::framerate() const
{
  return m_pal ? 50 : 60;
}

void Machine::screen_size(int *width, int *height) const
{
  /* Whatever the VDP is actually displaying: register 12 bit 0 picks the
   * 40- or 32-cell width, register 1 bit 3 the 28- or 30-cell height. */
  if (width != nullptr) {
    *width = (int)m_vdp.visible_width();
  }
  if (height != nullptr) {
    *height = (int)m_vdp.visible_lines();
  }
}

const t_cartinfo *Machine::rom_info() const
{
  return &m_cartinfo;
}

const char *Machine::rom_name() const
{
  return m_leafname.data();
}

void Machine::set_debug(int enabled)
{
  m_debug = enabled;
}

void Machine::set_loglevel(int level)
{
  m_loglevel = level;
}

unsigned int Machine::frame_count() const
{
  return m_frames;
}

}  // namespace generator
