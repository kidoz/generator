/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <array>
#include <cstdint>

namespace generator {

/* Every op a cached block can hold. The list drives the kind enum, the
 * handler table and the portable dispatch in sh2_block.cpp, so they cannot
 * drift apart. Order matters: the multiply ops form one contiguous run and
 * the branches must come last. */
// clang-format off
#define SH2_BLOCK_OP_LIST(X)                                                   \
  /* stream control */                                                         \
  X(BlockEnd)                                                                  \
  /* register, ALU and immediate ops: no memory traffic, no branch */          \
  X(Nop) X(MovReg) X(MovImm) X(AddReg) X(AddImm) X(SubReg) X(AndReg) X(OrReg)  \
  X(XorReg) X(NotReg) X(NegReg) X(NegcReg) X(SwapB) X(SwapW) X(ExtuB)          \
  X(ExtuW) X(ExtsB) X(ExtsW) X(Xtrct) X(AndImm) X(OrImm) X(XorImm) X(TstReg)   \
  X(TstImm) X(CmpEqReg) X(CmpEqImm) X(CmpHs) X(CmpGe) X(CmpHi) X(CmpGt)        \
  X(CmpStr) X(CmpPz) X(CmpPl) X(Dt) X(Addc) X(Addv) X(Subc) X(Subv) X(Div0U)   \
  X(Div0S) X(Div1) X(Clrt) X(Sett) X(Movt) X(Shll) X(Shlr) X(Shar) X(Rotl)     \
  X(Rotr) X(Rotcl) X(Rotcr) X(ShllN) X(ShlrN) X(Shad) X(Shld) X(Mova)          \
  X(StcSr) X(StcGbr) X(StcVbr) X(StsMach) X(StsMacl) X(StsPr) X(LdcSr)         \
  X(LdcGbr) X(LdcVbr) X(LdsPr)                                                 \
  /* multiplies: open a MUL pipeline slot that later ops may stall on */       \
  X(MuluW) X(MulsW) X(MulL) X(DmuluL) X(DmulsL)                                \
  /* register-only ops the interpreter counts as one bus access */             \
  X(Clrmac) X(LdsMach) X(LdsMacl)                                              \
  /* loads that must hit the cache */                                          \
  X(LoadPc16) X(LoadPc32) X(LoadReg8) X(LoadReg16) X(LoadReg32) X(LoadPost8)    \
  X(LoadPost16) X(LoadPost32) X(LoadDisp32) X(LoadDisp8R0) X(LoadDisp16R0)     \
  X(LoadIdx8) X(LoadIdx16) X(LoadIdx32) X(LoadGbr8) X(LoadGbr16) X(LoadGbr32)  \
  /* branches: each one ends a block */                                        \
  X(Bt) X(Bf) X(BtS) X(BfS) X(Bra) X(Bsr) X(Rts) X(Jmp) X(Jsr) X(Braf) X(Bsrf)
// clang-format on

enum class Sh2OpKind : uint8_t {
#define SH2_BLOCK_OP_ENUM(name) name,
  SH2_BLOCK_OP_LIST(SH2_BLOCK_OP_ENUM)
#undef SH2_BLOCK_OP_ENUM
  Count,
};

/* One pre-decoded instruction. Everything the executor needs sits inline so
 * a block runs without consulting the opcode tables again. */
struct Sh2MicroOp {
  /* Address of this op's executor label; null outside GCC/Clang builds. */
  const void *handler = nullptr;
  /* Branch target, scaled displacement or immediate. */
  uint32_t imm = 0;
  /* The instruction longword as the cache line holds it. */
  uint32_t fetch_word = 0;
  uint32_t pc = 0;
  uint16_t raw_op = 0;
  uint16_t load_use_regs = 0;
  uint8_t n = 0;
  uint8_t m = 0;
  /* Base cycles plus the memory contention fixed at this op's position. */
  uint8_t cycles = 1;
  // bits 0..1: memory accesses the interpreter model charges (0..2)
  // bit 2: the op sits in the odd halfword of its longword
  // bit 3: the op blocks interrupt entry for the next instruction
  // bit 4: register op: load the instruction word before dispatching
  // bit 5: the op reads the MUL pipeline
  // bit 6: the op loads a register from the cache
  // bit 7: the op is the cached delay slot at the end of a block
  uint8_t flags = 0;
  uint8_t out_load_dest = 0;
  uint8_t out_load_reg = 0;
  Sh2OpKind kind = Sh2OpKind::BlockEnd;
  uint8_t line_idx_way = 0;

  uint8_t line_idx() const
  {
    return line_idx_way >> 2;
  }
  uint8_t line_way() const
  {
    return line_idx_way & 3u;
  }
};
static_assert(sizeof(Sh2MicroOp) == 32);

struct Sh2Block {
  static constexpr uint8_t kMaxOps = 12;
  static constexpr uint8_t kMaxLines = 4;

  uint32_t start_pc = 0xFFFFFFFFu;
  std::array<uint32_t, kMaxLines> line_gen{};
  std::array<uint8_t, kMaxLines> line_idx{};
  std::array<uint8_t, kMaxLines> line_way{};
  uint8_t num_lines = 0;
  uint8_t op_count = 0;
  uint8_t has_delay_op = 0;
  /* The pure delay-slot op of the branch that ends this block. */
  Sh2MicroOp delay_op{};
  /* The ops in address order, terminated by a BlockEnd op. */
  std::array<Sh2MicroOp, kMaxOps + 1> ops{};
};

/* Direct-mapped by start address; a colliding block simply recompiles. A
 * block stays valid while every cache line it was decoded from keeps the
 * generation it had at compile time. */
struct Sh2BlockCache {
  static constexpr size_t kSlots = 1024;
  std::array<Sh2Block, kSlots> slots{};

  void clear()
  {
    for (auto &slot : slots)
      slot.num_lines = 0;
  }
};

}  // namespace generator
