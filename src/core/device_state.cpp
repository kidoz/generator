/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "device_state.hpp"

#include "audio/psg.hpp"
#include "audio/ym3438.hpp"
#include "m68k/m68k.hpp"
#include "vdp/vdp.hpp"
#include "z80/z80.hpp"
#include <bit>
#include <cstring>

namespace generator {

StateChunk write_device_state(const M68k &device)
{
  const M68k::SavedState cpu = device.save();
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
  w.u8(device.refresh_phase());
  return {fourcc("M68K"), w.take_payload()};
}

bool read_device_state(ChunkReader &r, M68k &device, bool apply)
{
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
  if (refresh_phase >= M68k::kClocksBetweenRefreshStalls || cpu.queue_len > 2 ||
      cpu.fault_kind > (uint8_t)M68k::Fault::Kind::Stopped) {
    return false;
  }
  if (apply && r.ok()) {
    device.restore(cpu);
    device.restore_refresh_phase(refresh_phase);
  }
  return r.ok();
}

StateChunk write_device_state(const Z80Chip &device)
{
  const z80f::Snapshot snap = device.save();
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
  w.u64(device.t_states());
  w.u64(std::bit_cast<uint64_t>(device.mclk_remainder()));
  return {fourcc("Z80C"), w.take_payload()};
}

bool read_device_state(ChunkReader &r, Z80Chip &device, bool apply)
{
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
  const int64_t remainder = r.remaining() ? std::bit_cast<int64_t>(r.u64()) : 0;
  if (!Z80Chip::valid_mclk_remainder(remainder)) {
    return false;
  }
  if (apply && r.ok()) {
    device.restore(snap);
    device.restore_timing(tstates, remainder);
  }
  return r.ok();
}

StateChunk write_device_state(const Vdp &device)
{
  const Vdp::SavedState v = device.save();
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
  return {fourcc("VDP0"), w.take_payload()};
}

bool read_device_state(ChunkReader &r, Vdp &device, bool apply)
{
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
    device.restore(v);
  }
  return r.ok();
}

StateChunk write_device_state(const Ym3438 &device)
{
  const Ym3438::SavedState y = device.save();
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
  return {fourcc("YM34"), w.take_payload()};
}

bool read_device_state(ChunkReader &r, Ym3438 &device, bool apply)
{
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
    device.restore(y);
  }
  return r.ok();
}

StateChunk write_device_state(const Psg &device)
{
  const Psg::SavedState p = device.save();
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
  return {fourcc("PSG0"), w.take_payload()};
}

bool read_device_state(ChunkReader &r, Psg &device, bool apply)
{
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
    device.restore(p);
  }
  return r.ok();
}

}  // namespace generator
