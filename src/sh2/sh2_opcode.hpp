/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>

namespace generator {

/* Properties of an SH-2 instruction word: which registers and system
 * registers it reads, where a loaded result lands, and how it interacts
 * with the pipeline. The interpreter and the block cache both take their
 * cycle counts and pipeline state from this one description. */
namespace sh2_detail {

enum LoadDestination : uint8_t {
  LoadNone,
  LoadRegister,
  LoadSr,
  LoadGbr,
  LoadVbr,
  LoadPr,
  LoadMach,
  LoadMacl,
};

enum Multiplier : uint8_t {
  MultiplyNone,
  MultiplyWord,
  MultiplyMacW,
  MultiplyMacL,
  MultiplyDmul,
};

template <unsigned Bits> int32_t sign_extend(uint32_t value)
{
  constexpr uint32_t sign = 1u << (Bits - 1);
  return (int32_t)((value ^ sign) - sign);
}

inline void set_t(uint16_t &sr, bool value)
{
  sr = (sr & ~1) | value;
}

inline void accumulate(uint32_t &mach, uint32_t &macl, int64_t product)
{
  const uint64_t accumulator =
      ((uint64_t)mach << 32 | macl) + (uint64_t)product;
  mach = (uint32_t)(accumulator >> 32);
  macl = (uint32_t)accumulator;
}

inline uint16_t register_sources(uint16_t op)
{
  const uint32_t n = (op >> 8) & 0xF;
  const uint32_t m = (op >> 4) & 0xF;
  const uint32_t low = op & 0xF;
  const uint32_t reg_n = 1u << n;
  const uint32_t reg_m = 1u << m;
  switch (op >> 12) {
  case 0:
    if (low == 3 || low == 7 || low == 0xF)
      return reg_n | reg_m;
    if (low >= 4 && low <= 6)
      return reg_n | reg_m | 1;
    if (op == 0x002B)
      return 1u << 15;
    return 0;
  case 1:
  case 2:
  case 3:
    return reg_n | reg_m;
  case 4:
    return low >= 0xC ? reg_n | reg_m : reg_n;
  case 5:
    return reg_m;
  case 6:
    return reg_m;
  case 7:
    return reg_n;
  case 8:
    if (n <= 2)
      return reg_m | 1;
    if (n >= 4 && n <= 6)
      return reg_m;
    if (n == 8)
      return 1;
    return 0;
  case 0xC:
    if (n <= 2 || (n >= 8 && n != 0xC && n != 0xD && n != 0xE))
      return 1;
    if (n == 3)
      return 1u << 15;
    if (n >= 0xC)
      return 1;
    return 0;
  default:
    return 0;
  }
}

inline bool reads_t(uint16_t op)
{
  if ((op & 0xF00F) == 0x3004 || (op & 0xF00F) == 0x300A ||
      (op & 0xF00F) == 0x300E || (op & 0xF00F) == 0x600A)
    return true;
  if ((op & 0xF0FF) == 0x4024 || (op & 0xF0FF) == 0x4025 ||
      (op & 0xF0FF) == 0x0029)
    return true;
  return (op & 0xF000) == 0x8000 &&
         (((op >> 8) & 0xF) == 9 || ((op >> 8) & 0xF) == 0xB ||
          ((op >> 8) & 0xF) == 0xD || ((op >> 8) & 0xF) == 0xF);
}

inline bool reads_gbr(uint16_t op)
{
  const uint32_t n = (op >> 8) & 0xF;
  return (op >> 12) == 0xC && n != 3 && n != 7;
}

inline bool reads_pr(uint16_t op)
{
  return op == 0x000B || (op & 0xF0FF) == 0x002A || (op & 0xF0FF) == 0x4022;
}

inline uint8_t loaded_destination(uint16_t op, uint8_t &reg)
{
  const uint32_t n = (op >> 8) & 0xF;
  const uint32_t low = op & 0xF;
  reg = n;
  switch (op >> 12) {
  case 0:
    if (low >= 0xC && low <= 0xE)
      return LoadRegister;
    return 0;
  case 4:
    switch (op & 0xFF) {
    case 0x06:
      return LoadMach;
    case 0x07:
      return LoadSr;
    case 0x16:
      return LoadMacl;
    case 0x17:
      return LoadGbr;
    case 0x26:
      return LoadPr;
    case 0x27:
      return LoadVbr;
    default:
      return 0;
    }
  case 5:
    return LoadRegister;
  case 6:
    return low <= 2 || (low >= 4 && low <= 6) ? LoadRegister : LoadNone;
  case 8:
    reg = 0;
    return n >= 4 && n <= 6 ? LoadRegister : LoadNone;
  case 9:
  case 0xD:
    return LoadRegister;
  case 0xC:
    reg = 0;
    return (n >= 4 && n <= 6) || n >= 0xC ? LoadRegister : LoadNone;
  default:
    return LoadNone;
  }
}

[[gnu::noinline]] inline bool load_use_conflict_special(uint16_t op,
                                                        uint8_t destination)
{
  if (destination == LoadSr)
    return reads_t(op);
  if (destination == LoadGbr)
    return reads_gbr(op);
  if (destination == LoadVbr)
    return (op & 0xFF00) == 0xC300;
  if (destination == LoadPr)
    return reads_pr(op);
  if (destination == LoadMach || destination == LoadMacl) {
    if ((op & 0xF00F) == 0x000F || (op & 0xF00F) == 0x400F)
      return true;
    const uint32_t n = (op >> 8) & 0xF;
    if ((op & 0xF00F) == 0x000A)
      return n == (destination == LoadMach ? 0 : 1);
    switch (op & 0xF0FF) {
    case 0x4002:
      return destination == LoadMach;
    case 0x4012:
      return destination == LoadMacl;
    default:
      return false;
    }
  }
  return false;
}

inline bool rewrites_pc(uint16_t op)
{
  const uint32_t n = (op >> 8) & 0xF;
  switch (op >> 12) {
  case 0:
    return op == 0x000B || op == 0x002B || (op & 0xF0FF) == 0x0003 ||
           (op & 0xF0FF) == 0x0023;
  case 4:
    return (op & 0xF0FF) == 0x400B || (op & 0xF0FF) == 0x402B;
  case 8:
    return n == 9 || n == 0xB || n == 0xD || n == 0xF;
  case 0xA:
  case 0xB:
    return true;
  case 0xC:
    return n == 3;
  default:
    return false;
  }
}

inline bool disables_interrupts(uint16_t op)
{
  const uint32_t low = op & 0xF;
  if ((op >> 12) == 0 && ((op >> 4) & 0xF) < 3)
    return low == 2 || low == 0xA;
  if ((op >> 12) != 4)
    return false;
  switch (op & 0xFF) {
  case 0x02:
  case 0x03:
  case 0x06:
  case 0x07:
  case 0x0A:
  case 0x0E:
  case 0x12:
  case 0x13:
  case 0x16:
  case 0x17:
  case 0x1A:
  case 0x1E:
  case 0x22:
  case 0x23:
  case 0x26:
  case 0x27:
  case 0x2A:
  case 0x2E:
    return true;
  default:
    return false;
  }
}

inline uint8_t memory_accesses(uint16_t op)
{
  const uint32_t n = (op >> 8) & 0xF;
  const uint32_t low = op & 0xF;
  switch (op >> 12) {
  case 0:
    if (low == 7 || low == 0xF)
      return 2;
    if ((low >= 4 && low <= 6) || (low >= 0xC && low <= 0xE))
      return 1;
    if (op == 0x0028)
      return 1;
    return 0;
  case 1:
  case 5:
  case 9:
  case 0xD:
    return 1;
  case 2:
    return low <= 6 || low >= 0xE ? 1 : 0;
  case 3:
    return low == 5 || low == 0xD ? 2 : 0;
  case 4:
    if (low == 0xF)
      return 2;
    switch (op & 0xFF) {
    case 0x02:
    case 0x03:
    case 0x06:
    case 0x07:
    case 0x0A:
    case 0x12:
    case 0x13:
    case 0x16:
    case 0x17:
    case 0x1A:
    case 0x22:
    case 0x23:
    case 0x26:
    case 0x27:
      return 1;
    default:
      return 0;
    }
  case 6:
    return low <= 2 || (low >= 4 && low <= 6);
  case 8:
    return n <= 6;
  case 0xC:
    return (n <= 6 && n != 3) || n >= 0xC;
  default:
    return 0;
  }
}

inline uint8_t multiplier(uint16_t op)
{
  if ((op & 0xF00F) == 0x200E || (op & 0xF00F) == 0x200F)
    return MultiplyWord;
  if ((op & 0xF00F) == 0x0007 || (op & 0xF00F) == 0x3005 ||
      (op & 0xF00F) == 0x300D)
    return MultiplyDmul;
  if ((op & 0xF00F) == 0x000F)
    return MultiplyMacL;
  if ((op & 0xF00F) == 0x400F)
    return MultiplyMacW;
  return MultiplyNone;
}

inline bool accesses_multiplier(uint16_t op)
{
  if (op == 0x0028)
    return true;
  const uint32_t n = (op >> 8) & 0xF;
  if ((op & 0xF00F) == 0x000A)
    return n < 2;
  switch (op & 0xF0FF) {
  case 0x4002:
  case 0x400A:
  case 0x4012:
  case 0x401A:
  case 0x4006:
  case 0x4016:
    return true;
  default:
    return false;
  }
}

/* Registers an instruction reads whose value a load earlier in the
 * pipeline may still be delivering. */
inline uint16_t load_use_regs(uint16_t op)
{
  uint8_t reg = 0;
  const uint8_t destination = loaded_destination(op, reg);
  uint16_t regs = register_sources(op);
  if ((op & 0xF00F) == 0x000F || (op & 0xF00F) == 0x400F)
    regs = 0;
  else if (destination == LoadRegister)
    regs &= static_cast<uint16_t>(~(1u << reg));
  return regs;
}

inline bool load_use_conflict(uint16_t op, uint16_t load_use_regs,
                              uint8_t destination, uint8_t reg)
{
  if (destination <= LoadRegister) [[likely]]
    return (destination & ((load_use_regs >> reg) & 1u)) != 0;
  return load_use_conflict_special(op, destination);
}

inline uint32_t multiplier_penalty(uint8_t previous, uint8_t current,
                                   bool accesses_multiplier, uint8_t gap)
{
  if (previous == MultiplyNone)
    return 0;
  if (previous == MultiplyWord || previous == MultiplyMacW) {
    if (gap != 0)
      return 0;
    if (current == MultiplyWord || accesses_multiplier)
      return 2;
    return 0;
  }
  if ((current == MultiplyMacW || current == MultiplyMacL ||
       current == MultiplyDmul) &&
      gap != 0)
    return 0;
  if (current == MultiplyWord && gap != 0)
    return gap == 1 ? 1 : 0;
  if (current == MultiplyMacW || current == MultiplyMacL ||
      current == MultiplyDmul || current == MultiplyWord)
    return 2;
  return accesses_multiplier && gap < 4 ? 4 - gap : 0;
}
}  // namespace sh2_detail

}  // namespace generator
