/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "machine.hpp"
#include "state_files.hpp"
#include "state_v3.hpp"

#include "segacd/sega_cd.hpp"
#include "segacd/state.hpp"
#include "x32/state.hpp"
#include "x32/x32.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <limits>
#include <system_error>
#include <utility>

namespace generator {

namespace {
constexpr std::uintmax_t kMaxStateBytes = 8u * 1024u * 1024u;
}  // namespace

/* ------------------------------------------------------------------ */
/* savestate v3                                                        */
/* ------------------------------------------------------------------ */

std::expected<void, StateError> Machine::save_state(std::string_view filename)
{
  return save_state_impl(filename, -1);
}

std::expected<std::vector<uint8_t>, StateError> Machine::capture_state()
{
  return capture_state(-1);
}

std::expected<std::vector<uint8_t>, StateError> Machine::capture_state(int slot)
{
  if (m_rom.empty()) {
    return std::unexpected(StateError::NotLoaded);
  }
  StateChunk system_chunk{fourcc("SYS0"), {}};
  {
    ChunkWriter w;
    w.u8((uint8_t)system_kind());
    system_chunk.data = w.take_payload();
  }

  /* Keep the legacy BORD identifier stable across the Board-to-Machine class
   * rename so existing v3 states remain readable. */
  StateChunk board_chunk{fourcc("BORD"), {}};
  {
    ChunkWriter w;
    w.u32(m_frames);
    w.u64(m_mclk_total);
    w.u8(m_pal ? 1 : 0);
    w.u8(m_halted ? 1 : 0);
    w.u16(m_bus.open_bus_value());
    board_chunk.data = w.take_payload();
  }

  StateChunk rom_chunk{fourcc("ROMI"), {}};
  {
    ChunkWriter w;
    w.u64(rom_id());
    w.u32((uint32_t)m_rom.size());
    rom_chunk.data = w.take_payload();
  }

  StateChunk cpu_chunk{fourcc("M68K"), {}};
  {
    const M68k::SavedState cpu = m_cpu.save();
    ChunkWriter w;
    for (int i = 0; i < 8; i++) {
      w.u32(cpu.d[i]);
    }
    for (int i = 0; i < 8; i++) {
      w.u32(cpu.a[i]);
    }
    w.u32(cpu.pc);
    w.u32(cpu.usp);
    w.u32(cpu.ssp);
    w.u16(cpu.sr);
    w.u64(cpu.clk);
    w.u8((uint8_t)cpu.queue_len);
    w.u16(cpu.queue[0]);
    w.u16(cpu.queue[1]);
    w.u32(cpu.prefetch_addr);
    w.u8(cpu.fault_kind);
    w.u8(m_cpu.refresh_phase());
    cpu_chunk.data = w.take_payload();
  }

  StateChunk ram_chunk{fourcc("W68K"), {}};
  {
    ChunkWriter w;
    w.bytes(m_ram);
    ram_chunk.data = w.take_payload();
  }

  StateChunk zram_chunk{fourcc("WZ80"), {}};
  {
    ChunkWriter w;
    w.bytes(m_z80bus.ram());
    zram_chunk.data = w.take_payload();
  }

  StateChunk z80_chunk{fourcc("Z80C"), {}};
  {
    const z80f::Snapshot snap = m_z80.save();
    ChunkWriter w;
    const z80f::Registers &r = snap.registers;
    w.u8(r.a);
    w.u8(r.flags.bits);
    w.u8(r.b);
    w.u8(r.c);
    w.u8(r.d);
    w.u8(r.e);
    w.u8(r.h);
    w.u8(r.l);
    w.u8(r.a_alt);
    w.u8(r.f_alt);
    w.u8(r.b_alt);
    w.u8(r.c_alt);
    w.u8(r.d_alt);
    w.u8(r.e_alt);
    w.u8(r.h_alt);
    w.u8(r.l_alt);
    w.u16(r.ix);
    w.u16(r.iy);
    w.u16(r.sp);
    w.u16(r.pc);
    w.u16(r.wz);
    w.u8(r.i);
    w.u8(r.r);
    w.u8((uint8_t)(r.iff1 ? 1 : 0));
    w.u8((uint8_t)(r.iff2 ? 1 : 0));
    w.u8(r.im);
    w.u8((uint8_t)(r.halted ? 1 : 0));
    w.u8((uint8_t)(r.ei_pending ? 1 : 0));
    w.u64(snap.cycle_counter);
    w.u64(snap.base_cycle_counter);
    w.u8(snap.nmi_line ? 1 : 0);
    w.u8(snap.nmi_pending ? 1 : 0);
    w.u8(snap.int_line ? 1 : 0);
    w.u8(snap.int_pulse_pending ? 1 : 0);
    w.u64(m_z80.t_states());
    w.u64(std::bit_cast<uint64_t>(m_z80.mclk_remainder()));
    z80_chunk.data = w.take_payload();
  }

  StateChunk z80bus_chunk{fourcc("ZBNK"), {}};
  {
    ChunkWriter w;
    w.u32(m_z80bus.bank());
    w.u8(m_z80.reset_line() ? 1 : 0);
    z80bus_chunk.data = w.take_payload();
  }

  StateChunk vdp_chunk{fourcc("VDP0"), {}};
  {
    const Vdp::SavedState v = m_vdp.save();
    ChunkWriter w;
    w.bytes(v.reg);
    w.bytes(v.vram);
    for (const uint16_t entry : v.cram) {
      w.u16(entry);
    }
    w.bytes(v.cram_dirty);
    for (const uint16_t entry : v.vsram) {
      w.u16(entry);
    }
    w.u32(v.address);
    w.u32(v.cd);
    w.u8(v.latch_second);
    w.u8(v.pending_read);
    w.u16(v.read_buffer);
    w.u8(v.dma_pending);
    w.u8(v.pal);
    w.u64(v.mclk);
    w.u32(v.dot);
    w.u32(v.line);
    w.u64(v.frames);
    w.u8(v.hint_counter);
    w.u8(v.vint_pending);
    w.u8(v.vint_flag);
    w.u8(v.hint_pending);
    w.u64(v.dma_debt_mclk);
    w.u8(v.dma_busy);
    w.u8(v.dma_fill_armed);
    vdp_chunk.data = w.take_payload();
  }

  StateChunk ym_chunk{fourcc("YM34"), {}};
  {
    const Ym3438::SavedState y = m_z80bus.ym().save();
    ChunkWriter w;
    for (const auto &bank : y.regs) {
      w.bytes(bank);
    }
    w.u8(y.latch_addr[0]);
    w.u8(y.latch_addr[1]);
    for (const Ym3438::ChannelState &c : y.channels) {
      for (const Ym3438::SlotState &s : c.slots) {
        w.u32(s.phase);
        w.u32((uint32_t)s.incr);
        w.u8(s.incr_dirty);
        w.u32((uint32_t)s.volume);
        w.u8(s.eg_state);
        w.u32((uint32_t)s.delta_attack);
        w.u32((uint32_t)s.delta_decay);
        w.u32((uint32_t)s.delta_sustain);
        w.u32((uint32_t)s.delta_release);
        w.u32((uint32_t)s.sustain_level);
        w.u32((uint32_t)s.total_level);
        w.u8(s.key_scale);
        w.u8(s.ssg_control);
        w.u8(s.ssg_inverted);
        w.u8(s.keyed);
        w.u8(s.am_enabled);
        w.u32(s.am_depth);
      }
      w.u8(c.algorithm);
      w.u8(c.feedback);
      w.u32((uint32_t)c.op1_history[0]);
      w.u32((uint32_t)c.op1_history[1]);
      w.u8(c.key_code);
      w.u8(c.pms);
      w.u32(c.ams);
      w.u8(c.pan_left);
      w.u8(c.pan_right);
      w.u8(c.pitch_dirty);
    }
    w.u8(y.status);
    w.u32(y.busy_mclk);
    w.u64((uint64_t)y.timer_a);
    w.u64((uint64_t)y.timer_b);
    w.u8(y.irq);
    w.u32(y.lfo_count);
    w.u32(y.lfo_incr);
    w.u32(y.lfo_am);
    w.u32((uint32_t)y.lfo_pm);
    w.u8(y.dac_enabled);
    w.u32((uint32_t)y.dac_output);
    w.u16((uint16_t)y.sample_l);
    w.u16((uint16_t)y.sample_r);
    w.u64(y.sample_timer);
    ym_chunk.data = w.take_payload();
  }

  StateChunk psg_chunk{fourcc("PSG0"), {}};
  {
    const Psg::SavedState p = m_z80bus.psg().save();
    ChunkWriter w;
    for (const uint16_t v : p.counter) {
      w.u16(v);
    }
    for (const uint16_t v : p.period) {
      w.u16(v);
    }
    w.bytes(p.atten);
    w.bytes(p.output_bit);
    w.u8(p.latch_channel);
    w.u8(p.latch_volume);
    w.u16(p.lfsr);
    w.u8(p.noise_mode);
    w.u8(p.noise_rate);
    w.u16((uint16_t)p.output_value);
    w.u64(p.mclk_acc);
    psg_chunk.data = w.take_payload();
  }

  StateChunk io_chunk{fourcc("IOCH"), {}};
  {
    ChunkWriter w;
    w.bytes(m_io_ctrl);
    w.bytes(m_io_data);
    w.u8(m_pad_counter[0]);
    w.u8(m_pad_counter[1]);
    w.u8(m_pad_th[0]);
    w.u8(m_pad_th[1]);
    w.u64(m_pad_edge_mclk[0]);
    w.u64(m_pad_edge_mclk[1]);
    w.u8(m_z80_busreq ? 1 : 0);
    w.u32(m_z80_resume_delay);
    io_chunk.data = w.take_payload();
  }

  StateChunk audio_chunk{fourcc("AUD0"), {}};
  {
    ChunkWriter w;
    w.u64(m_audio_acc);
    w.u64((uint64_t)m_mix_acc_l);
    w.u64((uint64_t)m_mix_acc_r);
    w.u64(m_mix_ticks);
    w.u64(std::bit_cast<uint64_t>(m_lp_l));
    w.u64(std::bit_cast<uint64_t>(m_lp_r));
    audio_chunk.data = w.take_payload();
  }

  /* Descriptive metadata. Deliberately deterministic: the wall-clock save
   * time lives in the file mtime, so a load followed by an immediate save
   * still reproduces the same blob byte for byte. */
  StateChunk meta_chunk{fourcc("META"), {}};
  {
    ChunkWriter w;
    w.u16(1); /* META payload version */
    const std::string_view version = VERSION;
    w.u16((uint16_t)version.size());
    w.bytes(std::span<const uint8_t>{
        reinterpret_cast<const uint8_t *>(version.data()), version.size()});
#if defined(NDEBUG)
    w.u8(0); /* release */
#else
    w.u8(1); /* debug */
#endif
#if defined(_WIN32)
    w.u8(1); /* platform */
#elif defined(__APPLE__)
    w.u8(2);
#else
    w.u8(3);
#endif
    w.u64((uint64_t)m_rom.size());
    w.u64(rom_id());
    const char *title = m_cartinfo.name_domestic[0] != '\0'
                            ? m_cartinfo.name_domestic
                            : m_cartinfo.name_overseas;
    const std::string_view title_view{title};
    w.u16((uint16_t)title_view.size());
    w.bytes(std::span<const uint8_t>{
        reinterpret_cast<const uint8_t *>(title_view.data()),
        title_view.size()});
    w.u8((uint8_t)((m_cartinfo.flag_japan != 0) |
                   ((m_cartinfo.flag_usa != 0) << 1) |
                   ((m_cartinfo.flag_europe != 0) << 2)));
    w.u32(slot >= 0 ? (uint32_t)slot : 0xFFFFFFFFu);
    meta_chunk.data = w.take_payload();
  }

  /* Optional trailing integrity chunk; the payload is patched after
   * serialization so it can cover the completed container. */
  StateChunk checksum_chunk{fourcc("CHKS"), std::vector<uint8_t>(4, 0)};

  std::vector<StateChunk> chunks;
  chunks.reserve(14);
  chunks.push_back(std::move(system_chunk));
  chunks.push_back(std::move(board_chunk));
  chunks.push_back(std::move(rom_chunk));
  chunks.push_back(std::move(cpu_chunk));
  chunks.push_back(std::move(ram_chunk));
  chunks.push_back(std::move(zram_chunk));
  chunks.push_back(std::move(z80bus_chunk));
  chunks.push_back(std::move(z80_chunk));
  chunks.push_back(std::move(vdp_chunk));
  chunks.push_back(std::move(ym_chunk));
  chunks.push_back(std::move(psg_chunk));
  chunks.push_back(std::move(io_chunk));
  chunks.push_back(std::move(audio_chunk));
  chunks.push_back(std::move(meta_chunk));
  if (m_sega_cd) {
    chunks.push_back(StateChunk{
        fourcc("SCD0"), serialize_segacd_state(save_segacd_state(*m_sega_cd))});
  }
  if (m_x32) {
    flush_x32();
    chunks.push_back(StateChunk{fourcc("X320"),
                                serialize_x32_state(save_x32_state(*m_x32))});
  }
  chunks.push_back(std::move(checksum_chunk));
  std::vector<uint8_t> blob = StateV3::serialize(chunks);

  const uint32_t checksum = state_crc32(
      std::span<const uint8_t>{blob.data(), blob.size() - sizeof(uint32_t)});
  const size_t checksum_at = blob.size() - sizeof(uint32_t);
  blob[checksum_at] = (uint8_t)(checksum & 0xff);
  blob[checksum_at + 1] = (uint8_t)((checksum >> 8) & 0xff);
  blob[checksum_at + 2] = (uint8_t)((checksum >> 16) & 0xff);
  blob[checksum_at + 3] = (uint8_t)((checksum >> 24) & 0xff);

  return blob;
}

std::expected<void, StateError>
Machine::save_state_impl(std::string_view filename, int slot)
{
  if (filename.empty()) {
    return std::unexpected(StateError::Io);
  }
  auto blob = capture_state(slot);
  if (!blob) {
    return std::unexpected(blob.error());
  }
  return state_write_atomic(std::filesystem::path{std::string(filename)},
                            *blob);
}

std::expected<void, StateError> Machine::load_state(std::string_view filename)
{
  if (m_rom.empty()) {
    return std::unexpected(StateError::NotLoaded);
  }
  if (filename.empty()) {
    return std::unexpected(StateError::Io);
  }

  const std::filesystem::path path{std::string(filename)};
  auto blob = state_read_bounded(path, kMaxStateBytes);
  if (!blob)
    return std::unexpected(blob.error());
  auto chunks = StateV3::deserialize(*blob);
  if (!chunks) {
    return std::unexpected(chunks.error() == StateV3Error::UnsupportedVersion
                               ? StateError::UnsupportedVersion
                               : StateError::Corrupt);
  }

  /* SYS0 is optional only for legacy Genesis states. A mismatch is an
   * identity failure, not a partially applied machine conversion. */
  bool system_seen = false;
  for (const StateChunk &chunk : *chunks) {
    if (chunk.id != fourcc("SYS0")) {
      continue;
    }
    if (system_seen) {
      return std::unexpected(StateError::Corrupt);
    }
    ChunkReader r{chunk.data};
    const uint8_t saved_system = r.u8();
    if (!r.ok() || r.remaining() != 0 ||
        saved_system > (uint8_t)SystemKind::SegaCdX32) {
      return std::unexpected(StateError::Corrupt);
    }
    if (saved_system != (uint8_t)system_kind()) {
      return std::unexpected(StateError::WrongRom);
    }
    system_seen = true;
  }
  if (!system_seen && system_kind() != SystemKind::MegaDrive) {
    return std::unexpected(StateError::Corrupt);
  }

  /* Validate ROM identity before applying anything: a state for a different
   * game must leave the running machine untouched. */
  bool rom_seen = false;
  bool rom_matches = false;
  for (const StateChunk &chunk : *chunks) {
    if (chunk.id != fourcc("ROMI")) {
      continue;
    }
    if (rom_seen) {
      return std::unexpected(StateError::Corrupt);
    }
    ChunkReader r{chunk.data};
    const uint64_t rom_hash = r.u64();
    const uint32_t rom_size = r.u32();
    if (!r.ok()) {
      return std::unexpected(StateError::Corrupt);
    }
    rom_seen = true;
    rom_matches = rom_seen && rom_size == m_rom.size() && rom_hash == rom_id();
  }
  if (!rom_seen) {
    return std::unexpected(StateError::Corrupt);
  }
  if (!rom_matches) {
    return std::unexpected(StateError::WrongRom);
  }

  SegaCdState cd_state;
  if (m_sega_cd) {
    bool cd_seen = false;
    for (const StateChunk &chunk : *chunks) {
      if (chunk.id != fourcc("SCD0")) {
        continue;
      }
      if (cd_seen) {
        return std::unexpected(StateError::Corrupt);
      }
      cd_seen = true;
      auto parsed = parse_segacd_state(chunk.data);
      if (!parsed) {
        return std::unexpected(StateError::Corrupt);
      }
      if (parsed->disc_identity != m_sega_cd->disc().identity()) {
        return std::unexpected(StateError::WrongRom);
      }
      cd_state = std::move(*parsed);
    }
    if (!cd_seen || !valid_segacd_state(*m_sega_cd, cd_state)) {
      return std::unexpected(StateError::Corrupt);
    }
  }

  X32State x32_state;
  if (m_x32) {
    bool x32_seen = false;
    for (const StateChunk &chunk : *chunks) {
      if (chunk.id != fourcc("X320"))
        continue;
      if (x32_seen)
        return std::unexpected(StateError::Corrupt);
      x32_seen = true;
      auto parsed = parse_x32_state(chunk.data);
      if (!parsed)
        return std::unexpected(StateError::Corrupt);
      x32_state = std::move(*parsed);
    }
    if (!x32_seen)
      return std::unexpected(StateError::Corrupt);
    if (x32_state.master_boot_hash != state_fnv1a64(m_x32->master_boot()) ||
        x32_state.slave_boot_hash != state_fnv1a64(m_x32->slave_boot()) ||
        x32_state.master_boot_size != m_x32->master_boot().size() ||
        x32_state.slave_boot_size != m_x32->slave_boot().size())
      return std::unexpected(StateError::WrongRom);
    if (!valid_x32_state(*m_x32, x32_state))
      return std::unexpected(StateError::Corrupt);
  }

  bool board_seen = false, cpu_seen = false;
  bool vdp_seen = false;
  bool state_pal = false;
  const auto read_chunk = [&](const StateChunk &chunk, bool apply) {
    ChunkReader r{chunk.data};
    if (chunk.id == fourcc("BORD")) {
      const uint32_t frames = r.u32();
      const uint64_t mclk_total = r.u64();
      const uint8_t pal = r.u8();
      const uint8_t halted = r.u8();
      // Early v3 board payloads ended after halted.
      const uint16_t bus_value = r.remaining() ? r.u16() : 0;
      board_seen = r.ok();
      if (pal > 1 || halted > 1) {
        return false;
      }
      state_pal = pal != 0;
      if (apply && board_seen) {
        m_bus.restore_open_bus(bus_value);
        m_frames = frames;
        m_mclk_total = mclk_total;
        m_pal = pal != 0;
        m_halted = halted != 0;
      }
    } else if (chunk.id == fourcc("M68K")) {
      M68k::SavedState cpu{};
      for (int i = 0; i < 8; i++) {
        cpu.d[i] = r.u32();
      }
      for (int i = 0; i < 8; i++) {
        cpu.a[i] = r.u32();
      }
      cpu.pc = r.u32();
      cpu.usp = r.u32();
      cpu.ssp = r.u32();
      cpu.sr = r.u16();
      cpu.clk = r.u64();
      cpu.queue_len = r.u8();
      cpu.queue[0] = r.u16();
      cpu.queue[1] = r.u16();
      cpu.prefetch_addr = r.u32();
      cpu.fault_kind = r.u8();
      const uint8_t refresh_phase = r.has(1) ? r.u8() : 0;
      cpu_seen = r.ok();
      if (refresh_phase >= M68k::kClocksBetweenRefreshStalls ||
          cpu.queue_len > 2 ||
          cpu.fault_kind > (uint8_t)M68k::Fault::Kind::Stopped) {
        return false;
      }
      if (apply && cpu_seen) {
        m_cpu.restore(cpu);
        m_cpu.restore_refresh_phase(refresh_phase);
      }
    } else if (chunk.id == fourcc("W68K")) {
      const std::span<const uint8_t> data = r.bytes(m_ram.size());
      if (apply && r.ok()) {
        std::memcpy(m_ram.data(), data.data(), m_ram.size());
      }
    } else if (chunk.id == fourcc("WZ80")) {
      const std::span<const uint8_t> data = r.bytes(m_z80bus.ram().size());
      if (apply && r.ok()) {
        std::memcpy(m_z80bus.ram().data(), data.data(), m_z80bus.ram().size());
      }
    } else if (chunk.id == fourcc("Z80C")) {
      z80f::Snapshot snap;
      z80f::Registers &r0 = snap.registers;
      r0.a = r.u8();
      r0.flags.bits = r.u8();
      r0.b = r.u8();
      r0.c = r.u8();
      r0.d = r.u8();
      r0.e = r.u8();
      r0.h = r.u8();
      r0.l = r.u8();
      r0.a_alt = r.u8();
      r0.f_alt = r.u8();
      r0.b_alt = r.u8();
      r0.c_alt = r.u8();
      r0.d_alt = r.u8();
      r0.e_alt = r.u8();
      r0.h_alt = r.u8();
      r0.l_alt = r.u8();
      r0.ix = r.u16();
      r0.iy = r.u16();
      r0.sp = r.u16();
      r0.pc = r.u16();
      r0.wz = r.u16();
      r0.i = r.u8();
      r0.r = r.u8();
      r0.iff1 = r.u8() != 0;
      r0.iff2 = r.u8() != 0;
      r0.im = r.u8();
      r0.halted = r.u8() != 0;
      r0.ei_pending = r.u8() != 0;
      snap.cycle_counter = r.u64();
      snap.base_cycle_counter = r.u64();
      snap.nmi_line = r.u8() != 0;
      snap.nmi_pending = r.u8() != 0;
      snap.int_line = r.u8() != 0;
      snap.int_pulse_pending = r.u8() != 0;
      const uint64_t tstates = r.u64();
      const int64_t remainder =
          r.remaining() ? std::bit_cast<int64_t>(r.u64()) : 0;
      if (!Z80Chip::valid_mclk_remainder(remainder)) {
        return false;
      }
      if (apply && r.ok()) {
        m_z80.restore(snap);
        m_z80.restore_timing(tstates, remainder);
      }
    } else if (chunk.id == fourcc("ZBNK")) {
      const uint32_t bank = r.u32();
      const uint8_t reset_asserted = r.u8();
      if (apply && r.ok()) {
        m_z80bus.set_bank(bank);
        /* Ordered ahead of Z80C: a rising reset edge clears the core, and
         * the snapshot restore then overwrites it with the saved one. */
        m_z80.reset_line(reset_asserted != 0);
      }
    } else if (chunk.id == fourcc("VDP0")) {
      Vdp::SavedState v{};
      const std::span<const uint8_t> reg = r.bytes(sizeof(v.reg));
      if (!reg.empty()) {
        std::memcpy(v.reg, reg.data(), sizeof(v.reg));
      }
      const std::span<const uint8_t> vram = r.bytes(sizeof(v.vram));
      if (!vram.empty()) {
        std::memcpy(v.vram, vram.data(), sizeof(v.vram));
      }
      for (uint16_t &entry : v.cram) {
        entry = r.u16();
      }
      const std::span<const uint8_t> cram_dirty = r.bytes(sizeof(v.cram_dirty));
      if (!cram_dirty.empty()) {
        std::memcpy(v.cram_dirty, cram_dirty.data(), sizeof(v.cram_dirty));
      }
      for (uint16_t &entry : v.vsram) {
        entry = r.u16();
      }
      v.address = r.u32();
      v.cd = r.u32();
      v.latch_second = r.u8();
      v.pending_read = r.u8();
      v.read_buffer = r.u16();
      v.dma_pending = r.u8();
      v.pal = r.u8();
      v.mclk = r.u64();
      v.dot = r.u32();
      v.line = r.u32();
      v.frames = r.u64();
      v.hint_counter = r.u8();
      v.vint_pending = r.u8();
      v.vint_flag = r.u8();
      v.hint_pending = r.u8();
      v.dma_debt_mclk = r.u64();
      v.dma_busy = r.u8();
      v.dma_fill_armed = r.u8();
      /* mclk, dot, line and DMA debt are bounded so a crafted state
       * cannot spin advance_mclk. A value this build can write passes. */
      if (r.ok() && !Vdp::valid_saved_state(v)) {
        return false;
      }
      if (apply && r.ok()) {
        m_vdp.restore(v);
        vdp_seen = true;
      }
    } else if (chunk.id == fourcc("YM34")) {
      Ym3438::SavedState y{};
      for (auto &bank : y.regs) {
        const std::span<const uint8_t> regs = r.bytes(sizeof(bank));
        if (!regs.empty()) {
          std::memcpy(bank, regs.data(), sizeof(bank));
        }
      }
      y.latch_addr[0] = r.u8();
      y.latch_addr[1] = r.u8();
      for (Ym3438::ChannelState &c : y.channels) {
        for (Ym3438::SlotState &s : c.slots) {
          s.phase = r.u32();
          s.incr = (int32_t)r.u32();
          s.incr_dirty = r.u8();
          s.volume = (int32_t)r.u32();
          s.eg_state = r.u8();
          s.delta_attack = (int32_t)r.u32();
          s.delta_decay = (int32_t)r.u32();
          s.delta_sustain = (int32_t)r.u32();
          s.delta_release = (int32_t)r.u32();
          s.sustain_level = (int32_t)r.u32();
          s.total_level = (int32_t)r.u32();
          s.key_scale = r.u8();
          s.ssg_control = r.u8();
          s.ssg_inverted = r.u8();
          s.keyed = r.u8();
          s.am_enabled = r.u8();
          s.am_depth = r.u32();
        }
        c.algorithm = r.u8();
        c.feedback = r.u8();
        c.op1_history[0] = (int32_t)r.u32();
        c.op1_history[1] = (int32_t)r.u32();
        c.key_code = r.u8();
        c.pms = r.u8();
        c.ams = r.u32();
        c.pan_left = r.u8();
        c.pan_right = r.u8();
        c.pitch_dirty = r.u8();
      }
      y.status = r.u8();
      y.busy_mclk = r.u32();
      y.timer_a = (int64_t)r.u64();
      y.timer_b = (int64_t)r.u64();
      y.irq = r.u8();
      y.lfo_count = r.u32();
      y.lfo_incr = r.u32();
      y.lfo_am = r.u32();
      y.lfo_pm = (int32_t)r.u32();
      y.dac_enabled = r.u8();
      y.dac_output = (int32_t)r.u32();
      y.sample_l = (int16_t)r.u16();
      y.sample_r = (int16_t)r.u16();
      y.sample_timer = r.u64();
      if (!Ym3438::valid_saved_state(y)) {
        return false;
      }
      if (apply && r.ok()) {
        m_z80bus.ym().restore(y);
      }
    } else if (chunk.id == fourcc("PSG0")) {
      Psg::SavedState p{};
      for (uint16_t &v : p.counter) {
        v = r.u16();
      }
      for (uint16_t &v : p.period) {
        v = r.u16();
      }
      const std::span<const uint8_t> atten = r.bytes(sizeof(p.atten));
      if (!atten.empty()) {
        std::memcpy(p.atten, atten.data(), sizeof(p.atten));
      }
      const std::span<const uint8_t> output_bit = r.bytes(sizeof(p.output_bit));
      if (!output_bit.empty()) {
        std::memcpy(p.output_bit, output_bit.data(), sizeof(p.output_bit));
      }
      p.latch_channel = r.u8();
      p.latch_volume = r.u8();
      p.lfsr = r.u16();
      p.noise_mode = r.u8();
      p.noise_rate = r.u8();
      p.output_value = (int16_t)r.u16();
      p.mclk_acc = r.u64();
      if (apply && r.ok()) {
        m_z80bus.psg().restore(p);
      }
    } else if (chunk.id == fourcc("IOCH")) {
      const std::span<const uint8_t> io_ctrl = r.bytes(m_io_ctrl.size());
      const std::span<const uint8_t> io_data = r.bytes(m_io_data.size());
      const uint8_t pad_counter0 = r.u8();
      const uint8_t pad_counter1 = r.u8();
      const uint8_t pad_th0 = r.u8();
      const uint8_t pad_th1 = r.u8();
      const uint64_t pad_edge0 = r.u64();
      const uint64_t pad_edge1 = r.u64();
      const uint8_t busreq = r.u8();
      const uint32_t resume_delay = r.u32();
      if (apply && r.ok()) {
        std::memcpy(m_io_ctrl.data(), io_ctrl.data(), m_io_ctrl.size());
        std::memcpy(m_io_data.data(), io_data.data(), m_io_data.size());
        m_pad_counter[0] = pad_counter0;
        m_pad_counter[1] = pad_counter1;
        m_pad_th[0] = pad_th0;
        m_pad_th[1] = pad_th1;
        m_pad_edge_mclk[0] = pad_edge0;
        m_pad_edge_mclk[1] = pad_edge1;
        m_z80_busreq = busreq != 0;
        m_z80_resume_delay = resume_delay;
      }
    } else if (chunk.id == fourcc("AUD0")) {
      const uint64_t audio_acc = r.u64();
      const uint64_t mix_acc_l = r.u64();
      const uint64_t mix_acc_r = r.u64();
      const uint64_t mix_ticks = r.u64();
      const uint64_t lp_l = r.u64();
      const uint64_t lp_r = r.u64();
      /* A v3 state does not encode the host sample rate. Allow the longest
       * sample interval supported by the build options (44100 Hz), but
       * reject accumulators that cannot come from the bounded chip outputs.
       * Check IEEE-754 magnitude bits so release -ffast-math cannot remove
       * the NaN/infinity rejection. */
      constexpr uint64_t kMaxMixTicks = (kMclkPerSecondNtsc + 44099) / 44100;
      constexpr uint64_t kMagnitude = 0x7FFFFFFFFFFFFFFFULL;
      constexpr uint64_t kMaxFilter = std::bit_cast<uint64_t>((double)kMaxMix);
      if (audio_acc >= (state_pal ? kMclkPerSecondPal : kMclkPerSecondNtsc) ||
          mix_ticks > kMaxMixTicks || (lp_l & kMagnitude) > kMaxFilter ||
          (lp_r & kMagnitude) > kMaxFilter) {
        return false;
      }
      const int64_t mix_limit = (int64_t)mix_ticks * kMaxMix;
      if ((int64_t)mix_acc_l < -mix_limit || (int64_t)mix_acc_l > mix_limit ||
          (int64_t)mix_acc_r < -mix_limit || (int64_t)mix_acc_r > mix_limit) {
        return false;
      }
      if (apply && r.ok()) {
        m_audio_acc = audio_acc;
        m_mix_acc_l = (int64_t)mix_acc_l;
        m_mix_acc_r = (int64_t)mix_acc_r;
        m_mix_ticks = mix_ticks;
        m_lp_l = std::bit_cast<double>(lp_l);
        m_lp_r = std::bit_cast<double>(lp_r);
      }
    }
    /* Unknown chunk ids are skipped: forward compatibility within v3. */
    return r.ok();
  };

  /* Apply in a fixed order, not file order: ZBNK must precede Z80C so a
   * crafted state cannot reorder the reset edge after the register restore. */
  static constexpr uint32_t kApplyOrder[] = {
      fourcc("BORD"), fourcc("M68K"), fourcc("W68K"), fourcc("WZ80"),
      fourcc("ZBNK"), fourcc("Z80C"), fourcc("VDP0"), fourcc("YM34"),
      fourcc("PSG0"), fourcc("IOCH"), fourcc("AUD0")};
  /* Parse every known payload before touching the live machine. Reuse the
   * same reader in both passes so validation cannot drift from application.
   * Missing optional chunks remain compatible with early v3 states. */
  for (const uint32_t id : kApplyOrder) {
    bool seen = false;
    for (const StateChunk &chunk : *chunks) {
      if (chunk.id == id) {
        if (seen || !read_chunk(chunk, false)) {
          return std::unexpected(StateError::Corrupt);
        }
        seen = true;
      }
    }
  }
  if (!board_seen || !cpu_seen) {
    return std::unexpected(StateError::Corrupt);
  }

  for (const uint32_t id : kApplyOrder) {
    for (const StateChunk &chunk : *chunks) {
      if (chunk.id == id) {
        (void)read_chunk(chunk, true);
        break;
      }
    }
  }
  if (!vdp_seen) {
    /* States written before the VDP0 chunk existed carry no video state;
     * re-sync at least the field timing with the board's standard. */
    m_vdp.reset(m_pal);
  }
  if (m_sega_cd && !restore_segacd_state(*m_sega_cd, cd_state)) {
    return std::unexpected(StateError::Corrupt);
  }
  m_x32_pending_mclk = 0;
  if (m_x32 && !restore_x32_state(*m_x32, x32_state))
    return std::unexpected(StateError::Corrupt);
  m_powered = true;
  m_bus.attach_rom(m_rom.data(), m_rom.size());
  m_bus.attach_ram(m_ram.data());
  return {};
}

/* ------------------------------------------------------------------ */
/* save-state slots                                                    */
/* ------------------------------------------------------------------ */

std::filesystem::path Machine::rom_state_dir() const
{
  return m_rom.empty() ? std::filesystem::path{} : state_media_dir(rom_id());
}

std::filesystem::path Machine::state_slot_path(int slot) const
{
  auto dir = rom_state_dir();
  if (dir.empty())
    return {};
  if (m_sega_cd) {
    const auto prefix = m_x32 ? "cd32x-" : "cd-";
    dir /= prefix + std::to_string(m_sega_cd->disc().identity());
  }
  return dir / ("slot" + std::to_string(slot) + ".gst");
}

std::filesystem::path Machine::readable_slot_path(int slot) const
{
  const auto path = state_slot_path(slot);
  std::error_code ec;
  if (!m_sega_cd || path.empty() || std::filesystem::exists(path, ec) || ec)
    return path;

  // BIOS-only slots predate per-disc directories. Offer one only when
  // the stored system and disc match. load_state validates the entire state.
  const auto legacy = path.parent_path().parent_path() / path.filename();
  auto blob = state_read_bounded(legacy, kMaxStateBytes);
  if (!blob)
    return path;
  auto chunks = StateV3::deserialize(*blob);
  if (!chunks)
    return path;
  bool system_matches = false;
  bool disc_matches = false;
  for (const auto &chunk : *chunks) {
    ChunkReader r{chunk.data};
    if (chunk.id == fourcc("SYS0"))
      system_matches = r.u8() == static_cast<uint8_t>(system_kind()) && r.ok();
    if (chunk.id == fourcc("SCD0"))
      disc_matches = r.u64() == m_sega_cd->disc().identity() && r.ok();
  }
  return system_matches && disc_matches ? legacy : path;
}

std::expected<void, StateError> Machine::save_state_slot(int slot)
{
  if (slot < 0 || slot >= kStateSlotCount) {
    return std::unexpected(StateError::InvalidSlot);
  }
  if (m_rom.empty()) {
    return std::unexpected(StateError::NotLoaded);
  }

  const std::filesystem::path path = state_slot_path(slot);
  if (path.empty()) {
    return std::unexpected(StateError::Io);
  }

  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) {
    return std::unexpected(StateError::Io);
  }
#if !defined(_WIN32)
  std::filesystem::permissions(path.parent_path(),
                               std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace, ec);
  ec.clear();
#endif

  const std::string name = path.string();
  return save_state_impl(name, slot);
}

std::expected<void, StateError> Machine::load_state_slot(int slot)
{
  if (slot < 0 || slot >= kStateSlotCount) {
    return std::unexpected(StateError::InvalidSlot);
  }
  if (m_rom.empty()) {
    return std::unexpected(StateError::NotLoaded);
  }

  const std::filesystem::path path = readable_slot_path(slot);
  if (path.empty()) {
    return std::unexpected(StateError::Io);
  }
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    return std::unexpected(StateError::NoSlot);
  }

  const std::string name = path.string();
  return load_state(name);
}

time_t Machine::state_slot_date(int slot) const
{
  if (slot < 0 || slot >= kStateSlotCount) {
    return 0;
  }
  const std::filesystem::path path = readable_slot_path(slot);
  if (path.empty()) {
    return 0;
  }

  std::error_code ec;
  const std::filesystem::file_time_type file_time =
      std::filesystem::last_write_time(path, ec);
  if (ec) {
    return 0;
  }
  const auto system_time =
      std::chrono::time_point_cast<std::chrono::system_clock::duration>(
          file_time - std::filesystem::file_time_type::clock::now() +
          std::chrono::system_clock::now());
  return std::chrono::system_clock::to_time_t(system_time);
}

}  // namespace generator
