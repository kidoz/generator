/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sh2.hpp"
#include "sh2_block.hpp"
#include "sh2_opcode.hpp"

#include <algorithm>
#include <array>

namespace generator {

namespace {

using namespace sh2_detail;

constexpr uint8_t kFlagAccessMask = 0x03;
constexpr uint8_t kFlagPcOdd = 0x04;
constexpr uint8_t kFlagDisablesInt = 0x08;
constexpr uint8_t kFlagInstrFetch = 0x10;
constexpr uint8_t kFlagAccessMul = 0x20;
constexpr uint8_t kFlagIsLoad = 0x40;
constexpr uint8_t kFlagDelaySlot = 0x80;

constexpr bool is_multiply(Sh2OpKind kind)
{
  return kind >= Sh2OpKind::MuluW && kind <= Sh2OpKind::DmulsL;
}

// The MUL pipeline slot a multiply opens, in the order of the multiply
// kinds: MULU.W, MULS.W, MULL, DMULU.L, DMULS.L. MULL shares the longer
// latency of the double-length multiplies.
constexpr std::array<uint8_t, 5> kKindMultiplier = {
    MultiplyWord, MultiplyWord, MultiplyDmul, MultiplyDmul, MultiplyDmul};

// Decode a single 16-bit SH-2 opcode at `pc` into `out`.
// Returns true if supported in a block; sets `ends_block` if this opcode
// terminates a basic block (branches).
bool decode_micro_op(uint16_t op, uint32_t pc, Sh2MicroOp &out,
                     bool &ends_block)
{
  ends_block = false;
  const uint8_t n = static_cast<uint8_t>((op >> 8) & 0xF);
  const uint8_t m = static_cast<uint8_t>((op >> 4) & 0xF);
  const uint8_t low = static_cast<uint8_t>(op & 0xF);
  const uint32_t imm = op & 0xFF;

  out = Sh2MicroOp{};
  out.n = n;
  out.m = m;
  out.pc = pc;
  out.raw_op = op;
  uint8_t base_cycles = 1;
  bool is_load = false;

  switch (op >> 12) {
  case 0:
    switch (low) {
    case 2:
      if (m == 0)
        out.kind = Sh2OpKind::StcSr;
      else if (m == 1)
        out.kind = Sh2OpKind::StcGbr;
      else if (m == 2)
        out.kind = Sh2OpKind::StcVbr;
      else
        return false;
      break;
    case 3:
      if ((op & 0xF0) == 0) {
        out.kind = Sh2OpKind::Bsrf;
        base_cycles = 2;
        ends_block = true;
      } else if ((op & 0xF0) == 0x20) {
        out.kind = Sh2OpKind::Braf;
        base_cycles = 2;
        ends_block = true;
      } else {
        return false;
      }
      break;
    case 7:
      out.kind = Sh2OpKind::MulL;
      base_cycles = 2;
      break;
    case 8:
      if (op == 0x0008)
        out.kind = Sh2OpKind::Clrt;
      else if (op == 0x0018)
        out.kind = Sh2OpKind::Sett;
      else if (op == 0x0028)
        out.kind = Sh2OpKind::Clrmac;
      else
        return false;
      break;
    case 9:
      if (op == 0x0009)
        out.kind = Sh2OpKind::Nop;
      else if (op == 0x0019)
        out.kind = Sh2OpKind::Div0U;
      else if ((op & 0xFF) == 0x29)
        out.kind = Sh2OpKind::Movt;
      else
        return false;
      break;
    case 0xA:
      if (m == 0)
        out.kind = Sh2OpKind::StsMach;
      else if (m == 1)
        out.kind = Sh2OpKind::StsMacl;
      else if (m == 2)
        out.kind = Sh2OpKind::StsPr;
      else
        return false;
      break;
    case 0xB:
      if (op == 0x000B) {
        out.kind = Sh2OpKind::Rts;
        base_cycles = 2;
        ends_block = true;
      } else {
        return false;
      }
      break;
    case 0xC:
      out.kind = Sh2OpKind::LoadIdx8;
      is_load = true;
      break;
    case 0xD:
      out.kind = Sh2OpKind::LoadIdx16;
      is_load = true;
      break;
    case 0xE:
      out.kind = Sh2OpKind::LoadIdx32;
      is_load = true;
      break;
    default:
      return false;
    }
    break;
  case 2:
    switch (low) {
    case 7:
      out.kind = Sh2OpKind::Div0S;
      break;
    case 8:
      out.kind = Sh2OpKind::TstReg;
      break;
    case 9:
      out.kind = Sh2OpKind::AndReg;
      break;
    case 0xA:
      out.kind = Sh2OpKind::XorReg;
      break;
    case 0xB:
      out.kind = Sh2OpKind::OrReg;
      break;
    case 0xC:
      out.kind = Sh2OpKind::CmpStr;
      break;
    case 0xD:
      out.kind = Sh2OpKind::Xtrct;
      break;
    case 0xE:
      out.kind = Sh2OpKind::MuluW;
      break;
    case 0xF:
      out.kind = Sh2OpKind::MulsW;
      break;
    default:
      return false;
    }
    break;
  case 3:
    switch (low) {
    case 0:
      out.kind = Sh2OpKind::CmpEqReg;
      break;
    case 2:
      out.kind = Sh2OpKind::CmpHs;
      break;
    case 3:
      out.kind = Sh2OpKind::CmpGe;
      break;
    case 4:
      out.kind = Sh2OpKind::Div1;
      break;
    case 5:
      out.kind = Sh2OpKind::DmuluL;
      base_cycles = 2;
      break;
    case 6:
      out.kind = Sh2OpKind::CmpHi;
      break;
    case 7:
      out.kind = Sh2OpKind::CmpGt;
      break;
    case 8:
      out.kind = Sh2OpKind::SubReg;
      break;
    case 0xA:
      out.kind = Sh2OpKind::Subc;
      break;
    case 0xB:
      out.kind = Sh2OpKind::Subv;
      break;
    case 0xC:
      out.kind = Sh2OpKind::AddReg;
      break;
    case 0xD:
      out.kind = Sh2OpKind::DmulsL;
      base_cycles = 2;
      break;
    case 0xE:
      out.kind = Sh2OpKind::Addc;
      break;
    case 0xF:
      out.kind = Sh2OpKind::Addv;
      break;
    default:
      return false;
    }
    break;
  case 4:
    if (low == 0xC) {
      out.kind = Sh2OpKind::Shad;
      break;
    }
    if (low == 0xD) {
      out.kind = Sh2OpKind::Shld;
      break;
    }
    switch (op & 0xFF) {
    case 0x00:
    case 0x20:
      out.kind = Sh2OpKind::Shll;
      break;
    case 0x01:
      out.kind = Sh2OpKind::Shlr;
      break;
    case 0x04:
      out.kind = Sh2OpKind::Rotl;
      break;
    case 0x05:
      out.kind = Sh2OpKind::Rotr;
      break;
    case 0x08:
      out.kind = Sh2OpKind::ShllN;
      out.imm = 2;
      break;
    case 0x09:
      out.kind = Sh2OpKind::ShlrN;
      out.imm = 2;
      break;
    case 0x0A:
      out.kind = Sh2OpKind::LdsMach;
      break;
    case 0x0B:
      out.kind = Sh2OpKind::Jsr;
      base_cycles = 2;
      ends_block = true;
      break;
    case 0x0E:
      out.kind = Sh2OpKind::LdcSr;
      break;
    case 0x10:
      out.kind = Sh2OpKind::Dt;
      break;
    case 0x11:
      out.kind = Sh2OpKind::CmpPz;
      break;
    case 0x15:
      out.kind = Sh2OpKind::CmpPl;
      break;
    case 0x18:
      out.kind = Sh2OpKind::ShllN;
      out.imm = 8;
      break;
    case 0x19:
      out.kind = Sh2OpKind::ShlrN;
      out.imm = 8;
      break;
    case 0x1A:
      out.kind = Sh2OpKind::LdsMacl;
      break;
    case 0x1E:
      out.kind = Sh2OpKind::LdcGbr;
      break;
    case 0x21:
      out.kind = Sh2OpKind::Shar;
      break;
    case 0x24:
      out.kind = Sh2OpKind::Rotcl;
      break;
    case 0x25:
      out.kind = Sh2OpKind::Rotcr;
      break;
    case 0x28:
      out.kind = Sh2OpKind::ShllN;
      out.imm = 16;
      break;
    case 0x29:
      out.kind = Sh2OpKind::ShlrN;
      out.imm = 16;
      break;
    case 0x2A:
      out.kind = Sh2OpKind::LdsPr;
      break;
    case 0x2B:
      out.kind = Sh2OpKind::Jmp;
      base_cycles = 2;
      ends_block = true;
      break;
    case 0x2E:
      out.kind = Sh2OpKind::LdcVbr;
      break;
    default:
      return false;
    }
    break;
  case 5:
    out.kind = Sh2OpKind::LoadDisp32;
    out.imm = static_cast<uint32_t>(low) * 4u;
    is_load = true;
    break;
  case 6:
    switch (low) {
    case 0:
      out.kind = Sh2OpKind::LoadReg8;
      is_load = true;
      break;
    case 1:
      out.kind = Sh2OpKind::LoadReg16;
      is_load = true;
      break;
    case 2:
      out.kind = Sh2OpKind::LoadReg32;
      is_load = true;
      break;
    case 3:
      out.kind = Sh2OpKind::MovReg;
      break;
    case 4:
      out.kind = Sh2OpKind::LoadPost8;
      is_load = true;
      break;
    case 5:
      out.kind = Sh2OpKind::LoadPost16;
      is_load = true;
      break;
    case 6:
      out.kind = Sh2OpKind::LoadPost32;
      is_load = true;
      break;
    case 7:
      out.kind = Sh2OpKind::NotReg;
      break;
    case 8:
      out.kind = Sh2OpKind::SwapB;
      break;
    case 9:
      out.kind = Sh2OpKind::SwapW;
      break;
    case 0xA:
      out.kind = Sh2OpKind::NegcReg;
      break;
    case 0xB:
      out.kind = Sh2OpKind::NegReg;
      break;
    case 0xC:
      out.kind = Sh2OpKind::ExtuB;
      break;
    case 0xD:
      out.kind = Sh2OpKind::ExtuW;
      break;
    case 0xE:
      out.kind = Sh2OpKind::ExtsB;
      break;
    case 0xF:
      out.kind = Sh2OpKind::ExtsW;
      break;
    }
    break;
  case 7:
    out.kind = Sh2OpKind::AddImm;
    out.imm =
        static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(imm)));
    break;
  case 8:
    switch (n) {
    case 4:
      out.kind = Sh2OpKind::LoadDisp8R0;
      out.imm = low;
      is_load = true;
      break;
    case 5:
      out.kind = Sh2OpKind::LoadDisp16R0;
      out.imm = static_cast<uint32_t>(low) * 2u;
      is_load = true;
      break;
    case 8:
      out.kind = Sh2OpKind::CmpEqImm;
      out.imm =
          static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(imm)));
      break;
    case 9:
      out.kind = Sh2OpKind::Bt;
      out.imm = pc + 4u + static_cast<uint32_t>(sign_extend<8>(imm) * 2);
      ends_block = true;
      break;
    case 0xB:
      out.kind = Sh2OpKind::Bf;
      out.imm = pc + 4u + static_cast<uint32_t>(sign_extend<8>(imm) * 2);
      ends_block = true;
      break;
    case 0xD:
      out.kind = Sh2OpKind::BtS;
      out.imm = pc + 4u + static_cast<uint32_t>(sign_extend<8>(imm) * 2);
      ends_block = true;
      break;
    case 0xF:
      out.kind = Sh2OpKind::BfS;
      out.imm = pc + 4u + static_cast<uint32_t>(sign_extend<8>(imm) * 2);
      ends_block = true;
      break;
    default:
      return false;
    }
    break;
  case 9:
    out.kind = Sh2OpKind::LoadPc16;
    out.imm = pc + 4u + imm * 2u;
    is_load = true;
    break;
  case 0xA:
    out.kind = Sh2OpKind::Bra;
    out.imm = pc + 4u + static_cast<uint32_t>(sign_extend<12>(op & 0xFFFu) * 2);
    base_cycles = 2;
    ends_block = true;
    break;
  case 0xB:
    out.kind = Sh2OpKind::Bsr;
    out.imm = pc + 4u + static_cast<uint32_t>(sign_extend<12>(op & 0xFFFu) * 2);
    base_cycles = 2;
    ends_block = true;
    break;
  case 0xC:
    switch (n) {
    case 4:
      out.kind = Sh2OpKind::LoadGbr8;
      out.imm = imm;
      is_load = true;
      break;
    case 5:
      out.kind = Sh2OpKind::LoadGbr16;
      out.imm = imm * 2u;
      is_load = true;
      break;
    case 6:
      out.kind = Sh2OpKind::LoadGbr32;
      out.imm = imm * 4u;
      is_load = true;
      break;
    case 7:
      out.kind = Sh2OpKind::Mova;
      out.imm = ((pc + 4u) & ~3u) + imm * 4u;
      break;
    case 8:
      out.kind = Sh2OpKind::TstImm;
      out.imm = imm;
      break;
    case 9:
      out.kind = Sh2OpKind::AndImm;
      out.imm = imm;
      break;
    case 0xA:
      out.kind = Sh2OpKind::XorImm;
      out.imm = imm;
      break;
    case 0xB:
      out.kind = Sh2OpKind::OrImm;
      out.imm = imm;
      break;
    default:
      return false;
    }
    break;
  case 0xD:
    out.kind = Sh2OpKind::LoadPc32;
    out.imm = ((pc + 4u) & ~3u) + imm * 4u;
    is_load = true;
    break;
  case 0xE:
    out.kind = Sh2OpKind::MovImm;
    out.imm =
        static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(imm)));
    break;
  default:
    return false;
  }

  uint8_t load_reg = 0;
  out.out_load_dest = loaded_destination(op, load_reg);
  out.out_load_reg = load_reg;
  out.load_use_regs = load_use_regs(op);

  const uint8_t acc = memory_accesses(op);
  const bool pc_odd = (pc & 2u) != 0;
  const uint8_t contention =
      acc == 0 ? 0u : static_cast<uint8_t>(acc - (pc_odd ? 0u : 1u));
  out.cycles = static_cast<uint8_t>(base_cycles + contention);
  out.flags = static_cast<uint8_t>(
      (acc & kFlagAccessMask) | (pc_odd ? kFlagPcOdd : 0u) |
      (disables_interrupts(op) ? kFlagDisablesInt : 0u) |
      (accesses_multiplier(op) ? kFlagAccessMul : 0u) |
      (is_load ? kFlagIsLoad : 0u));
  return true;
}

// A delay slot the block can run itself: no bus or cache traffic, so the
// slot needs neither the interpreter's retry checkpoint nor a cache hit, and
// not one of the opcodes that may not sit in a delay slot at all.
bool is_pure_delay_slot_op(const Sh2MicroOp &op)
{
  return (op.flags & (kFlagAccessMask | kFlagIsLoad)) == 0 &&
         !is_multiply(op.kind) && op.kind < Sh2OpKind::Bt &&
         !rewrites_pc(op.raw_op);
}

// Decodes the ops of one block; the executor stamps the handler addresses
// in afterwards.
[[gnu::noinline]] void compile_block(const Sh2Cache &cache, uint32_t start_pc,
                                     Sh2Block &block)
{
  block.start_pc = start_pc;
  block.num_lines = 0;
  block.op_count = 0;
  block.has_delay_op = 0;

  auto attach_line = [&](uint32_t addr, uint8_t &idx, uint8_t &way) -> bool {
    uint32_t gen = 0;
    if (!cache.lookup_line(addr, idx, way, gen))
      return false;
    for (uint8_t l = 0; l < block.num_lines; ++l) {
      if (block.line_idx[l] == idx && block.line_way[l] == way)
        return true;
    }
    if (block.num_lines >= Sh2Block::kMaxLines)
      return false;
    const uint8_t slot = block.num_lines++;
    block.line_idx[slot] = idx;
    block.line_way[slot] = way;
    block.line_gen[slot] = gen;
    return true;
  };

  auto decode_at = [&](uint32_t pc, Sh2MicroOp &micro, bool &ends) -> bool {
    uint8_t idx = 0;
    uint8_t way = 0;
    if (pc >= 0x20000000u || !attach_line(pc, idx, way))
      return false;
    const uint32_t word = cache.read32_direct(idx, way, pc & 0xCu);
    const uint16_t raw = static_cast<uint16_t>(word >> (((~pc) & 2u) << 3));
    if (!decode_micro_op(raw, pc, micro, ends))
      return false;
    micro.fetch_word = word;
    micro.line_idx_way = static_cast<uint8_t>((idx << 2) | way);
    return true;
  };

  uint32_t pc = start_pc;
  uint8_t prev_load_dest = LoadNone;
  uint8_t prev_load_reg = 0;
  for (uint8_t i = 0; i < Sh2Block::kMaxOps; ++i, pc += 2u) {
    Sh2MicroOp micro{};
    bool ends_block = false;
    // Negative-cache uncompilable start PCs so repeated visits exit in O(1).
    if (!decode_at(pc, micro, ends_block))
      break;

    // Ops after the first always enter with the pipeline state the previous
    // op left, so their load-use adjustment is fixed at compile time.
    if (i > 0 && prev_load_dest != LoadNone &&
        load_use_conflict(micro.raw_op, micro.load_use_regs, prev_load_dest,
                          prev_load_reg)) {
      const uint8_t acc = micro.flags & kFlagAccessMask;
      const uint8_t contention =
          acc == 0 ? 0u
                   : static_cast<uint8_t>(
                         acc - ((micro.flags & kFlagPcOdd) ? 0u : 1u));
      micro.cycles =
          static_cast<uint8_t>(micro.cycles + (contention == 0 ? 1 : -1));
    }
    // A register op has no pre-checks, so the executor may load its
    // instruction word before dispatching it.
    if ((micro.flags & kFlagAccessMask) == 0 && micro.kind < Sh2OpKind::Bt &&
        (i == 0 || (pc & 2u) == 0))
      micro.flags |= kFlagInstrFetch;

    prev_load_dest = micro.out_load_dest;
    prev_load_reg = micro.out_load_reg;
    block.ops[block.op_count++] = micro;
    if (ends_block) {
      // A delayed branch is only worth ending a block on when the slot
      // after it can run here too; otherwise the interpreter takes both.
      if (micro.kind >= Sh2OpKind::BtS) {
        Sh2MicroOp dmicro{};
        bool dends = false;
        if (decode_at(pc + 2u, dmicro, dends) &&
            is_pure_delay_slot_op(dmicro)) {
          dmicro.flags = static_cast<uint8_t>(
              (dmicro.flags & ~kFlagInstrFetch) | kFlagDelaySlot);
          block.delay_op = dmicro;
          block.has_delay_op = 1;
        }
      }
      break;
    }
  }

  block.ops[block.op_count] = Sh2MicroOp{};
}

}  // namespace

/* Runs consecutive instructions from the cache without handing control back
 * to the scheduler. Every op is pre-checked, so the burst only has to stop
 * for the cycle budget: a miss, an uncached address or a branch the block
 * does not cover leaves the interpreter the instruction untouched. The
 * burst is bounded short of the next FRT or BSC event, so neither timer
 * can lapse inside it, and it never issues a bus access. Each op jumps
 * straight to its own handler, which keeps the per-op dispatch off the
 * branch predictor. */
uint32_t Sh2::run_block_burst(uint32_t budget)
{
  const bool blocked =
      (budget == 0) | m_wait_valid | (m_pending_level != 0) |
      (m_fault != Fault::None) | m_dmac.any_work() | m_divu.busy() |
      (m_intc.irl_level() != 0) | !m_cache.enabled() | (m_delay_slots != 0) |
      m_dmac.completion_pending(0) | m_dmac.completion_pending(1) |
      m_dmac.address_error_pending() | m_divu.overflow_interrupt_pending() |
      m_bsc.compare_interrupt_pending() | m_frt.compare_interrupt_pending() |
      m_frt.overflow_interrupt_pending();
  if (blocked)
    return 0;

  const uint32_t event_rem =
      std::min(m_bsc.cycles_until_event(), m_frt.cycles_until_event());
  if (event_rem <= 12)
    return 0;
  const uint32_t limit = std::min(budget, event_rem - 12);

#if defined(__GNUC__) || defined(__clang__)
#define SH2_BLOCK_HANDLER(name) &&L_##name,
  static const void *const kHandlers[] = {SH2_BLOCK_OP_LIST(SH2_BLOCK_HANDLER)};
#undef SH2_BLOCK_HANDLER
#define DISPATCH_OP() goto * op->handler
#else
  static const void *const kHandlers[static_cast<size_t>(Sh2OpKind::Count)]{};
#define SH2_BLOCK_CASE(name) \
  case Sh2OpKind::name:      \
    goto L_##name;
#define DISPATCH_OP()                 \
  switch (op->kind) {                 \
    SH2_BLOCK_OP_LIST(SH2_BLOCK_CASE) \
  default:                            \
    goto L_done;                      \
  }
#undef SH2_BLOCK_CASE
#endif

  uint32_t spent = 0;
  uint32_t cycles = 0;
  uint8_t load_dest = m_load_destination;
  uint8_t load_reg = m_load_register;
  uint8_t mul = m_multiplier;
  uint8_t mul_gap = m_multiplier_gap;
  bool int_block = m_interrupt_block;
  uint32_t irl_delay = m_irl_delay;

  auto &slots = m_block_cache->slots;
  Sh2Block *cur_block = nullptr;
  const Sh2MicroOp *first_op = nullptr;
  const Sh2MicroOp *op = nullptr;

  // Loads `o`'s instruction longword the way the interpreter's fetch would:
  // from the fetch buffer, else a queued prefetch, else the cache line.
  auto fetch_from_line = [&](const Sh2MicroOp &o) -> bool {
    const uint32_t aligned = o.pc & ~3u;
    if (m_fetch_valid && m_fetch_address == aligned)
      return m_fetch_data == o.fetch_word;
    if ((m_fetch_ahead[0].valid | m_fetch_ahead[1].valid) == 0) [[likely]] {
      m_cache.touch_line(o.line_idx(), o.line_way());
      m_fetch_data = o.fetch_word;
      m_fetch_address = aligned;
      m_fetch_valid = 1;
      return true;
    }
    for (auto &slot : m_fetch_ahead) {
      if (!slot.valid || slot.address != aligned)
        continue;
      if (slot.data != o.fetch_word)
        return false;
      m_fetch_data = slot.data;
      m_fetch_address = aligned;
      m_fetch_valid = 1;
      slot = {};
      return true;
    }
    m_cache.touch_line(o.line_idx(), o.line_way());
    m_fetch_data = o.fetch_word;
    m_fetch_address = aligned;
    m_fetch_valid = 1;
    return true;
  };

  // Decides which of the op's prefetches would reach the cache and, if so,
  // peeks their longwords. Returns false when one of them would miss.
  auto prepare_prefetch =
      [&](const Sh2MicroOp &o, bool &need_pa1, bool &need_pa2,
          uint32_t &pa1_addr, uint32_t &pa2_addr, uint32_t &pa1_data,
          uint32_t &pa2_data, size_t &pa1_idx, size_t &pa1_way, size_t &pa2_idx,
          size_t &pa2_way) -> bool {
    bool fa0 = m_fetch_ahead[0].valid != 0;
    uint32_t fa0_addr = m_fetch_ahead[0].address;
    bool fa1 = m_fetch_ahead[1].valid != 0;
    uint32_t fa1_addr = m_fetch_ahead[1].address;
    const uint32_t aligned = o.pc & ~3u;
    if (!m_fetch_valid || m_fetch_address != aligned) {
      // The fetch consumes the queued copy of this longword, freeing a slot.
      if (fa0 && fa0_addr == aligned) {
        fa0 = false;
        fa0_addr = 0;
      } else if (fa1 && fa1_addr == aligned) {
        fa1 = false;
        fa1_addr = 0;
      }
    }
    bool miss = false;
    // True when the interpreter would queue a prefetch here. One whose
    // longword is not cached would make it fill the line, so the block
    // has to stop before the op instead.
    auto needs = [&](uint32_t addr, uint32_t &data, size_t &idx,
                     size_t &way) -> bool {
      const uint32_t a = addr & ~3u;
      if ((fa0 && fa0_addr == a) || (fa1 && fa1_addr == a))
        return false;
      if (fa0 && fa1)
        return false;
      if (!m_cache.peek32(a, data, idx, way)) {
        miss = true;
        return false;
      }
      if (!fa0) {
        fa0 = true;
        fa0_addr = a;
      } else {
        fa1 = true;
        fa1_addr = a;
      }
      return true;
    };
    need_pa1 = false;
    need_pa2 = false;
    const bool pc_odd = (o.flags & kFlagPcOdd) != 0;
    pa1_addr = o.pc + (pc_odd ? 2u : 4u);
    if ((pa1_addr & 1u) == 0 && pa1_addr < 0xFFFFFE00u)
      need_pa1 = needs(pa1_addr, pa1_data, pa1_idx, pa1_way);
    if (!miss && pc_odd) {
      pa2_addr = o.pc + 6u;
      if ((pa2_addr & 1u) == 0 && pa2_addr < 0xFFFFFE00u)
        need_pa2 = needs(pa2_addr, pa2_data, pa2_idx, pa2_way);
    }
    return !miss;
  };

  auto commit_prefetch_ahead = [&](uint32_t addr, uint32_t data, size_t idx,
                                   size_t way) {
    const uint32_t aligned = addr & ~3u;
    auto *slot = prefetch_slot(aligned);
    if (!slot)
      return;
    m_cache.touch_line(idx, way);
    *slot = {1, aligned, data};
  };

  // Shared tail of a completed op: its cost, the interrupt-entry lockout
  // and the pipeline state the next op enters with.
#define OP_TAIL_NO_SLOT()                                     \
  if (mul != MultiplyNone && mul_gap < 15) [[unlikely]]       \
    mul_gap++;                                                \
  if (irl_delay != 0)                                         \
    irl_delay = irl_delay > cycles ? irl_delay - cycles : 0u; \
  spent += cycles;                                            \
  load_dest = op->out_load_dest;                              \
  load_reg = op->out_load_reg;                                \
  int_block = (op->flags & kFlagDisablesInt) != 0

  // Hands control back once the budget is spent; otherwise settles the next
  // op and jumps to its handler.
#define ADVANCE()                                                    \
  do {                                                               \
    if (spent >= limit)                                              \
      goto L_done;                                                   \
    ++op;                                                            \
    cycles = op->cycles;                                             \
    if ((op->flags & kFlagInstrFetch) != 0 && !fetch_from_line(*op)) \
      goto L_done;                                                   \
    DISPATCH_OP();                                                   \
  } while (0)

  // Tail of an op that neither multiplies nor reads the MUL pipeline.
#define NEXT_OP()                          \
  do {                                     \
    m_pc = op->pc + 2u;                    \
    OP_TAIL_NO_SLOT();                     \
    if ((op->flags & kFlagDelaySlot) != 0) \
      goto L_delay_done;                   \
    ADVANCE();                             \
  } while (0)

  // Entry of an op the interpreter charges a bus access for: checks its
  // instruction word and prefetches before anything is written.
#define PREPARE_ACC_OP()                                                       \
  const bool pc_odd_here = (op->flags & kFlagPcOdd) != 0;                      \
  bool need_pa1 = false;                                                       \
  bool need_pa2 = false;                                                       \
  uint32_t pa1_addr = 0;                                                       \
  uint32_t pa2_addr = 0;                                                       \
  uint32_t pa1_data = 0;                                                       \
  uint32_t pa2_data = 0;                                                       \
  size_t pa1_idx = 0;                                                          \
  size_t pa1_way = 0;                                                          \
  size_t pa2_idx = 0;                                                          \
  size_t pa2_way = 0;                                                          \
  if (op == first_op || !pc_odd_here) {                                        \
    const uint32_t aligned = op->pc & ~3u;                                     \
    if (m_fetch_valid && m_fetch_address == aligned &&                         \
        m_fetch_data != op->fetch_word)                                        \
      goto L_done;                                                             \
    if ((!m_fetch_valid || m_fetch_address != aligned) &&                      \
        ((m_fetch_ahead[0].valid && m_fetch_ahead[0].address == aligned &&     \
          m_fetch_ahead[0].data != op->fetch_word) ||                          \
         (m_fetch_ahead[1].valid && m_fetch_ahead[1].address == aligned &&     \
          m_fetch_ahead[1].data != op->fetch_word)))                           \
      goto L_done;                                                             \
  }                                                                            \
  if (!prepare_prefetch(*op, need_pa1, need_pa2, pa1_addr, pa2_addr, pa1_data, \
                        pa2_data, pa1_idx, pa1_way, pa2_idx, pa2_way))         \
    goto L_done;                                                               \
  if (op == first_op || !pc_odd_here) {                                        \
    if (!fetch_from_line(*op))                                                 \
      goto L_done;                                                             \
  }                                                                            \
  if (need_pa1)                                                                \
  commit_prefetch_ahead(pa1_addr, pa1_data, pa1_idx, pa1_way)

  // Tail of an op whose second prefetch is still queued.
#define NEXT_ACC_TAIL()                                          \
  if (need_pa2)                                                  \
    commit_prefetch_ahead(pa2_addr, pa2_data, pa2_idx, pa2_way); \
  m_pc = op->pc + 2u;                                            \
  if (irl_delay != 0)                                            \
    irl_delay = irl_delay > cycles ? irl_delay - cycles : 0u;    \
  spent += cycles;                                               \
  load_dest = op->out_load_dest;                                 \
  load_reg = op->out_load_reg;                                   \
  int_block = (op->flags & kFlagDisablesInt) != 0;               \
  ADVANCE()

  // Tail of a multiply: the ops right behind it may stall on its result.
#define NEXT_MUL_OP(kind_mul)                                        \
  do {                                                               \
    if (mul != MultiplyNone) [[unlikely]]                            \
      cycles += multiplier_penalty(mul, (kind_mul), false, mul_gap); \
    mul = (kind_mul);                                                \
    mul_gap = 0;                                                     \
    NEXT_ACC_TAIL();                                                 \
  } while (0)

  // Tail of an op that read the MUL pipeline: it drains whatever multiply
  // is still in flight.
#define NEXT_ACCMUL_OP()                                              \
  do {                                                                \
    if (mul != MultiplyNone) [[unlikely]]                             \
      cycles += multiplier_penalty(mul, MultiplyNone, true, mul_gap); \
    mul = MultiplyNone;                                               \
    mul_gap = 0;                                                      \
    NEXT_ACC_TAIL();                                                  \
  } while (0)

// Loads its instruction word when the op sits in a longword the fetch
// has to own. Branches call this only once their target peeks held.
#define FETCH_INSTR()                                    \
  if (op == first_op || (op->flags & kFlagPcOdd) == 0) { \
    if (!fetch_from_line(*op))                           \
      goto L_done;                                       \
  }

L_next_block:
  if (spent >= limit)
    goto L_done;
  {
    const uint32_t start_pc = m_pc;
    if ((start_pc & 1u) != 0 || start_pc >= 0x20000000u)
      goto L_done;

    Sh2Block &block = slots[(start_pc >> 1) & (Sh2BlockCache::kSlots - 1)];
    bool valid = block.start_pc == start_pc && block.num_lines != 0;
    if (valid) {
      for (uint8_t l = 0; l < block.num_lines; ++l) {
        if (m_cache.line_gen(block.line_idx[l], block.line_way[l]) !=
            block.line_gen[l]) {
          valid = false;
          break;
        }
      }
    }
    if (!valid) {
      compile_block(m_cache, start_pc, block);
      if (block.num_lines == 0)
        goto L_done;
      // The sentinel behind the last op takes the BlockEnd handler.
      for (uint8_t i = 0; i <= block.op_count; i++)
        block.ops[i].handler =
            kHandlers[static_cast<size_t>(block.ops[i].kind)];
      block.delay_op.handler =
          kHandlers[static_cast<size_t>(block.delay_op.kind)];
    }
    if (block.op_count == 0)
      goto L_done;

    cur_block = &block;
    first_op = &block.ops[0];
    op = first_op;
    cycles = op->cycles;

    // The first op's load-use stall depends on where control came from.
    if (load_dest != LoadNone) [[unlikely]] {
      if (load_use_conflict(op->raw_op, op->load_use_regs, load_dest,
                            load_reg)) {
        const uint8_t acc = op->flags & kFlagAccessMask;
        const uint8_t contention =
            acc == 0 ? 0u
                     : static_cast<uint8_t>(
                           acc - ((op->flags & kFlagPcOdd) ? 0u : 1u));
        cycles = static_cast<uint32_t>(static_cast<int32_t>(cycles) +
                                       (contention == 0 ? 1 : -1));
      }
    }
    if ((op->flags & kFlagInstrFetch) != 0 && !fetch_from_line(*op))
      goto L_done;
    DISPATCH_OP();
  }

L_BlockEnd:
  goto L_next_block;

L_Nop:
  NEXT_OP();

L_MovReg:
  m_r[op->n] = m_r[op->m];
  NEXT_OP();

L_MovImm:
  m_r[op->n] = op->imm;
  NEXT_OP();

L_AddReg:
  m_r[op->n] += m_r[op->m];
  NEXT_OP();

L_AddImm:
  m_r[op->n] += op->imm;
  NEXT_OP();

L_SubReg:
  m_r[op->n] -= m_r[op->m];
  NEXT_OP();

L_AndReg:
  m_r[op->n] &= m_r[op->m];
  NEXT_OP();

L_OrReg:
  m_r[op->n] |= m_r[op->m];
  NEXT_OP();

L_XorReg:
  m_r[op->n] ^= m_r[op->m];
  NEXT_OP();

L_NotReg:
  m_r[op->n] = ~m_r[op->m];
  NEXT_OP();

L_NegReg:
  m_r[op->n] = 0u - m_r[op->m];
  NEXT_OP();

L_NegcReg:
  {
    const uint64_t res = static_cast<uint64_t>(0) - m_r[op->m] - (m_sr & 1u);
    m_r[op->n] = static_cast<uint32_t>(res);
    set_t(m_sr, ((res >> 32) & 1u) != 0);
    NEXT_OP();
  }

L_SwapB:
  m_r[op->n] = (m_r[op->m] & 0xFFFF0000u) | ((m_r[op->m] & 0xFF00u) >> 8) |
               ((m_r[op->m] & 0xFFu) << 8);
  NEXT_OP();

L_SwapW:
  m_r[op->n] = (m_r[op->m] << 16) | (m_r[op->m] >> 16);
  NEXT_OP();

L_ExtuB:
  m_r[op->n] = static_cast<uint8_t>(m_r[op->m]);
  NEXT_OP();

L_ExtuW:
  m_r[op->n] = static_cast<uint16_t>(m_r[op->m]);
  NEXT_OP();

L_ExtsB:
  m_r[op->n] = static_cast<uint32_t>(
      static_cast<int32_t>(static_cast<int8_t>(m_r[op->m])));
  NEXT_OP();

L_ExtsW:
  m_r[op->n] = static_cast<uint32_t>(
      static_cast<int32_t>(static_cast<int16_t>(m_r[op->m])));
  NEXT_OP();

L_Xtrct:
  m_r[op->n] = (m_r[op->n] >> 16) | (m_r[op->m] << 16);
  NEXT_OP();

L_AndImm:
  m_r[0] &= op->imm;
  NEXT_OP();

L_OrImm:
  m_r[0] |= op->imm;
  NEXT_OP();

L_XorImm:
  m_r[0] ^= op->imm;
  NEXT_OP();

L_TstReg:
  set_t(m_sr, (m_r[op->n] & m_r[op->m]) == 0);
  NEXT_OP();

L_TstImm:
  set_t(m_sr, (m_r[0] & op->imm) == 0);
  NEXT_OP();

L_CmpEqReg:
  set_t(m_sr, m_r[op->n] == m_r[op->m]);
  NEXT_OP();

L_CmpEqImm:
  set_t(m_sr, m_r[0] == op->imm);
  NEXT_OP();

L_CmpHs:
  set_t(m_sr, m_r[op->n] >= m_r[op->m]);
  NEXT_OP();

L_CmpGe:
  set_t(m_sr,
        static_cast<int32_t>(m_r[op->n]) >= static_cast<int32_t>(m_r[op->m]));
  NEXT_OP();

L_CmpHi:
  set_t(m_sr, m_r[op->n] > m_r[op->m]);
  NEXT_OP();

L_CmpGt:
  set_t(m_sr,
        static_cast<int32_t>(m_r[op->n]) > static_cast<int32_t>(m_r[op->m]));
  NEXT_OP();

L_CmpStr:
  {
    const uint32_t bytes = m_r[op->n] ^ m_r[op->m];
    set_t(m_sr, (bytes & 0xFFu) == 0 || (bytes & 0xFF00u) == 0 ||
                    (bytes & 0xFF0000u) == 0 || (bytes & 0xFF000000u) == 0);
    NEXT_OP();
  }

L_CmpPz:
  set_t(m_sr, static_cast<int32_t>(m_r[op->n]) >= 0);
  NEXT_OP();

L_CmpPl:
  set_t(m_sr, static_cast<int32_t>(m_r[op->n]) > 0);
  NEXT_OP();

L_Dt:
  m_r[op->n]--;
  set_t(m_sr, m_r[op->n] == 0);
  NEXT_OP();

L_Addc:
  {
    const uint64_t res = static_cast<uint64_t>(m_r[op->n]) + m_r[op->m] +
                         static_cast<uint64_t>(m_sr & 1u);
    m_r[op->n] = static_cast<uint32_t>(res);
    set_t(m_sr, ((res >> 32) & 1u) != 0);
    NEXT_OP();
  }

L_Addv:
  {
    const uint32_t left = m_r[op->m];
    const uint32_t right = m_r[op->n];
    const uint32_t res = right + left;
    m_r[op->n] = res;
    set_t(m_sr, (~(right ^ left) & (right ^ res) & 0x80000000u) != 0);
    NEXT_OP();
  }

L_Subc:
  {
    const uint64_t res = static_cast<uint64_t>(m_r[op->n]) - m_r[op->m] -
                         static_cast<uint64_t>(m_sr & 1u);
    m_r[op->n] = static_cast<uint32_t>(res);
    set_t(m_sr, ((res >> 32) & 1u) != 0);
    NEXT_OP();
  }

L_Subv:
  {
    const uint32_t left = m_r[op->m];
    const uint32_t right = m_r[op->n];
    const uint32_t res = right - left;
    m_r[op->n] = res;
    set_t(m_sr, ((right ^ left) & (right ^ res) & 0x80000000u) != 0);
    NEXT_OP();
  }

L_Div0U:
  m_sr &= static_cast<uint16_t>(~7u);
  NEXT_OP();

L_Div0S:
  {
    const bool q = (m_r[op->n] & 0x80000000u) != 0;
    const bool divisor_negative = (m_r[op->m] & 0x80000000u) != 0;
    m_sr = static_cast<uint16_t>((m_sr & ~7u) | (q ? 2u : 0u) |
                                 (divisor_negative ? 4u : 0u) |
                                 static_cast<uint16_t>(q != divisor_negative));
    NEXT_OP();
  }

L_Div1:
  {
    const bool old_q = (m_sr & 2u) != 0;
    const bool divisor_negative = (m_sr & 4u) != 0;
    bool q = (m_r[op->n] & 0x80000000u) != 0;
    m_r[op->n] = (m_r[op->n] << 1) | (m_sr & 1u);
    const uint32_t shifted = m_r[op->n];
    if (!old_q) {
      if (!divisor_negative) {
        m_r[op->n] -= m_r[op->m];
        q ^= m_r[op->n] > shifted;
      } else {
        m_r[op->n] += m_r[op->m];
        q ^= m_r[op->n] >= shifted;
      }
    } else {
      if (!divisor_negative) {
        m_r[op->n] += m_r[op->m];
        q ^= m_r[op->n] < shifted;
      } else {
        m_r[op->n] -= m_r[op->m];
        q ^= m_r[op->n] <= shifted;
      }
    }
    m_sr = static_cast<uint16_t>((m_sr & ~2u) | (q ? 2u : 0u));
    set_t(m_sr, q == divisor_negative);
    NEXT_OP();
  }

L_Clrt:
  m_sr &= static_cast<uint16_t>(~1u);
  NEXT_OP();

L_Sett:
  m_sr |= 1u;
  NEXT_OP();

L_Movt:
  m_r[op->n] = m_sr & 1u;
  NEXT_OP();

L_Shll:
  set_t(m_sr, (m_r[op->n] & 0x80000000u) != 0);
  m_r[op->n] <<= 1;
  NEXT_OP();

L_Shlr:
  set_t(m_sr, (m_r[op->n] & 1u) != 0);
  m_r[op->n] >>= 1;
  NEXT_OP();

L_Shar:
  set_t(m_sr, (m_r[op->n] & 1u) != 0);
  m_r[op->n] = static_cast<uint32_t>(static_cast<int32_t>(m_r[op->n]) >> 1);
  NEXT_OP();

L_Rotl:
  set_t(m_sr, (m_r[op->n] & 0x80000000u) != 0);
  m_r[op->n] = (m_r[op->n] << 1) | (m_r[op->n] >> 31);
  NEXT_OP();

L_Rotr:
  set_t(m_sr, (m_r[op->n] & 1u) != 0);
  m_r[op->n] = (m_r[op->n] >> 1) | (m_r[op->n] << 31);
  NEXT_OP();

L_Rotcl:
  {
    const uint32_t old = m_r[op->n];
    m_r[op->n] = (old << 1) | (m_sr & 1u);
    set_t(m_sr, (old & 0x80000000u) != 0);
    NEXT_OP();
  }

L_Rotcr:
  {
    const uint32_t old = m_r[op->n];
    m_r[op->n] = (old >> 1) | (static_cast<uint32_t>(m_sr & 1u) << 31);
    set_t(m_sr, (old & 1u) != 0);
    NEXT_OP();
  }

L_ShllN:
  m_r[op->n] <<= op->imm;
  NEXT_OP();

L_ShlrN:
  m_r[op->n] >>= op->imm;
  NEXT_OP();

L_Shad:
  {
    const int32_t shift = static_cast<int32_t>(m_r[op->m]);
    if (shift >= 0) {
      m_r[op->n] <<= shift & 31;
    } else {
      const uint32_t amount = (static_cast<uint32_t>(~shift) & 31u) + 1u;
      m_r[op->n] =
          amount == 32
              ? static_cast<uint32_t>(static_cast<int32_t>(m_r[op->n]) >> 31)
              : static_cast<uint32_t>(static_cast<int32_t>(m_r[op->n]) >>
                                      amount);
    }
    NEXT_OP();
  }

L_Shld:
  {
    const int32_t shift = static_cast<int32_t>(m_r[op->m]);
    if (shift >= 0) {
      m_r[op->n] <<= shift & 31;
    } else {
      const uint32_t amount = (static_cast<uint32_t>(~shift) & 31u) + 1u;
      m_r[op->n] = amount == 32 ? 0u : (m_r[op->n] >> amount);
    }
    NEXT_OP();
  }

L_Mova:
  m_r[0] = op->imm;
  NEXT_OP();

L_StcSr:
  m_r[op->n] = m_sr;
  NEXT_OP();

L_StcGbr:
  m_r[op->n] = m_gbr;
  NEXT_OP();

L_StcVbr:
  m_r[op->n] = m_vbr;
  NEXT_OP();

L_StsMach:
  m_r[op->n] = m_mach;
  if ((op->flags & kFlagAccessMul) != 0) [[unlikely]]
    goto L_read_multiplier;
  NEXT_OP();

// STS with R0 or R1 as destination counts as reading the MUL pipeline.
L_StsMacl:
  m_r[op->n] = m_macl;
  if ((op->flags & kFlagAccessMul) != 0) [[unlikely]]
    goto L_read_multiplier;
  NEXT_OP();

L_StsPr:
  m_r[op->n] = m_pr;
  if ((op->flags & kFlagAccessMul) != 0) [[unlikely]]
    goto L_read_multiplier;
  NEXT_OP();

L_LdcSr:
  m_sr = static_cast<uint16_t>(m_r[op->n]);
  NEXT_OP();

L_LdcGbr:
  m_gbr = m_r[op->n];
  NEXT_OP();

L_LdcVbr:
  m_vbr = m_r[op->n];
  NEXT_OP();

L_LdsPr:
  m_pr = m_r[op->n];
  NEXT_OP();

L_MuluW:
  {
    PREPARE_ACC_OP();
    m_macl = static_cast<uint32_t>(static_cast<uint16_t>(m_r[op->n])) *
             static_cast<uint32_t>(static_cast<uint16_t>(m_r[op->m]));
    NEXT_MUL_OP(MultiplyWord);
  }

L_MulsW:
  {
    PREPARE_ACC_OP();
    m_macl = static_cast<uint32_t>(
        static_cast<int32_t>(static_cast<int16_t>(m_r[op->n])) *
        static_cast<int32_t>(static_cast<int16_t>(m_r[op->m])));
    NEXT_MUL_OP(MultiplyWord);
  }

L_MulL:
  {
    PREPARE_ACC_OP();
    m_macl =
        static_cast<uint32_t>(static_cast<uint64_t>(m_r[op->n]) * m_r[op->m]);
    NEXT_MUL_OP(MultiplyDmul);
  }

L_DmuluL:
  {
    PREPARE_ACC_OP();
    const uint64_t product = static_cast<uint64_t>(m_r[op->n]) * m_r[op->m];
    m_mach = static_cast<uint32_t>(product >> 32);
    m_macl = static_cast<uint32_t>(product);
    NEXT_MUL_OP(MultiplyDmul);
  }

L_DmulsL:
  {
    PREPARE_ACC_OP();
    const int64_t product =
        static_cast<int64_t>(static_cast<int32_t>(m_r[op->n])) *
        static_cast<int32_t>(m_r[op->m]);
    m_mach = static_cast<uint32_t>(static_cast<uint64_t>(product) >> 32);
    m_macl = static_cast<uint32_t>(product);
    NEXT_MUL_OP(MultiplyDmul);
  }

L_Clrmac:
  {
    PREPARE_ACC_OP();
    m_mach = 0;
    m_macl = 0;
    NEXT_ACCMUL_OP();
  }

L_LdsMach:
  {
    PREPARE_ACC_OP();
    m_mach = m_r[op->n];
    NEXT_ACCMUL_OP();
  }

L_LdsMacl:
  {
    PREPARE_ACC_OP();
    m_macl = m_r[op->n];
    NEXT_ACCMUL_OP();
  }

// Loads: the cache line, the prefetches and the instruction word are all
// secured before the destination register changes.
#define SH2_LOAD_HANDLER(name, size, address_expr, post, to_r0)         \
  L_##name:                                                             \
  {                                                                     \
    uint32_t load_val = 0;                                              \
    size_t load_idx = 0;                                                \
    size_t load_way = 0;                                                \
    const uint32_t load_address = (address_expr);                       \
    bool hit = false;                                                   \
    if constexpr ((size) == 1) {                                        \
      uint8_t value = 0;                                                \
      hit = m_cache.peek8(load_address, value, load_idx, load_way);     \
      load_val = static_cast<uint32_t>(                                 \
          static_cast<int32_t>(static_cast<int8_t>(value)));            \
    } else if constexpr ((size) == 2) {                                 \
      uint16_t value = 0;                                               \
      hit = m_cache.peek16(load_address, value, load_idx, load_way);    \
      load_val = static_cast<uint32_t>(                                 \
          static_cast<int32_t>(static_cast<int16_t>(value)));           \
    } else {                                                            \
      hit = m_cache.peek32(load_address, load_val, load_idx, load_way); \
    }                                                                   \
    if (!hit) {                                                         \
      /* Negative-cache PCs whose op 0 reads uncached space. */         \
      if (op == first_op && (load_address & 0xE0000000u) != 0)          \
        cur_block->op_count = 0;                                        \
      goto L_done;                                                      \
    }                                                                   \
    PREPARE_ACC_OP();                                                   \
    m_cache.touch_line(load_idx, load_way);                             \
    if constexpr ((post) != 0) {                                        \
      m_r[op->m] += (post);                                             \
      m_r[op->n] = load_val;                                            \
    } else if constexpr ((to_r0) != 0) {                                \
      m_r[0] = load_val;                                                \
    } else {                                                            \
      m_r[op->n] = load_val;                                            \
    }                                                                   \
    m_pc = op->pc + 2u;                                                 \
    irl_delay = 5u;                                                     \
    OP_TAIL_NO_SLOT();                                                  \
    if (need_pa2)                                                       \
      commit_prefetch_ahead(pa2_addr, pa2_data, pa2_idx, pa2_way);      \
    ADVANCE();                                                          \
  }

  SH2_LOAD_HANDLER(LoadPc16, 2, op->imm, 0, 0)
  SH2_LOAD_HANDLER(LoadPc32, 4, op->imm, 0, 0)
  SH2_LOAD_HANDLER(LoadReg8, 1, m_r[op->m], 0, 0)
  SH2_LOAD_HANDLER(LoadReg16, 2, m_r[op->m], 0, 0)
  SH2_LOAD_HANDLER(LoadReg32, 4, m_r[op->m], 0, 0)
  SH2_LOAD_HANDLER(LoadPost8, 1, m_r[op->m], 1, 0)
  SH2_LOAD_HANDLER(LoadPost16, 2, m_r[op->m], 2, 0)
  SH2_LOAD_HANDLER(LoadPost32, 4, m_r[op->m], 4, 0)
  SH2_LOAD_HANDLER(LoadDisp32, 4, m_r[op->m] + op->imm, 0, 0)
  SH2_LOAD_HANDLER(LoadDisp8R0, 1, m_r[op->m] + op->imm, 0, 1)
  SH2_LOAD_HANDLER(LoadDisp16R0, 2, m_r[op->m] + op->imm, 0, 1)
  SH2_LOAD_HANDLER(LoadIdx8, 1, m_r[0] + m_r[op->m], 0, 0)
  SH2_LOAD_HANDLER(LoadIdx16, 2, m_r[0] + m_r[op->m], 0, 0)
  SH2_LOAD_HANDLER(LoadIdx32, 4, m_r[0] + m_r[op->m], 0, 0)
  SH2_LOAD_HANDLER(LoadGbr8, 1, m_gbr + op->imm, 0, 1)
  SH2_LOAD_HANDLER(LoadGbr16, 2, m_gbr + op->imm, 0, 1)
  SH2_LOAD_HANDLER(LoadGbr32, 4, m_gbr + op->imm, 0, 1)

// Conditional branches with a delay slot end the block either way.
L_BtS:
  if (!(m_sr & 1u))
    goto L_branch_fallthrough;
  FETCH_INSTR();
  cycles += 1u;
  m_branch_target = op->imm;
  goto L_delayed_branch;

L_BfS:
  if (m_sr & 1u)
    goto L_branch_fallthrough;
  FETCH_INSTR();
  cycles += 1u;
  m_branch_target = op->imm;
  goto L_delayed_branch;

L_Bt:
L_Bf:
  {
    const bool taken =
        op->kind == Sh2OpKind::Bt ? (m_sr & 1u) != 0 : (m_sr & 1u) == 0;
    const uint32_t target = op->imm;
    uint32_t discard_word = 0;
    uint32_t target_word = 0;
    size_t discard_idx = 0;
    size_t discard_way = 0;
    size_t target_idx = 0;
    size_t target_way = 0;
    if (taken) {
      // The taken branch throws the next longword away and fetches the
      // target; both have to be in the cache for the block to do it.
      const uint32_t discard_addr = op->pc + 4u;
      if ((target & 1u) != 0 || target >= 0x20000000u ||
          discard_addr >= 0x20000000u ||
          !m_cache.peek32(discard_addr & ~3u, discard_word, discard_idx,
                          discard_way) ||
          !m_cache.peek32(target & ~3u, target_word, target_idx, target_way))
        goto L_done;
    }
    FETCH_INSTR();
    if (taken) {
      m_cache.touch_line(discard_idx, discard_way);
      clear_fetch_ahead();
      m_cache.touch_line(target_idx, target_way);
      m_fetch_valid = 1;
      m_fetch_address = target & ~3u;
      m_fetch_data = target_word;
      m_pc = target;
      cycles += 2u;
    } else {
      m_pc = op->pc + 2u;
    }
    goto L_branch_tail;
  }

L_Bra:
  FETCH_INSTR();
  m_branch_target = op->imm;
  goto L_delayed_branch;

L_Bsr:
  FETCH_INSTR();
  m_pr = op->pc + 4u;
  m_branch_target = op->imm;
  goto L_delayed_branch;

L_Rts:
  FETCH_INSTR();
  m_branch_target = m_pr;
  goto L_delayed_branch;

L_Jmp:
  FETCH_INSTR();
  m_branch_target = m_r[op->n];
  goto L_delayed_branch;

L_Jsr:
  FETCH_INSTR();
  m_pr = op->pc + 4u;
  m_branch_target = m_r[op->n];
  goto L_delayed_branch;

L_Braf:
  FETCH_INSTR();
  m_branch_target = op->pc + 4u + m_r[op->n];
  goto L_delayed_branch;

L_Bsrf:
  FETCH_INSTR();
  m_pr = op->pc + 4u;
  m_branch_target = op->pc + 4u + m_r[op->n];
  goto L_delayed_branch;

L_branch_fallthrough:
  FETCH_INSTR();
  m_pc = op->pc + 2u;
L_branch_tail:
  OP_TAIL_NO_SLOT();
  goto L_next_block;

// A delayed branch: the slot runs here when the block holds it and the
// target is cached, otherwise the interpreter takes the slot itself.
L_delayed_branch:
  {
    m_fetch_valid = 0;
    m_delay_slots = 1;
    m_pc = op->pc + 2u;
    OP_TAIL_NO_SLOT();

    if (spent >= limit || !cur_block->has_delay_op)
      goto L_done;
    const uint32_t target = m_branch_target;
    if ((target & 1u) != 0 || target >= 0x20000000u)
      goto L_done;
    uint32_t target_word = 0;
    size_t target_idx = 0;
    size_t target_way = 0;
    if (!m_cache.peek32(target & ~3u, target_word, target_idx, target_way))
      goto L_done;
    const Sh2MicroOp &slot_op = cur_block->delay_op;
    if (!fetch_from_line(slot_op))
      goto L_done;
    clear_fetch_ahead();
    m_cache.touch_line(target_idx, target_way);
    m_fetch_valid = 1;
    m_fetch_address = target & ~3u;
    m_fetch_data = target_word;

    op = &slot_op;
    cycles = op->cycles;
    if (load_dest != LoadNone &&
        load_use_conflict(op->raw_op, op->load_use_regs, load_dest, load_reg))
      cycles++;
    DISPATCH_OP();
  }

L_delay_done:
  m_delay_slots = 0;
  m_pc = m_branch_target;
  goto L_next_block;

// An op that read the MUL pipeline drains whatever multiply is in flight.
L_read_multiplier:
  if (mul != MultiplyNone) [[unlikely]]
    cycles += multiplier_penalty(mul, MultiplyNone, true, mul_gap);
  mul = MultiplyNone;
  mul_gap = 0;
  NEXT_OP();

L_done:
  m_load_destination = load_dest;
  m_load_register = load_reg;
  m_multiplier = mul;
  m_multiplier_gap = mul_gap;
  m_interrupt_block = int_block;
  m_irl_delay = static_cast<uint8_t>(irl_delay);

  if (spent != 0) {
    m_frt.advance(spent);
    m_bsc.advance(spent);
    m_write_buffer -= std::min(m_write_buffer, spent);
    m_write_fresh = false;
  }
  return spent;

#undef SH2_LOAD_HANDLER
#undef FETCH_INSTR
#undef PREPARE_ACC_OP
#undef NEXT_ACCMUL_OP
#undef NEXT_MUL_OP
#undef NEXT_ACC_TAIL
#undef NEXT_OP
#undef ADVANCE
#undef OP_TAIL_NO_SLOT
#undef DISPATCH_OP
}


}  // namespace generator
