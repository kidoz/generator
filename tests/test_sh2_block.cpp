/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sh2/sh2.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <tuple>
#include <vector>

using namespace generator;

namespace {

class FlatBus : public Sh2BusInterface {
public:
  std::array<uint8_t, 0x10000> memory{};

  uint8_t read8(uint32_t addr) override
  {
    return memory[addr & 0xFFFF];
  }
  uint16_t read16(uint32_t addr) override
  {
    return (uint16_t)(read8(addr) << 8 | read8(addr + 1));
  }
  uint32_t read32(uint32_t addr) override
  {
    return (uint32_t)read16(addr) << 16 | read16(addr + 2);
  }
  void write8(uint32_t addr, uint8_t value) override
  {
    memory[addr & 0xFFFF] = value;
  }
  void write16(uint32_t addr, uint16_t value) override
  {
    write8(addr, value >> 8);
    write8(addr + 1, (uint8_t)value);
  }
  void write32(uint32_t addr, uint32_t value) override
  {
    write16(addr, value >> 16);
    write16(addr + 2, (uint16_t)value);
  }
};

using Memory = std::array<uint8_t, 0x10000>;
using State = Sh2::SavedState;

constexpr uint32_t kCode = 0x100;
constexpr uint32_t kStack = 0x8F0;

void put16(Memory &memory, uint32_t address, uint16_t value)
{
  memory[address & 0xFFFF] = value >> 8;
  memory[(address + 1) & 0xFFFF] = value & 0xFF;
}

std::string hex4(uint32_t value)
{
  char text[8];
  std::snprintf(text, sizeof text, "%04x", value);
  return text;
}

// The saved states are aggregates built from brace lists, so their padding
// bytes are not comparable. Every field goes through a tuple of references
// instead; scalars and std::arrays compare as they are.
template <typename T> const T &fields(const T &value)
{
  return value;
}

auto fields(const Sh2::FetchAheadState &s)
{
  return std::tie(s.valid, s.address, s.data);
}

auto fields(const Sh2Bsc::SavedState &s)
{
  return std::tie(s.bcr1, s.bcr2, s.wcr, s.mcr, s.rtcsr, s.rtcnt, s.rtcor,
                  s.read_cmf, s.clock_accumulator, s.refresh_pending,
                  s.last_area, s.last_read, s.access_gap,
                  s.self_refresh_release);
}

auto fields(const Sh2Frt::SavedState &s)
{
  return std::tie(s.frc, s.ocra, s.ocrb, s.icr, s.tier, s.ftcsr, s.tcr, s.tocr,
                  s.temp, s.read_flags, s.clock_accumulator);
}

auto fields(const Sh2Dmac::SavedState::Channel &s)
{
  return std::tie(s.sar, s.dar, s.tcr, s.chcr, s.vcr, s.unit_cycles, s.active,
                  s.read_te);
}

auto fields(const Sh2Dmac::SavedState &s)
{
  return std::make_tuple(fields(s.channels[0]), fields(s.channels[1]),
                         std::tie(s.dmaor, s.cycle_credit, s.next_channel),
                         std::tie(s.drcr[0], s.drcr[1]),
                         std::tie(s.dreq_level[0], s.dreq_level[1]),
                         std::tie(s.edge_pending[0], s.edge_pending[1]),
                         std::tie(s.module_pending[0], s.module_pending[1]));
}

auto fields(const Sh2Divu::SavedState &s)
{
  return std::tie(s.dvsr, s.dvdnth, s.dvdntl, s.dvcr, s.vcrdiv,
                  s.pending_remainder, s.pending_quotient, s.remaining_cycles,
                  s.pending_overflow, s.overflow_positive);
}

auto fields(const Sh2Intc::SavedState &s)
{
  return std::tie(s.ipra, s.iprb, s.vcra, s.vcrb, s.vcrc, s.vcrd, s.vcrwdt,
                  s.icr, s.irl_level, s.irl_vector);
}

bool same_cache(const Sh2Cache::SavedState &a, const Sh2Cache::SavedState &b)
{
  if (a.ccr != b.ccr)
    return false;
  for (size_t way = 0; way < 4; way++) {
    for (size_t index = 0; index < 64; index++) {
      const auto &x = a.entries[way][index];
      const auto &y = b.entries[way][index];
      if (x.tag != y.tag || x.lru != y.lru || x.valid != y.valid ||
          x.data != y.data)
        return false;
    }
  }
  return true;
}

// Names of the saved fields the two states disagree on.
std::string differences(const State &a, const State &b)
{
  std::string out;
  auto note = [&](const char *name, bool differs) {
    if (differs)
      out += ' ', out += name;
  };
  note("cache", !same_cache(a.cache, b.cache));
  note("fetch_ahead", !(fields(a.fetch_ahead[0]) == fields(b.fetch_ahead[0]) &&
                        fields(a.fetch_ahead[1]) == fields(b.fetch_ahead[1])));
#define SH2_BLOCK_FIELD(name) note(#name, !(fields(a.name) == fields(b.name)))
  SH2_BLOCK_FIELD(dmac);
  SH2_BLOCK_FIELD(divu);
  SH2_BLOCK_FIELD(frt);
  SH2_BLOCK_FIELD(intc);
  SH2_BLOCK_FIELD(r);
  SH2_BLOCK_FIELD(mach);
  SH2_BLOCK_FIELD(macl);
  SH2_BLOCK_FIELD(pr);
  SH2_BLOCK_FIELD(gbr);
  SH2_BLOCK_FIELD(vbr);
  SH2_BLOCK_FIELD(pc);
  SH2_BLOCK_FIELD(branch_target);
  SH2_BLOCK_FIELD(stall_cycles);
  SH2_BLOCK_FIELD(sr);
  SH2_BLOCK_FIELD(delay_slots);
  SH2_BLOCK_FIELD(pending_vector);
  SH2_BLOCK_FIELD(pending_level);
  SH2_BLOCK_FIELD(fault);
  SH2_BLOCK_FIELD(load_destination);
  SH2_BLOCK_FIELD(load_register);
  SH2_BLOCK_FIELD(multiplier);
  SH2_BLOCK_FIELD(multiplier_gap);
  SH2_BLOCK_FIELD(fetch_valid);
  SH2_BLOCK_FIELD(fetch_address);
  SH2_BLOCK_FIELD(fetch_data);
  SH2_BLOCK_FIELD(write_buffer);
  SH2_BLOCK_FIELD(interrupt_block);
  SH2_BLOCK_FIELD(irl_delay);
  SH2_BLOCK_FIELD(bsc);
#undef SH2_BLOCK_FIELD
  return out;
}

// Two cores over the same memory. `interpreter` only ever calls step();
// `block` runs cached bursts and falls back to step() whenever a burst is
// refused.
struct Lockstep {
  FlatBus interpreter_bus;
  FlatBus block_bus;
  Sh2 interpreter{interpreter_bus};
  Sh2 block{block_bus};
  // Cycles the block executor ran during the last `run`.
  uint32_t burst_cycles = 0;

  Lockstep()
  {
    interpreter.reset();
    block.reset();
  }

  void load(const Memory &memory, const State &state)
  {
    interpreter_bus.memory = memory;
    block_bus.memory = memory;
    interpreter.restore(state);
    block.restore(state);
  }

  // Advances both cores by at least `cycles`, comparing cycle totals after
  // every burst and the complete state after every burst that ran. Returns
  // an empty string when the cores agree.
  std::string run(uint32_t cycles, uint32_t budget)
  {
    burst_cycles = 0;
    uint32_t interpreter_cycles = 0;
    uint32_t block_cycles = 0;
    while (block_cycles < cycles) {
      uint32_t spent = block.run_block_burst(budget);
      const bool burst = spent != 0;
      if (!burst)
        spent = block.step();
      if (spent == 0)
        break;
      block_cycles += spent;
      if (burst)
        burst_cycles += spent;
      while (interpreter_cycles < block_cycles) {
        const uint32_t used = interpreter.step();
        if (used == 0)
          break;
        interpreter_cycles += used;
      }
      if (interpreter_cycles != block_cycles)
        return "cycle totals " + std::to_string(interpreter_cycles) + " vs " +
               std::to_string(block_cycles);
      // A refused burst ran the interpreter on both cores.
      if (burst) {
        const std::string diff = differences(interpreter.save(), block.save());
        if (!diff.empty())
          return "state:" + diff;
      }
    }
    if (interpreter_bus.memory != block_bus.memory)
      return "bus memory";
    return differences(interpreter.save(), block.save()).empty()
               ? ""
               : "final state";
  }
};

// Marks the line holding `address` as cached, holding what the bus holds.
void cache_line(State &state, const Memory &memory, uint32_t address,
                size_t way = 0)
{
  const uint32_t line = address & ~0xFu;
  auto &entry = state.cache.entries[way][(line >> 4) & 0x3F];
  entry.tag = address & 0x1FFFFE00;
  entry.valid = true;
  for (size_t byte = 0; byte < entry.data.size(); byte++)
    entry.data[byte] = memory[(line + byte) & 0xFFFF];
}

// Sends every exception to a handler that steps the saved program counter
// past the faulting instruction and returns.
void install_skip_handler(Memory &memory, uint32_t address)
{
  for (const uint32_t vector : {4, 6, 7, 9, 10, 11, 12}) {
    put16(memory, vector * 4, address >> 8);
    put16(memory, vector * 4 + 2, address & 0xFFFF);
  }
  put16(memory, address + 0x00, 0x63F2);  // MOV.L @R15,R3
  put16(memory, address + 0x02, 0x7302);  // ADD #2,R3
  put16(memory, address + 0x04, 0x23F2);  // MOV.L R3,@R15
  put16(memory, address + 0x06, 0x002B);  // RTE
  put16(memory, address + 0x08, 0x0009);  // NOP
}

constexpr uint32_t kHandler = 0x140;

Memory opcode_memory()
{
  Memory memory{};
  put16(memory, 0x00, kCode >> 8);
  put16(memory, 0x02, kCode & 0xFFFF);
  put16(memory, 0x04, kStack >> 8);
  put16(memory, 0x06, kStack & 0xFFFF);
  install_skip_handler(memory, kHandler);
  // Data lines with bits set in every byte and halfword position.
  for (uint32_t address = 0x200; address < 0x310; address += 2)
    put16(memory, address, static_cast<uint16_t>(address * 0x9E37u));
  return memory;
}

// A core with its cache on: the code line, the handler, three data lines
// and the stack line are cached. R8..R11 and GBR point into the data lines
// so that loads hit; R6 and R13 do not.
State opcode_state(const Sh2 &cpu, const Memory &memory)
{
  State state = cpu.save();
  state.pc = kCode;
  state.sr = 0xF0;
  state.pr = kCode + 0x2E;
  state.gbr = 0x204;
  state.mach = 0x01234567;
  state.macl = 0x89ABCDEF;
  state.r = {0x00000004, 0xFFFFFFF8, 0x00000200, 0x00000002,
             0x00000204, 0x00000240, 0x00000380, 0x80000000,
             0x00000208, 0x00000244, 0x00000300, 0x00000001,
             0x0000FFFF, 0x7FFFFFFF, 0x00000010, kStack};
  state.cache.ccr = 1;
  for (const uint32_t line :
       std::array<uint32_t, 6>{kCode, kHandler, 0x200, 0x240, 0x300, 0x840})
    cache_line(state, memory, line);
  return state;
}

struct Variant {
  const char *name;
  std::vector<uint16_t> prefix;
  uint16_t sr;
};

// Where the opcode sits in its block: first, in the odd halfword of the
// leading longword, and in the next longword.
const std::vector<Variant> &positions()
{
  static const std::vector<Variant> list{
      {"first op", {}, 0xF0},
      {"second op (odd halfword)", {0x0009}, 0xF1},
      {"third op (even halfword)", {0x0009, 0x0009}, 0xF0},
  };
  return list;
}

// Instructions behind which the block bakes a stall into the opcode.
const std::vector<Variant> &predecessors()
{
  static const std::vector<Variant> list{
      {"after MOV.L @R2,R0", {0x6022}, 0xF1},
      {"after MULL R3,R2", {0x0327}, 0xF0},
      {"after STS MACL,R1", {0x011A}, 0xF1},
      {"after MULS.W R5,R4 in the odd halfword", {0x0009, 0x254F}, 0xF0},
  };
  return list;
}

// Runs one opcode through both cores; returns an empty string when they
// agree.
std::string check_opcode(uint16_t opcode, const Variant &variant,
                         uint32_t budget, Lockstep &cores)
{
  Memory memory = opcode_memory();
  uint32_t address = kCode;
  for (const uint16_t word : variant.prefix) {
    put16(memory, address, word);
    address += 2;
  }
  put16(memory, address, opcode);
  State state = opcode_state(cores.interpreter, memory);
  state.sr = variant.sr;
  cache_line(state, memory, kCode);
  cores.load(memory, state);
  return cores.run(240, budget);
}

// Compares every opcode behind the given predecessors; reports up to a
// dozen disagreements.
void sweep(const std::vector<Variant> &list)
{
  Lockstep cores;
  std::vector<std::string> failures;
  uint32_t budget = 1;
  uint32_t burst_cycles = 0;
  for (const Variant &variant : list) {
    for (uint32_t opcode = 0; opcode <= 0xFFFF; opcode++) {
      const std::string diff =
          check_opcode(static_cast<uint16_t>(opcode), variant, budget, cores);
      burst_cycles += cores.burst_cycles;
      if (!diff.empty() && failures.size() < 12) {
        failures.push_back(std::string(variant.name) + ": opcode 0x" +
                           hex4(opcode) + " budget " + std::to_string(budget) +
                           ": " + diff);
      }
      // Cycle through burst budgets so stopping mid-block is covered too.
      budget = budget == 64 ? 1 : budget + 7;
    }
  }
  for (const std::string &failure : failures)
    FAIL_CHECK(failure);
  // Most encodings are register, load or branch forms the block runs
  // itself; a setup that left the cache off would compare nothing.
  CHECK(burst_cycles > 20000);
}

// Random but reproducible programs of decodable instructions.
class Program {
public:
  explicit Program(uint32_t seed) : rng_(seed)
  {
  }

  uint32_t pick(uint32_t count)
  {
    return rng_() % count;
  }

  uint32_t scratch()
  {
    return pick(8);
  }

  uint32_t data_register()
  {
    return 8 + pick(4);
  }

  uint32_t value()
  {
    return rng_();
  }

private:
  std::mt19937 rng_;
};

uint16_t register_op(Program &g)
{
  const uint32_t n = g.scratch();
  const uint32_t m = g.pick(13);
  static const uint8_t kGroup3[] = {0, 2,   3,   4,   6,   7,
                                    8, 0xA, 0xB, 0xC, 0xE, 0xF};
  static const uint8_t kGroup6[] = {3, 7, 8, 9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF};
  // Without the VBR forms: a garbage vector base would turn the first
  // illegal instruction into a jump into nowhere.
  static const uint8_t kGroup4[] = {0x00, 0x20, 0x01, 0x04, 0x05, 0x08, 0x09,
                                    0x18, 0x19, 0x28, 0x29, 0x10, 0x11, 0x15,
                                    0x21, 0x24, 0x25, 0x0E, 0x1E, 0x2A, 0x0A,
                                    0x1A, 0x06, 0x16, 0x07, 0x17, 0x26};
  switch (g.pick(11)) {
  case 0:
    return (uint16_t)(0x3000 | n << 8 | m << 4 | kGroup3[g.pick(12)]);
  case 1:
    return (uint16_t)(0x2000 | n << 8 | m << 4 | (7 + g.pick(7)));
  case 2:
    return (uint16_t)(0x6000 | n << 8 | m << 4 | kGroup6[g.pick(10)]);
  case 3:
    return (uint16_t)(0x4000 | n << 8 | kGroup4[g.pick(27)]);
  case 4:
    return (uint16_t)(0x4000 | n << 8 | m << 4 | (g.pick(2) ? 0xC : 0xD));
  case 5:
    return (uint16_t)(n << 8 | g.pick(256));
  case 6:
    return (uint16_t)(0x7000 | n << 8 | g.pick(256));
  case 7:
    return (uint16_t)(0x8008 | g.pick(256));
  case 8:
    return (uint16_t)(0xC000 | (8 + g.pick(4)) << 8 | g.pick(256));
  case 9:
    return (uint16_t)(n << 8 | g.pick(3) * 0x10 | (g.pick(2) ? 2 : 0xA));
  default:
    switch (g.pick(8)) {
    case 0:
      return 0x0009;
    case 1:
      return 0x0018;
    case 2:
      return 0x0008;
    case 3:
      return 0x0028;
    case 4:
      return 0x0019;
    case 5:
      return (uint16_t)(0x0029 | n << 8);
    case 6:
      return (uint16_t)(0xC700 | g.pick(256));
    default:
      return (uint16_t)(0x1000 | n << 8 | m << 4);
    }
  }
}

uint16_t load_op(Program &g)
{
  const uint32_t n = g.scratch();
  const uint32_t a = g.data_register();
  switch (g.pick(8)) {
  case 0:
    return (uint16_t)(0x5000 | n << 8 | a << 4 | g.pick(8));
  case 1:
    return (uint16_t)(0x0000 | n << 8 | a << 4 | (0xC + g.pick(3)));
  case 2:
    return (uint16_t)(0x6000 | n << 8 | a << 4 | g.pick(3));
  case 3:
    return (uint16_t)(0x6000 | n << 8 | a << 4 | (4 + g.pick(3)));
  case 4:
    return (uint16_t)(0x8000 | n << 8 | a << 4 | g.pick(16));
  case 5:
    return (uint16_t)(0x8500 | a << 4 | g.pick(16));
  case 6:
    return (uint16_t)(0x9000 | n << 8 | g.pick(32));
  default:
    return (uint16_t)(0xD000 | n << 8 | g.pick(32));
  }
}

// The register forms carry the data register in bits 7..4 and the address
// register in bits 11..8. The R0-relative byte store lands anywhere in the
// low 64 KiB, so it now and then rewrites the running program.
uint16_t store_op(Program &g)
{
  const uint32_t n = g.scratch();
  const uint32_t a = g.data_register();
  switch (g.pick(6)) {
  case 0:
    return (uint16_t)(0x1000 | a << 8 | n << 4 | g.pick(8));
  case 1:
    return (uint16_t)(0x0000 | a << 8 | n << 4 | (4 + g.pick(3)));
  case 2:
    return (uint16_t)(0x2000 | a << 8 | n << 4 | g.pick(3));
  case 3:
    return (uint16_t)(0x2000 | a << 8 | n << 4 | (4 + g.pick(3)));
  case 4:
    return (uint16_t)(0x8000 | n << 4 | g.pick(256));
  default:
    return (uint16_t)(0xC100 | g.pick(256));
  }
}

uint16_t multiply_op(Program &g)
{
  const uint32_t n = g.scratch();
  const uint32_t m = g.pick(13);
  switch (g.pick(6)) {
  case 0:
    return (uint16_t)(0x2000 | n << 8 | m << 4 | 0xE);
  case 1:
    return (uint16_t)(0x2000 | n << 8 | m << 4 | 0xF);
  case 2:
    return (uint16_t)(0x0000 | n << 8 | m << 4 | 7);
  case 3:
    return (uint16_t)(0x3000 | n << 8 | m << 4 | 5);
  case 4:
    return (uint16_t)(0x3000 | n << 8 | m << 4 | 0xD);
  default:
    return (uint16_t)(0x4000 | n << 8 | m << 4 | 0xF);
  }
}

constexpr uint32_t kProgramEnd = 0x0F00;
constexpr uint32_t kSubroutine = 0x0300;
constexpr uint32_t kProgramHandler = 0x1000;
constexpr uint32_t kExit = 0x1100;

// Appends one instruction, or a branch with a register op behind it.
void emit(Program &g, std::vector<uint16_t> &words)
{
  const uint32_t at = static_cast<uint32_t>(words.size());
  const uint32_t kind = g.pick(100);
  if (kind < 45) {
    words.push_back(register_op(g));
    return;
  }
  if (kind < 62) {
    words.push_back(load_op(g));
    return;
  }
  if (kind < 70) {
    words.push_back(store_op(g));
    return;
  }
  if (kind < 80) {
    words.push_back(multiply_op(g));
    return;
  }
  uint32_t target;
  do {
    target = static_cast<uint32_t>((int32_t)at + (int32_t)g.pick(49) - 24);
  } while (target < 2 || kCode + 2 * (target + 1) >= kProgramEnd);
  const int32_t displacement = (int32_t)target - (int32_t)at - 2;
  switch (g.pick(9)) {
  case 0:
    words.push_back((uint16_t)(0x8900 | (uint8_t)displacement));
    break;
  case 1:
    words.push_back((uint16_t)(0x8B00 | (uint8_t)displacement));
    break;
  case 2:
    words.push_back((uint16_t)(0x8D00 | (uint8_t)displacement));
    break;
  case 3:
    words.push_back((uint16_t)(0x8F00 | (uint8_t)displacement));
    break;
  case 4:
    words.push_back((uint16_t)(0xA000 | (displacement & 0xFFF)));
    break;
  case 5:
    words.push_back((uint16_t)(0xB000 | (displacement & 0xFFF)));
    break;
  case 6:
    words.push_back(0x000B);
    break;
  case 7:
    words.push_back((uint16_t)(0x4C00 | (g.pick(2) ? 0x2B : 0x0B)));
    break;
  default:
    // BRAF/BSRF land at R12 bytes past themselves, and only the first
    // part of the program reaches as far as the subroutine's address.
    if (kCode + 2 * (at + 0x182) >= kProgramEnd) {
      words.push_back(register_op(g));
      return;
    }
    words.push_back((uint16_t)(0x0C00 | (g.pick(2) ? 0x23 : 0x03)));
    break;
  }
  words.push_back(register_op(g));
}

// R0..R7 are scratch, R8..R11 walk the data region and R12 addresses a
// subroutine that returns.
Memory random_memory(uint32_t seed)
{
  Memory memory{};
  install_skip_handler(memory, kProgramHandler);
  Program g(seed);
  std::vector<uint16_t> words;
  while (words.size() + 16 < (kProgramEnd - kCode) / 2)
    emit(g, words);
  for (size_t i = 0; i < words.size(); i++)
    put16(memory, kCode + 2 * i, words[i]);
  for (uint32_t address = kSubroutine; address < kSubroutine + 0x40;
       address += 2)
    put16(memory, address, 0x0009);
  put16(memory, kSubroutine + 0x40, 0x000B);  // RTS
  put16(memory, kSubroutine + 0x42, 0x0009);
  put16(memory, kExit, 0xAFFE);  // BRA .
  put16(memory, kExit + 2, 0x0009);
  Program data(seed * 7919u + 17u);
  for (uint32_t address = 0x4000; address < 0x8000; address += 2)
    put16(memory, address, (uint16_t)data.value());
  return memory;
}

State random_state(const Sh2 &cpu, uint32_t seed)
{
  State state = cpu.save();
  state.pc = kCode;
  state.pr = kExit;
  state.gbr = 0x4000;
  state.cache.ccr = 1;
  Program g(seed * 31u + 7u);
  // Scratch values stay above the vector table.
  for (uint32_t i = 0; i < 8; i++)
    state.r[i] = 0x100 + (g.value() & 0x7FFF);
  for (uint32_t i = 8; i < 12; i++)
    state.r[i] = 0x4000 + (i - 8) * 0x800;
  state.r[12] = kSubroutine;
  state.r[13] = 0x4000;
  state.r[14] = 0x7F00;
  state.r[15] = 0x8000;
  return state;
}

}  // namespace

TEST_CASE("SH-2 block executor agrees with the interpreter on every opcode",
          "[sh2][opcodes]")
{
  sweep(positions());
}

TEST_CASE("SH-2 block executor stalls like the interpreter after each "
          "pipeline predecessor",
          "[sh2][opcodes]")
{
  sweep(predecessors());
}

TEST_CASE("SH-2 block executor agrees with the interpreter on random programs",
          "[sh2]")
{
  bool timer_events = false;
  SECTION("with the FRT idle")
  {
  }
  SECTION("around FRT compare and overflow events")
  {
    timer_events = true;
  }

  Lockstep cores;
  uint32_t budget = 3;
  for (const uint32_t seed : {1u, 2u, 3u, 5u, 8u, 13u, 21u, 34u}) {
    const Memory memory = random_memory(seed);
    State state = random_state(cores.interpreter, seed);
    if (timer_events) {
      // FRC ticks every 8 cycles: compare A at cycle 64, compare B at 96
      // and the overflow at 128.
      state.frt.frc = 0xFFF0;
      state.frt.ocra = 0xFFF8;
      state.frt.ocrb = 0xFFFC;
      state.frt.tier = 0;
    }
    cores.load(memory, state);
    INFO("seed " << seed << " budget " << budget);
    CHECK(cores.run(20000, budget).empty());
    // The generated program has fewer than 1800 opcodes. Most of its useful
    // work must run in bursts; the remaining lockstep cycles also exercise
    // exception handlers that the block executor deliberately refuses.
    CHECK(cores.burst_cycles > 2000);
    budget = budget == 59 ? 3 : budget + 7;
  }
}

TEST_CASE("SH-2 cached blocks drop instructions a store has overwritten",
          "[sh2]")
{
  Memory memory = opcode_memory();
  // Two passes over the block at kCode. DT counts them down in R3 and the
  // first pass rewrites the NOP behind it into ADD #4,R0 before the block
  // runs again.
  put16(memory, kCode + 0x00, 0x4310);  // DT R3
  put16(memory, kCode + 0x02, 0x0009);  // NOP, later ADD #4,R0
  put16(memory, kCode + 0x04, 0x8B01);  // BF kCode + 0x0A while R3 != 0
  put16(memory, kCode + 0x06, 0xAFFE);  // BRA .
  put16(memory, kCode + 0x08, 0x0009);
  put16(memory, kCode + 0x0A, 0x2401);  // MOV.W R0,@R4
  put16(memory, kCode + 0x0C, 0xAFF8);  // BRA kCode
  put16(memory, kCode + 0x0E, 0x0009);
  Lockstep cores;
  State state = opcode_state(cores.interpreter, memory);
  cache_line(state, memory, kCode);
  state.r[0] = 0x7004;
  state.r[3] = 2;
  state.r[4] = kCode + 2;
  cores.load(memory, state);

  REQUIRE(cores.run(400, 64).empty());
  CHECK(cores.block.r(3) == 0);
  CHECK(cores.block.r(0) == 0x7008);
}

TEST_CASE("SH-2 block bursts are refused while the interpreter must run",
          "[sh2]")
{
  Memory memory = opcode_memory();
  for (uint32_t offset = 0; offset < 14; offset += 2)
    put16(memory, kCode + offset, 0x7301);  // ADD #1,R3
  Lockstep cores;
  State state = opcode_state(cores.block, memory);
  cache_line(state, memory, kCode);

  // The burst must leave the core untouched for the interpreter.
  auto refused = [&] {
    REQUIRE_FALSE(cores.block.can_block_burst());
    REQUIRE(cores.block.run_block_burst(64) == 0);
    CHECK(cores.block.pc() == state.pc);
    CHECK(cores.block.r(3) == 2);
  };

  SECTION("nothing blocks an ordinary cached run")
  {
    cores.load(memory, state);
    REQUIRE(cores.block.can_block_burst());
    REQUIRE(cores.block.run_block_burst(64) > 0);
    CHECK(cores.block.r(3) > 2);
  }
  SECTION("the budget is empty")
  {
    cores.load(memory, state);
    REQUIRE(cores.block.run_block_burst(0) == 0);
    CHECK(cores.block.r(3) == 2);
  }
  SECTION("the cache is off")
  {
    state.cache.ccr = 0;
    cores.load(memory, state);
    refused();
  }
  SECTION("the delay slot of a branch is pending")
  {
    state.delay_slots = 1;
    state.branch_target = kCode + 8;
    cores.load(memory, state);
    refused();
  }
  SECTION("an interrupt is pending")
  {
    state.sr = 0;
    cores.load(memory, state);
    REQUIRE(cores.block.request_interrupt(64, 5));
    refused();
  }
  SECTION("an interrupt level is asserted")
  {
    cores.load(memory, state);
    cores.block.set_irl_level(3, 64);
    refused();
  }
  SECTION("the program counter is outside cached space")
  {
    state.pc = 0x20000100;
    cores.load(memory, state);
    refused();
  }
  SECTION("the DMA controller is transferring")
  {
    auto &channel = state.dmac.channels[0];
    channel.sar = 0x200;
    channel.dar = 0x240;
    channel.tcr = 1;
    channel.chcr = 0x5A15;
    channel.unit_cycles = 0;
    channel.active = true;
    state.dmac.dmaor = 1;
    cores.load(memory, state);
    refused();
  }
}
