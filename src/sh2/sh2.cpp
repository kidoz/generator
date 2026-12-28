/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sh2.hpp"
#include "sh2_opcode.hpp"

#include <algorithm>
#include <array>

namespace generator {

namespace {

using namespace sh2_detail;

// Pipeline properties depend only on the fetched instruction word. Both SH-2s
// share the same four-byte entry for each possible word.
struct OpcodeInfo {
  uint16_t load_destination : 3;
  uint16_t load_register : 4;
  uint16_t memory_accesses : 2;
  uint16_t multiplier : 3;
  uint16_t rewrites_pc : 1;
  uint16_t disables_interrupts : 1;
  uint16_t accesses_multiplier : 1;
  uint16_t load_use_regs = 0;
};
static_assert(sizeof(OpcodeInfo) == 4);

const auto kOpcodeInfo = [] {
  std::array<OpcodeInfo, 1u << 16> table{};
  for (size_t i = 0; i < table.size(); ++i) {
    const auto op = static_cast<uint16_t>(i);
    auto &info = table[i];
    uint8_t reg = 0;
    info.load_destination = loaded_destination(op, reg);
    info.load_register = reg;
    info.memory_accesses = memory_accesses(op);
    info.multiplier = multiplier(op);
    info.rewrites_pc = rewrites_pc(op);
    info.disables_interrupts = disables_interrupts(op);
    info.accesses_multiplier = accesses_multiplier(op);
    info.load_use_regs = load_use_regs(op);
  }
  return table;
}();

}  // namespace

Sh2::Sh2(Sh2BusInterface &bus)
    : m_bus(bus), m_cache(*this), m_dmac(*this),
      m_block_cache(std::make_unique<Sh2BlockCache>())
{
}

uint32_t Sh2::bus_read(uint32_t address, uint32_t size)
{
  if (!m_dmac_access) {
    if (m_dmac.blocks_cpu()) {
      m_cpu_bus_wait = true;
      return 0;
    }
    m_bus_access_count++;
    m_last_bus_addr = address;
    m_last_bus_write = false;
  }
  if (address < 0xFFFFFE00 && m_write_buffer != 0) {
    m_stall_cycles += m_write_buffer;
    m_write_buffer = 0;
  }
  m_stall_cycles += m_bsc.access_wait_states(
      address, false, m_bus.access_wait_states(address, false));
  uint32_t value = 0;
  if (size == 1)
    value = m_bus.read8(address);
  else if (size == 2)
    value = m_bus.read16(address);
  else
    value = m_bus.read32(address);
  m_bsc.record_access(address, false);
  return value;
}

void Sh2::bus_write(uint32_t address, uint32_t size, uint32_t value)
{
  if (!m_dmac_access) {
    if (m_dmac.blocks_cpu()) {
      m_cpu_bus_wait = true;
      return;
    }
    m_bus_access_count++;
    m_last_bus_addr = address;
    m_last_bus_write = true;
  }
  const uint32_t wait = m_bsc.access_wait_states(
      address, true, m_bus.access_wait_states(address, true));
  if (address < 0xFFFFFE00) {
    m_stall_cycles += m_write_buffer;
    m_write_buffer = wait;
    m_write_fresh = true;
  } else {
    m_stall_cycles += wait;
  }
  if (size == 1)
    m_bus.write8(address, value);
  else if (size == 2)
    m_bus.write16(address, value);
  else
    m_bus.write32(address, value);
  m_bsc.record_access(address, true);
}

bool Sh2::address_error(uint32_t address, uint32_t size, bool pc_relative)
{
  bool error = (address & (size - 1)) != 0;
  if (size == 1 && address >= 0xFFFFFF00)
    error = true;
  if (size == 4 && address >= 0xFFFFFE00 && address <= 0xFFFFFEFF &&
      (address < 0xFFFFFFE0 || address > 0xFFFFFFF8))
    error = true;
  if (pc_relative && ((address >= 0x40000000 && address < 0x60000000) ||
                      (address >= 0x60000000 && address <= 0x600003FF) ||
                      address >= 0xFFFFFE00))
    error = true;
  m_address_error |= error;
  return error;
}

uint8_t Sh2::read8(uint32_t address)
{
  if (address >= 0xFFFFFE00) [[unlikely]] {
    if (address_error(address, 1))
      return 0;
    m_irl_delay = 2;
    if (address >= 0xFFFFFE10 && address <= 0xFFFFFE19)
      return m_frt.read(address);
    if (address == 0xFFFFFE71 || address == 0xFFFFFE72)
      return m_dmac.read8(address);
    if (address == 0xFFFFFE92)
      return m_cache.read_ccr();
    if (address >= 0xFFFFFF00 && address <= 0xFFFFFF14) {
      stall_divu();
      return 0;
    }
  } else {
    m_irl_delay = 5;
  }
  const uint8_t value = m_cache.read8(address);
  m_stall_cycles += m_cache.take_wait_states();
  return value;
}

uint16_t Sh2::read16(uint32_t address, bool pc_relative, bool instruction)
{
  if (address_error(address, 2, pc_relative)) [[unlikely]]
    return 0;
  if (!instruction)
    m_irl_delay = address >= 0xFFFFFE00 ? 2 : 5;
  if (address >= 0xFFFFFE00) [[unlikely]] {
    if (address >= 0xFFFFFFE2 && address <= 0xFFFFFFFA) {
      if (!m_bsc_retry_full_saved) {
        m_bsc_retry_full = m_bsc.save();
        m_bsc_retry_full_saved = true;
      }
      return m_bsc.read16(address);
    }
    if (address >= 0xFFFFFF00 && address <= 0xFFFFFF14) {
      stall_divu();
      return m_divu.read16(address);
    }
    if (address >= 0xFFFFFE10 && address <= 0xFFFFFE19)
      return 0;
    switch (address) {
    case 0xFFFFFEE2:
    case 0xFFFFFEE0:
    case 0xFFFFFE60:
    case 0xFFFFFE62:
    case 0xFFFFFE64:
    case 0xFFFFFE66:
    case 0xFFFFFE68:
    case 0xFFFFFEE4:
      return m_intc.read16(address);
    default:
      break;
    }
  }
  const uint16_t value = m_cache.read16(address, instruction);
  m_stall_cycles += m_cache.take_wait_states();
  return value;
}

uint32_t Sh2::read32(uint32_t address, bool pc_relative, bool instruction)
{
  if (address_error(address, 4, pc_relative)) [[unlikely]]
    return 0;
  if (!instruction)
    m_irl_delay = address >= 0xFFFFFE00 ? 2 : 5;
  if (address >= 0xFFFFFE00) [[unlikely]] {
    if (address >= 0xFFFFFFE0 && address <= 0xFFFFFFF8) {
      if (!m_bsc_retry_full_saved) {
        m_bsc_retry_full = m_bsc.save();
        m_bsc_retry_full_saved = true;
      }
      return m_bsc.read32(address);
    }
    if (address >= 0xFFFFFF00 && address <= 0xFFFFFF14) {
      stall_divu();
      return m_divu.read32(address);
    }
    if (address >= 0xFFFFFE10 && address <= 0xFFFFFE19)
      return 0;
    if (address >= 0xFFFFFF80 && address <= 0xFFFFFFB0)
      return m_dmac.read32(address);
  }
  const uint32_t value = m_cache.read32(address, instruction);
  m_stall_cycles += m_cache.take_wait_states();
  return value;
}

void Sh2::write8(uint32_t address, uint8_t value)
{
  if (address >= 0xFFFFFE00) [[unlikely]] {
    if (address_error(address, 1))
      return;
    if (address >= 0xFFFFFE10 && address <= 0xFFFFFE19) {
      m_frt.write(address, value);
      return;
    }
    if (address == 0xFFFFFE71 || address == 0xFFFFFE72) {
      m_dmac.write8(address, value);
      return;
    }
    if (address == 0xFFFFFE92) {
      m_cache.write_ccr(value);
      return;
    }
    if (address >= 0xFFFFFF00 && address <= 0xFFFFFF14) {
      stall_divu();
      return;
    }
  }
  m_cache.write8(address, value);
  m_stall_cycles += m_cache.take_wait_states();
}

void Sh2::write16(uint32_t address, uint16_t value)
{
  if (address_error(address, 2)) [[unlikely]]
    return;
  if (address >= 0xFFFFFE00) [[unlikely]] {
    if (address >= 0xFFFFFFE2 && address <= 0xFFFFFFFA) {
      if (!m_bsc_retry_full_saved) {
        m_bsc_retry_full = m_bsc.save();
        m_bsc_retry_full_saved = true;
      }
      m_bsc.write16(address, value);
      return;
    }
    if (address >= 0xFFFFFF00 && address <= 0xFFFFFF14) {
      stall_divu();
      m_divu.write16(address, value);
      return;
    }
    if (address >= 0xFFFFFE10 && address <= 0xFFFFFE19)
      return;
    switch (address) {
    case 0xFFFFFEE2:
    case 0xFFFFFEE0:
    case 0xFFFFFE60:
    case 0xFFFFFE62:
    case 0xFFFFFE64:
    case 0xFFFFFE66:
    case 0xFFFFFE68:
    case 0xFFFFFEE4:
      m_intc.write16(address, value);
      return;
    default:
      break;
    }
  }
  m_cache.write16(address, value);
  m_stall_cycles += m_cache.take_wait_states();
}

void Sh2::write32(uint32_t address, uint32_t value)
{
  if (address_error(address, 4)) [[unlikely]]
    return;
  if (address >= 0xFFFFFE00) [[unlikely]] {
    if (address >= 0xFFFFFFE0 && address <= 0xFFFFFFF8) {
      if (!m_bsc_retry_full_saved) {
        m_bsc_retry_full = m_bsc.save();
        m_bsc_retry_full_saved = true;
      }
      m_bsc.write32(address, value);
      return;
    }
    if (address >= 0xFFFFFF00 && address <= 0xFFFFFF14) {
      stall_divu();
      m_divu.write32(address, value);
      return;
    }
    if (address >= 0xFFFFFE10 && address <= 0xFFFFFE19)
      return;
    if (address >= 0xFFFFFF80 && address <= 0xFFFFFFB0) {
      m_dmac.write32(address, value);
      return;
    }
  }
  m_cache.write32(address, value);
  m_stall_cycles += m_cache.take_wait_states();
}

uint32_t Sh2::read_operand(uint32_t address, uint32_t size)
{
  if (size == 0)
    return (int8_t)read8(address);
  if (size == 1)
    return (int16_t)read16(address);
  return read32(address);
}

void Sh2::write_operand(uint32_t address, uint32_t size, uint32_t value)
{
  if (size == 0)
    write8(address, (uint8_t)value);
  else if (size == 1)
    write16(address, (uint16_t)value);
  else
    write32(address, value);
}

void Sh2::stall_divu()
{
  if (!m_divu.busy())
    return;
  const uint32_t stall = m_divu.remaining_cycles();
  m_divu.advance(stall);
  m_stall_cycles += stall;
}

[[gnu::noinline]] void Sh2::dispatch_peripheral_interrupts()
{
  if (m_divu.overflow_interrupt_pending())
    request_interrupt(m_divu.vector(), m_intc.divu_priority());
  if (m_dmac.completion_pending(0))
    request_interrupt(m_dmac.vector(0), m_intc.dmac_priority());
  if (m_dmac.completion_pending(1))
    request_interrupt(m_dmac.vector(1), m_intc.dmac_priority());
  if (m_dmac.take_address_error()) {
    m_pending_vector = 10;
    m_pending_level = 17;
  }
  if (m_bsc.compare_interrupt_pending())
    request_interrupt(m_intc.bsc_compare_vector(), m_intc.bsc_priority());
  if (m_frt.compare_interrupt_pending())
    request_interrupt(m_intc.frt_compare_vector(), m_intc.frt_priority());
  if (m_frt.overflow_interrupt_pending())
    request_interrupt(m_intc.frt_overflow_vector(), m_intc.frt_priority());
}

uint32_t Sh2::advance_cycles(uint32_t cycles)
{
  m_stall_cycles = 0;
  const uint8_t irl_level = m_intc.irl_level();
  const bool new_irl_request = irl_level != 0 && m_irl_delay <= cycles &&
                               irl_level > ((m_sr >> 4) & 0xF) &&
                               irl_level > m_pending_level;
  if (new_irl_request)
    cycles += 2;
  m_frt.advance(cycles);
  m_bsc.advance(cycles);
  m_divu.advance(cycles);
  m_dmac.advance(cycles);
  const bool any_peripheral_irq =
      m_dmac.completion_pending(0) | m_dmac.completion_pending(1) |
      m_dmac.address_error_pending() | m_divu.overflow_interrupt_pending() |
      m_bsc.compare_interrupt_pending() | m_frt.compare_interrupt_pending() |
      m_frt.overflow_interrupt_pending();
  if (any_peripheral_irq) [[unlikely]]
    dispatch_peripheral_interrupts();
  m_irl_delay = static_cast<uint8_t>(m_irl_delay -
                                     std::min<uint32_t>(m_irl_delay, cycles));
  if (m_intc.irl_level() != 0 && m_irl_delay == 0) [[unlikely]]
    request_interrupt(m_intc.irl_vector(), m_intc.irl_level());
  const uint32_t drain = cycles - (m_write_fresh && cycles != 0 ? 1u : 0u);
  m_write_buffer -= std::min(m_write_buffer, drain);
  m_write_fresh = false;
  return cycles + m_stall_cycles;
}

void Sh2::set_nmi_level(bool asserted)
{
  if (m_intc.set_nmi_level(asserted))
    request_nmi();
}

void Sh2::reset()
{
  m_r.fill(0);
  m_pc = read32(0);
  m_r[15] = read32(4);
  m_mach = 0;
  m_macl = 0;
  m_pr = 0;
  m_gbr = 0;
  m_vbr = 0;
  m_branch_target = 0;
  m_stall_cycles = 0;
  m_sr = 0xF0;
  m_delay_slots = 0;
  m_pending_vector = 0;
  m_pending_level = 0;
  m_divu.reset();
  m_frt.reset();
  m_intc.reset();
  m_dmac.reset();
  m_cache.reset();
  m_bsc.reset();
  m_fault = Fault::None;
  m_address_error = false;
  m_load_destination = LoadNone;
  m_load_register = 0;
  m_multiplier = MultiplyNone;
  m_multiplier_gap = 0;
  m_fetch_valid = 0;
  m_fetch_address = 0;
  m_fetch_data = 0;
  m_fetch_ahead = {};
  m_write_buffer = 0;
  m_write_fresh = false;
  m_interrupt_block = false;
  m_irl_delay = 0;
  m_wait_valid = false;
  m_block_cache->clear();
}

uint16_t Sh2::fetch16()
{
  const uint32_t address = m_pc & ~3u;
  if (!m_fetch_valid || m_fetch_address != address) {
    if (m_fetch_ahead[0].valid && m_fetch_ahead[0].address == address) {
      m_fetch_data = m_fetch_ahead[0].data;
      m_fetch_address = address;
      m_fetch_valid = 1;
      m_fetch_ahead[0] = {};
    } else if (m_fetch_ahead[1].valid && m_fetch_ahead[1].address == address) {
      m_fetch_data = m_fetch_ahead[1].data;
      m_fetch_address = address;
      m_fetch_valid = 1;
      m_fetch_ahead[1] = {};
    } else if (address < 0xFFFFFE00) [[likely]] {
      m_fetch_data = m_cache.read32(address, true);
      m_stall_cycles += m_cache.take_wait_states();
      m_fetch_address = address;
      m_fetch_valid = !m_address_error;
    } else {
      m_fetch_data = read32(address, false, true);
      m_fetch_address = address;
      m_fetch_valid = !m_address_error;
    }
  }
  const uint32_t shift = ((~m_pc) & 2u) << 3;
  const uint16_t opcode = static_cast<uint16_t>(m_fetch_data >> shift);
  m_pc += 2;
  return opcode;
}

void Sh2::prefetch(uint32_t address)
{
  clear_fetch_ahead();
  if ((address & 1) != 0 || address >= 0xFFFFFE00) {
    m_fetch_valid = 0;
    return;
  }
  const uint32_t aligned = address & ~3u;
  m_fetch_data = m_cache.read32(aligned, true);
  m_stall_cycles += m_cache.take_wait_states();
  m_fetch_address = aligned;
  m_fetch_valid = !m_address_error;
}

Sh2::FetchAheadState *Sh2::prefetch_slot(uint32_t aligned)
{
  if (m_fetch_ahead[0].valid && m_fetch_ahead[0].address == aligned)
    return nullptr;
  if (m_fetch_ahead[1].valid && m_fetch_ahead[1].address == aligned)
    return nullptr;
  if (!m_fetch_ahead[0].valid)
    return &m_fetch_ahead[0];
  if (!m_fetch_ahead[1].valid)
    return &m_fetch_ahead[1];
  return nullptr;
}

void Sh2::prefetch_ahead(uint32_t address)
{
  if ((address & 1) != 0 || address >= 0xFFFFFE00)
    return;
  const uint32_t aligned = address & ~3u;
  auto *slot = prefetch_slot(aligned);
  if (!slot)
    return;
  const uint32_t data = m_cache.read32(aligned, true);
  m_stall_cycles += m_cache.take_wait_states();
  *slot = {1, aligned, data};
}

void Sh2::clear_fetch_ahead()
{
  for (auto &entry : m_fetch_ahead)
    entry = {};
}

void Sh2::discard_fetch(uint32_t address)
{
  if ((address & 1) != 0 || address >= 0xFFFFFE00)
    return;
  (void)m_cache.read32(address & ~3u, true);
  m_stall_cycles += m_cache.take_wait_states();
}

void Sh2::branch(uint32_t target, bool link)
{
  m_fetch_valid = 0;
  if (link) {
    m_pr = m_pc + 2;
  }
  m_branch_target = target;
  m_delay_slots = 1;
}

uint32_t Sh2::enter_exception(uint8_t vector, uint32_t return_pc, uint8_t level)
{
  m_interrupt_block = false;
  m_fetch_valid = 0;
  clear_fetch_ahead();
  m_address_error = false;
  m_r[15] -= 4;
  write32(m_r[15], m_sr);
  m_r[15] -= 4;
  write32(m_r[15], return_pc);
  if (level != 0) {
    const uint8_t mask_level = level > 15 ? 15 : level;
    m_sr = (m_sr & 0xFF0F) | (mask_level << 4);
  }
  m_pc = read32(m_vbr + (uint32_t)vector * 4);
  m_branch_target = 0;
  m_delay_slots = 0;
  const uint32_t cycles = level == 0 ? 8 : 9;
  if (m_address_error && vector != 9) {
    m_address_error = false;
    return cycles + enter_exception(9, m_pc, 0);
  }
  m_address_error = false;
  return cycles;
}

bool Sh2::request_interrupt(uint8_t vector, uint8_t level)
{
  const uint8_t mask = (m_sr >> 4) & 0xF;
  if (level == 0 || level > 15 || level <= mask) {
    return false;
  }
  if (level > m_pending_level) {
    m_pending_vector = vector;
    m_pending_level = level;
  }
  return true;
}

void Sh2::request_nmi()
{
  m_dmac.set_nmi();
  if (m_pending_level > 16)
    return;
  m_pending_vector = 11;
  m_pending_level = 16;
}

void Sh2::illegal()
{
  m_fault = Fault::IllegalOpcode;
}

[[gnu::noinline]] void Sh2::save_retry_state(RetryState &state) const
{
  state.r = m_r;
  state.mach = m_mach;
  state.macl = m_macl;
  state.pr = m_pr;
  state.gbr = m_gbr;
  state.vbr = m_vbr;
  state.pc = m_pc;
  state.branch_target = m_branch_target;
  state.stall_cycles = m_stall_cycles;
  state.sr = m_sr;
  state.delay_slots = m_delay_slots;
  state.pending_vector = m_pending_vector;
  state.pending_level = m_pending_level;
  state.fault = m_fault;
  state.address_error = m_address_error;
  state.load_destination = m_load_destination;
  state.load_register = m_load_register;
  state.multiplier = m_multiplier;
  state.multiplier_gap = m_multiplier_gap;
  state.fetch_valid = m_fetch_valid;
  state.fetch_address = m_fetch_address;
  state.fetch_data = m_fetch_data;
  state.fetch_ahead = m_fetch_ahead;
  state.write_buffer = m_write_buffer;
  state.write_fresh = m_write_fresh;
  state.interrupt_block = m_interrupt_block;
  state.irl_delay = m_irl_delay;
  state.bsc_access = m_bsc.save_access();
}

[[gnu::noinline]] void Sh2::restore_retry_state(const RetryState &state)
{
  m_r = state.r;
  m_mach = state.mach;
  m_macl = state.macl;
  m_pr = state.pr;
  m_gbr = state.gbr;
  m_vbr = state.vbr;
  m_pc = state.pc;
  m_branch_target = state.branch_target;
  m_stall_cycles = state.stall_cycles;
  m_sr = state.sr;
  m_delay_slots = state.delay_slots;
  m_pending_vector = state.pending_vector;
  m_pending_level = state.pending_level;
  m_fault = state.fault;
  m_address_error = state.address_error;
  m_load_destination = state.load_destination;
  m_load_register = state.load_register;
  m_multiplier = state.multiplier;
  m_multiplier_gap = state.multiplier_gap;
  m_fetch_valid = state.fetch_valid;
  m_fetch_address = state.fetch_address;
  m_fetch_data = state.fetch_data;
  m_write_buffer = state.write_buffer;
  m_fetch_ahead = state.fetch_ahead;
  m_write_fresh = state.write_fresh;
  m_interrupt_block = state.interrupt_block;
  m_irl_delay = state.irl_delay;
  if (m_bsc_retry_full_saved) [[unlikely]]
    m_bsc.restore(m_bsc_retry_full);
  else
    m_bsc.restore_access(state.bsc_access);
}

bool Sh2::defer_gbr_load()
{
  // MOV.{B,W,L} @(disp,GBR),R0 at the start of a buffered longword.
  // This alignment has one prefetch before the operand and none after it.
  const uint32_t group = m_fetch_data >> 24;
  if (group < 0xC4 || group > 0xC6 || !m_fetch_valid ||
      m_pc != m_fetch_address || m_pc >= 0x20000000 || m_delay_slots ||
      m_pending_level || m_fault != Fault::None || m_dmac.blocks_cpu())
    return false;
  const uint32_t size = 1u << (group - 0xC4);
  const uint32_t address = m_gbr + ((m_fetch_data >> 16) & 0xFF) * size;
  if ((address >> 29) != 1 || (address & (size - 1)) != 0)
    return false;

  // Retry rolls back the prefetch queue but keeps the cache effects.
  // A queued word or full queue needs no fetch. Otherwise the cache must
  // handle a hit, or let the interpreter issue the fetch on the bus first.
  const uint32_t next = m_pc + 4;
  if (prefetch_slot(next))
    return m_cache.defer_read_after_prefetch(next, address, size);
  return m_bus.defer_read(address, size);
}

uint32_t Sh2::step()
{
  if (m_wait_valid) {
    if (m_pending_level == 0 && !m_dmac.blocks_cpu() &&
        !m_bus.can_access(m_wait_addr, m_wait_write)) {
      return advance_cycles(1);
    }
    m_wait_valid = false;
  }
  (void)m_bus.take_access_wait();
  m_cpu_bus_wait = false;
  if (defer_gbr_load())
    return advance_cycles(1);
  m_cache_filled = false;
  m_bsc_retry_full_saved = false;
  m_bus_access_count = 0;
  RetryState checkpoint;
  save_retry_state(checkpoint);
  const uint32_t cycles = execute_step();
  const bool bus_wait =
      m_bus_access_count != 0 ? m_bus.take_access_wait() : false;
  if (m_cpu_bus_wait || bus_wait) [[unlikely]] {
    const bool can_cache_wait =
        bus_wait && !m_cpu_bus_wait && !m_cache_filled &&
        m_bus_access_count == 1 && m_last_bus_addr >= 0x20000000 &&
        checkpoint.delay_slots == 0 && checkpoint.pending_level == 0 &&
        checkpoint.fault == Fault::None && !m_dmac.blocks_cpu();
    restore_retry_state(checkpoint);
    m_cpu_bus_wait = false;
    if (can_cache_wait) {
      m_wait_valid = true;
      m_wait_addr = m_last_bus_addr;
      m_wait_write = m_last_bus_write;
    }
    return advance_cycles(1);
  }
  return advance_cycles(cycles);
}

uint32_t Sh2::execute_step()
{
  if (m_fault != Fault::None) {
    return 0;
  }
  m_address_error = false;
  if (m_delay_slots == 0 && ((m_pc & 1) || m_pc >= 0xFFFFFE00)) {
    discard_fetch(m_pc);
    const uint32_t exception_cycles = enter_exception(9, m_pc, 0);
    return m_stall_cycles + exception_cycles;
  }
  if (m_pending_level != 0 &&
      (m_pending_level > 15 || m_pending_level > ((m_sr >> 4) & 0xF)) &&
      m_delay_slots == 0 && !m_interrupt_block) {
    const uint8_t vector = m_pending_vector;
    const uint8_t level = m_pending_level;
    m_pending_level = 0;
    discard_fetch(m_pc);
    const uint32_t exception_cycles =
        enter_exception(vector, m_pc, level == 17 ? 0 : level);
    return m_stall_cycles + exception_cycles;
  }
  m_interrupt_block = false;
  m_stall_cycles = 0;
  const bool was_delayed = m_delay_slots != 0;
  const uint32_t delayed_target = m_branch_target;
  const uint16_t op = fetch16();
  const OpcodeInfo &info = kOpcodeInfo[op];
  if (was_delayed && info.rewrites_pc) {
    const uint32_t exception_cycles = enter_exception(6, delayed_target, 0);
    return m_stall_cycles + exception_cycles;
  }
  if (was_delayed)
    prefetch(delayed_target);
  const uint32_t instruction_pc = m_pc - 2;
  const uint8_t accesses = info.memory_accesses;
  if (!was_delayed && accesses != 0)
    prefetch_ahead(instruction_pc + ((instruction_pc & 2) != 0 ? 2 : 4));
  const uint32_t n = (op >> 8) & 0xF;
  const uint32_t m = (op >> 4) & 0xF;
  const uint32_t size = op & 3;
  const uint32_t low = op & 0xF;
  const uint32_t imm = op & 0xFF;
  uint32_t cycles = 1;

  switch (op >> 12) {
  case 0:
    switch (low) {
    case 2:
      if (m < 3) {
        const uint32_t values[] = {m_sr, m_gbr, m_vbr};
        m_r[n] = values[m];
      } else {
        illegal();
      }
      break;
    case 3:
      if ((op & 0xF0) == 0) {
        branch(m_pc + 2 + m_r[n], true);
        cycles = 2;
      } else if ((op & 0xF0) == 0x20) {
        branch(m_pc + 2 + m_r[n], false);
        cycles = 2;
      } else {
        illegal();
      }
      break;
    case 4:
    case 5:
    case 6:
      write_operand(m_r[0] + m_r[n], size, m_r[m]);
      break;
    case 7:
      m_macl = (uint32_t)((uint64_t)m_r[n] * m_r[m]);
      cycles = 2;
      break;
    case 8:
      if (op == 0x0008)
        m_sr &= ~1;
      else if (op == 0x0018)
        m_sr |= 1;
      else if (op == 0x0028) {
        m_mach = 0;
        m_macl = 0;
      } else
        illegal();
      break;
    case 9:
      if (op == 0x0009) {
      } else if (op == 0x0019) {
        m_sr &= ~7;
      } else if ((op & 0xFF) == 0x29) {
        m_r[n] = m_sr & 1;
      } else {
        illegal();
      }
      break;
    case 0xA:
      if (m < 3) {
        const uint32_t values[] = {m_mach, m_macl, m_pr};
        m_r[n] = values[m];
      } else {
        illegal();
      }
      break;
    case 0xB:
      if (op == 0x000B) {
        branch(m_pr, false);
        cycles = 2;
      } else if (op == 0x001B) {
        cycles = 3;
      } else if (op == 0x002B) {
        if (was_delayed) {
          illegal();
        } else {
          const uint32_t target = read32(m_r[15]);
          m_sr = read32(m_r[15] + 4) & 0x3F3;
          m_r[15] += 8;
          branch(target, false);
          cycles = 4;
        }
      } else {
        illegal();
      }
      break;
    case 0xC:
    case 0xD:
    case 0xE:
      m_r[n] = read_operand(m_r[0] + m_r[m], size);
      break;
    case 0xF: {
      const int64_t product =
          (int64_t)(int32_t)read32(m_r[n]) * (int32_t)read32(m_r[m]);
      accumulate(m_mach, m_macl, product);
      m_r[n] += 4;
      m_r[m] += 4;
      cycles = 3;
      break;
    }
    }
    break;
  case 1:
    write32(m_r[n] + (op & 0xF) * 4, m_r[m]);
    break;
  case 2:
    switch (low) {
    case 0:
    case 1:
    case 2:
      write_operand(m_r[n], size, m_r[m]);
      break;
    case 4:
    case 5:
    case 6:
      m_r[n] -= 1u << size;
      write_operand(m_r[n], size, m_r[m]);
      break;
    case 7: {
      const bool q = (m_r[n] & 0x80000000) != 0;
      const bool divisor_negative = (m_r[m] & 0x80000000) != 0;
      m_sr = (m_sr & ~7) | (q ? 2 : 0) | (divisor_negative ? 4 : 0) |
             (q != divisor_negative);
      break;
    }
    case 8:
      set_t(m_sr, (m_r[n] & m_r[m]) == 0);
      break;
    case 9:
      m_r[n] &= m_r[m];
      break;
    case 0xA:
      m_r[n] ^= m_r[m];
      break;
    case 0xB:
      m_r[n] |= m_r[m];
      break;
    case 0xC: {
      const uint32_t bytes = m_r[n] ^ m_r[m];
      const bool equal = (bytes & 0xFF) == 0 || (bytes & 0xFF00) == 0 ||
                         (bytes & 0xFF0000) == 0 || (bytes & 0xFF000000) == 0;
      set_t(m_sr, equal);
      break;
    }
    case 0xD:
      m_r[n] = (m_r[n] >> 16) | (m_r[m] << 16);
      break;
    case 0xE:
      m_macl = (uint32_t)(uint16_t)m_r[n] * (uint32_t)(uint16_t)m_r[m];
      break;
    case 0xF:
      m_macl = (uint32_t)((int16_t)m_r[n] * (int16_t)m_r[m]);
      break;
    default:
      illegal();
      break;
    }
    break;
  case 3:
    switch (low) {
    case 0:
      set_t(m_sr, m_r[n] == m_r[m]);
      break;
    case 2:
      set_t(m_sr, m_r[n] >= m_r[m]);
      break;
    case 3:
      set_t(m_sr, (int32_t)m_r[n] >= (int32_t)m_r[m]);
      break;
    case 4: {
      const bool old_q = (m_sr & 2) != 0;
      const bool divisor_negative = (m_sr & 4) != 0;
      bool q = (m_r[n] & 0x80000000) != 0;
      m_r[n] = (m_r[n] << 1) | (m_sr & 1);
      const uint32_t shifted = m_r[n];
      if (!old_q) {
        if (!divisor_negative) {
          m_r[n] -= m_r[m];
          q ^= m_r[n] > shifted;
        } else {
          m_r[n] += m_r[m];
          q ^= m_r[n] >= shifted;
        }
      } else {
        if (!divisor_negative) {
          m_r[n] += m_r[m];
          q ^= m_r[n] < shifted;
        } else {
          m_r[n] -= m_r[m];
          q ^= m_r[n] <= shifted;
        }
      }
      m_sr = (m_sr & ~2) | (q ? 2 : 0);
      set_t(m_sr, q == divisor_negative);
      break;
    }
    case 5: {
      const uint64_t result = (uint64_t)m_r[n] * m_r[m];
      m_mach = result >> 32;
      m_macl = (uint32_t)result;
      cycles = 2;
      break;
    }
    case 6:
      set_t(m_sr, m_r[n] > m_r[m]);
      break;
    case 7:
      set_t(m_sr, (int32_t)m_r[n] > (int32_t)m_r[m]);
      break;
    case 8:
      m_r[n] -= m_r[m];
      break;
    case 0xA: {
      const uint64_t result = (uint64_t)m_r[n] - m_r[m] - (m_sr & 1);
      m_r[n] = (uint32_t)result;
      set_t(m_sr, (result >> 32 & 1) != 0);
      break;
    }
    case 0xB: {
      const uint32_t left = m_r[m];
      const uint32_t right = m_r[n];
      const uint32_t result = right - left;
      m_r[n] = result;
      set_t(m_sr, ((right ^ left) & (right ^ result) & 0x80000000) != 0);
      break;
    }
    case 0xC:
      m_r[n] += m_r[m];
      break;
    case 0xD: {
      const int64_t result = (int64_t)(int32_t)m_r[n] * (int32_t)m_r[m];
      m_mach = (uint32_t)((uint64_t)result >> 32);
      m_macl = (uint32_t)result;
      cycles = 2;
      break;
    }
    case 0xE: {
      const uint64_t result = (uint64_t)m_r[n] + m_r[m] + (m_sr & 1);
      m_r[n] = (uint32_t)result;
      set_t(m_sr, (result >> 32 & 1) != 0);
      break;
    }
    case 0xF: {
      const uint32_t left = m_r[m];
      const uint32_t right = m_r[n];
      const uint32_t result = right + left;
      m_r[n] = result;
      set_t(m_sr, (~(right ^ left) & (right ^ result) & 0x80000000) != 0);
      break;
    }
    default:
      illegal();
      break;
    }
    break;
  case 4:
    switch (low) {
    case 0xC: {
      const int32_t shift = m_r[m];
      if (shift >= 0) {
        m_r[n] <<= shift & 31;
      } else {
        const uint32_t amount = ((~shift) & 31) + 1;
        m_r[n] = amount == 32 ? (uint32_t)((int32_t)m_r[n] >> 31)
                              : (uint32_t)((int32_t)m_r[n] >> amount);
      }
      break;
    }
    case 0xD: {
      const int32_t shift = m_r[m];
      if (shift >= 0) {
        m_r[n] <<= shift & 31;
      } else {
        const uint32_t amount = ((~shift) & 31) + 1;
        m_r[n] = amount == 32 ? 0 : m_r[n] >> amount;
      }
      break;
    }
    case 0xF: {
      const int64_t product =
          (int64_t)(int16_t)read16(m_r[n]) * (int16_t)read16(m_r[m]);
      accumulate(m_mach, m_macl, product);
      m_r[n] += 2;
      m_r[m] += 2;
      cycles = 3;
      break;
    }
    default:
      switch (op & 0xFF) {
      case 0x00:
        set_t(m_sr, (m_r[n] & 0x80000000) != 0);
        m_r[n] <<= 1;
        break;
      case 0x01:
        set_t(m_sr, (m_r[n] & 1) != 0);
        m_r[n] >>= 1;
        break;
      case 0x02:
        m_r[n] -= 4;
        write32(m_r[n], m_mach);
        break;
      case 0x03:
        m_r[n] -= 4;
        write32(m_r[n], m_sr);
        cycles = 2;
        break;
      case 0x04:
        set_t(m_sr, (m_r[n] & 0x80000000) != 0);
        m_r[n] = (m_r[n] << 1) | (m_r[n] >> 31);
        break;
      case 0x05:
        set_t(m_sr, (m_r[n] & 1) != 0);
        m_r[n] = (m_r[n] >> 1) | (m_r[n] << 31);
        break;
      case 0x06:
        m_mach = read32(m_r[n]);
        m_r[n] += 4;
        break;
      case 0x07:
        m_sr = read32(m_r[n]);
        m_r[n] += 4;
        cycles = 3;
        break;
      case 0x08:
        m_r[n] <<= 2;
        break;
      case 0x09:
        m_r[n] >>= 2;
        break;
      case 0x0A:
        m_mach = m_r[n];
        break;
      case 0x0B:
        branch(m_r[n], true);
        cycles = 2;
        break;
      case 0x0E:
        m_sr = m_r[n];
        break;
      case 0x10:
        m_r[n]--;
        set_t(m_sr, m_r[n] == 0);
        break;
      case 0x11:
        set_t(m_sr, (int32_t)m_r[n] >= 0);
        break;
      case 0x12:
        m_r[n] -= 4;
        write32(m_r[n], m_macl);
        break;
      case 0x13:
        m_r[n] -= 4;
        write32(m_r[n], m_gbr);
        cycles = 2;
        break;
      case 0x15:
        set_t(m_sr, (int32_t)m_r[n] > 0);
        break;
      case 0x16:
        m_macl = read32(m_r[n]);
        m_r[n] += 4;
        break;
      case 0x17:
        m_gbr = read32(m_r[n]);
        m_r[n] += 4;
        cycles = 3;
        break;
      case 0x18:
        m_r[n] <<= 8;
        break;
      case 0x19:
        m_r[n] >>= 8;
        break;
      case 0x1A:
        m_macl = m_r[n];
        break;
      case 0x1E:
        m_gbr = m_r[n];
        break;
      case 0x20:
        set_t(m_sr, (m_r[n] & 0x80000000) != 0);
        m_r[n] <<= 1;
        break;
      case 0x21:
        set_t(m_sr, (m_r[n] & 1) != 0);
        m_r[n] = (int32_t)m_r[n] >> 1;
        break;
      case 0x22:
        m_r[n] -= 4;
        write32(m_r[n], m_pr);
        break;
      case 0x23:
        m_r[n] -= 4;
        write32(m_r[n], m_vbr);
        cycles = 2;
        break;
      case 0x24: {
        const uint32_t old = m_r[n];
        m_r[n] = (old << 1) | (m_sr & 1);
        set_t(m_sr, (old & 0x80000000) != 0);
        break;
      }
      case 0x25: {
        const uint32_t old = m_r[n];
        m_r[n] = (old >> 1) | ((m_sr & 1) << 31);
        set_t(m_sr, (old & 1) != 0);
        break;
      }
      case 0x26:
        m_pr = read32(m_r[n]);
        m_r[n] += 4;
        break;
      case 0x27:
        m_vbr = read32(m_r[n]);
        m_r[n] += 4;
        cycles = 3;
        break;
      case 0x28:
        m_r[n] <<= 16;
        break;
      case 0x29:
        m_r[n] >>= 16;
        break;
      case 0x2A:
        m_pr = m_r[n];
        break;
      case 0x2B:
        branch(m_r[n], false);
        cycles = 2;
        break;
      case 0x2E:
        m_vbr = m_r[n];
        break;
      default:
        illegal();
        break;
      }
      break;
    }
    break;
  case 5:
    m_r[n] = read32(m_r[m] + (op & 0xF) * 4);
    break;
  case 6:
    switch (low) {
    case 0:
    case 1:
    case 2:
      m_r[n] = read_operand(m_r[m], size);
      break;
    case 3:
      m_r[n] = m_r[m];
      break;
    case 4:
    case 5:
    case 6: {
      const uint32_t value = read_operand(m_r[m], size);
      m_r[m] += 1u << size;
      m_r[n] = value;
      break;
    }
    case 7:
      m_r[n] = ~m_r[m];
      break;
    case 8:
      m_r[n] = (m_r[m] & 0xFFFF0000) | ((m_r[m] & 0xFF00) >> 8) |
               ((m_r[m] & 0xFF) << 8);
      break;
    case 9:
      m_r[n] = (m_r[m] << 16) | (m_r[m] >> 16);
      break;
    case 0xA: {
      const uint64_t result = (uint64_t)0 - m_r[m] - (m_sr & 1);
      m_r[n] = (uint32_t)result;
      set_t(m_sr, (result >> 32 & 1) != 0);
      break;
    }
    case 0xB:
      m_r[n] = 0 - m_r[m];
      break;
    case 0xC:
      m_r[n] = (uint8_t)m_r[m];
      break;
    case 0xD:
      m_r[n] = (uint16_t)m_r[m];
      break;
    case 0xE:
      m_r[n] = (int8_t)m_r[m];
      break;
    case 0xF:
      m_r[n] = (int16_t)m_r[m];
      break;
    }
    break;
  case 7:
    m_r[n] += (int8_t)imm;
    break;
  case 8:
    switch (n) {
    case 0:
    case 1:
    case 2:
      write_operand(m_r[m] + (imm & 0xF) * (1u << n), n, m_r[0]);
      break;
    case 4:
    case 5:
    case 6:
      m_r[0] = read_operand(m_r[m] + (imm & 0xF) * (1u << (n - 4)), n - 4);
      break;
    case 8:
      set_t(m_sr, m_r[0] == (uint32_t)(int8_t)imm);
      break;
    case 9:
      if (m_sr & 1) {
        discard_fetch(m_pc + 2);
        m_pc += 2 + sign_extend<8>(imm) * 2;
        m_fetch_valid = 0;
        prefetch(m_pc);
        cycles = 3;
      }
      break;
    case 0xB:
      if (!(m_sr & 1)) {
        discard_fetch(m_pc + 2);
        m_pc += 2 + sign_extend<8>(imm) * 2;
        m_fetch_valid = 0;
        prefetch(m_pc);
        cycles = 3;
      }
      break;
    case 0xD:
      if (m_sr & 1) {
        branch(m_pc + 2 + sign_extend<8>(imm) * 2, false);
        cycles = 2;
      }
      break;
    case 0xF:
      if (!(m_sr & 1)) {
        branch(m_pc + 2 + sign_extend<8>(imm) * 2, false);
        cycles = 2;
      }
      break;
    default:
      illegal();
      break;
    }
    break;
  case 9:
    m_r[n] = (int16_t)read16(m_pc + 2 + imm * 2, true);
    break;
  case 0xA:
    branch(m_pc + 2 + sign_extend<12>(op & 0xFFF) * 2, false);
    cycles = 2;
    break;
  case 0xB:
    branch(m_pc + 2 + sign_extend<12>(op & 0xFFF) * 2, true);
    cycles = 2;
    break;
  case 0xC:
    switch (n) {
    case 0:
    case 1:
    case 2:
      write_operand(m_gbr + imm * (1u << n), n, m_r[0]);
      break;
    case 3:
      if (was_delayed)
        illegal();
      else {
        discard_fetch(m_pc);
        discard_fetch(m_pc + 2);
        cycles = enter_exception(imm, m_pc, 0);
      }
      break;
    case 4:
    case 5:
    case 6:
      m_r[0] = read_operand(m_gbr + imm * (1u << (n - 4)), n - 4);
      break;
    case 7:
      m_r[0] = ((m_pc + 2) & ~3u) + imm * 4;
      break;
    case 8:
      set_t(m_sr, (m_r[0] & imm) == 0);
      break;
    case 9:
      m_r[0] &= imm;
      break;
    case 0xA:
      m_r[0] ^= imm;
      break;
    case 0xB:
      m_r[0] |= imm;
      break;
    case 0xC:
    case 0xD:
    case 0xE:
      m_r[0] = read_operand(m_gbr + m_r[0], n - 0xC);
      break;
    default:
      illegal();
      break;
    }
    break;
  case 0xD:
    m_r[n] = read32(((m_pc + 2) & ~3u) + imm * 4, true);
    break;
  case 0xE:
    m_r[n] = (int8_t)imm;
    break;
  default:
    illegal();
    break;
  }

  if (m_fault == Fault::IllegalOpcode) {
    m_fault = Fault::None;
    const uint8_t vector = was_delayed ? 6 : 4;
    const uint32_t return_pc = was_delayed ? delayed_target : instruction_pc;
    const uint32_t exception_cycles = enter_exception(vector, return_pc, 0);
    return m_stall_cycles + exception_cycles;
  }
  if (was_delayed) {
    m_delay_slots--;
    if (m_delay_slots == 0) {
      m_pc = delayed_target;
    }
  }
  const uint32_t next_fetch = was_delayed ? delayed_target : instruction_pc;
  if (!m_address_error && ((accesses != 0) & ((next_fetch & 2) != 0)))
    prefetch_ahead(was_delayed ? delayed_target + 2 : instruction_pc + 6);
  uint32_t contention =
      m_address_error || accesses == 0 ? 0 : accesses - ((next_fetch & 2) == 0);
  const bool load_use = load_use_conflict(op, info.load_use_regs,
                                          m_load_destination, m_load_register);
  if (load_use && contention == 0)
    contention = 1;
  else if (load_use)
    contention--;
  if (!m_address_error)
    contention +=
        multiplier_penalty(m_multiplier, info.multiplier,
                           info.accesses_multiplier, m_multiplier_gap);
  cycles += contention;
  if (m_address_error) {
    m_load_destination = LoadNone;
    m_multiplier = MultiplyNone;
    m_multiplier_gap = 0;
    discard_fetch(m_pc);
    const uint32_t exception_cycles = enter_exception(9, m_pc, 0);
    return cycles + m_stall_cycles + exception_cycles;
  }
  m_load_destination = info.load_destination;
  m_load_register = info.load_register;
  if (info.disables_interrupts)
    m_interrupt_block = true;
  if (info.multiplier != MultiplyNone) {
    m_multiplier = info.multiplier;
    m_multiplier_gap = 0;
  } else if (info.accesses_multiplier) {
    m_multiplier = MultiplyNone;
    m_multiplier_gap = 0;
  } else if (m_multiplier != MultiplyNone && m_multiplier_gap < 15) {
    m_multiplier_gap++;
  }
  return cycles + m_stall_cycles;
}

}  // namespace generator
