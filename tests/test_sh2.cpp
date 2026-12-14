/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sh2/sh2.hpp"
#include "sh2/sh2_bsc.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <utility>
#include <vector>

using namespace generator;

namespace {

class FlatBus : public Sh2BusInterface {
public:
  std::array<uint8_t, 0x10000> memory{};
  struct DackEvent {
    bool asserted;
    bool active_high;
  };
  struct BusEvent {
    uint32_t address;
    bool write;
  };
  uint32_t device_read_value = 0;
  uint32_t device_width = 0;
  uint32_t device_written_value = 0;
  size_t device_reads = 0;
  size_t device_writes = 0;
  std::vector<DackEvent> dack_events;
  std::vector<BusEvent> bus_events;
  std::vector<uint32_t> read32_addresses;
  uint32_t read_wait = 0;
  uint32_t write_wait = 0;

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
    bus_events.push_back({addr, false});
    read32_addresses.push_back(addr);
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
    bus_events.push_back({addr, true});
    write16(addr, value >> 16);
    write16(addr + 2, (uint16_t)value);
  }
  uint32_t access_wait_states(uint32_t, bool write) const override
  {
    return write ? write_wait : read_wait;
  }
  uint32_t dma_read_device(size_t, uint32_t width) override
  {
    device_reads++;
    device_width = width;
    return device_read_value;
  }
  void dma_write_device(size_t, uint32_t width, uint32_t value) override
  {
    device_writes++;
    device_width = width;
    device_written_value = value;
  }
  void set_dack(size_t, bool asserted, bool active_high) override
  {
    dack_events.push_back({asserted, active_high});
  }
};

void put16(FlatBus &bus, uint32_t addr, uint16_t value)
{
  bus.write16(addr, value);
}

void put32(FlatBus &bus, uint32_t addr, uint32_t value)
{
  bus.write32(addr, value);
}

void run(Sh2 &cpu, int instructions)
{
  for (int i = 0; i < instructions && cpu.fault() == Sh2::Fault::None; i++) {
    cpu.step();
  }
}

FlatBus make_bus()
{
  FlatBus bus;
  put32(bus, 0, 0x100);
  put32(bus, 4, 0x8000);
  return bus;
}

uint32_t peripheral_write8(Sh2 &cpu, FlatBus &bus, uint32_t address,
                           uint8_t value)
{
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x2100);
  cpu.set_r(1, address);
  cpu.set_r(0, value);
  return cpu.step();
}

uint32_t peripheral_read8(Sh2 &cpu, FlatBus &bus, uint32_t address)
{
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x6210);
  cpu.set_r(1, address);
  return cpu.step();
}

uint32_t peripheral_write32(Sh2 &cpu, FlatBus &bus, uint32_t address,
                            uint32_t value)
{
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x2122);
  cpu.set_r(1, address);
  cpu.set_r(2, value);
  return cpu.step();
}

uint32_t peripheral_read32(Sh2 &cpu, FlatBus &bus, uint32_t address)
{
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x6312);
  cpu.set_r(1, address);
  return cpu.step();
}

uint32_t peripheral_write16(Sh2 &cpu, FlatBus &bus, uint32_t address,
                            uint16_t value)
{
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x2121);
  cpu.set_r(1, address);
  cpu.set_r(2, value);
  return cpu.step();
}

uint32_t peripheral_read16(Sh2 &cpu, FlatBus &bus, uint32_t address)
{
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x6311);
  cpu.set_r(1, address);
  return cpu.step();
}

uint32_t peripheral_nops(Sh2 &cpu, FlatBus &bus, uint32_t count)
{
  uint32_t cycles = 0;
  for (uint32_t i = 0; i < count; i++) {
    put16(bus, cpu.pc(), 0x0009);
    cycles += cpu.step();
  }
  return cycles;
}

}  // namespace

TEST_CASE("SH-2 immediate and register ALU instructions execute", "[sh2]")
{
  auto bus = make_bus();
  const std::vector<uint16_t> program{0xE101, 0xE202, 0x312C, 0x7101,
                                      0x2219, 0x231B, 0x241A};
  for (size_t i = 0; i < program.size(); i++)
    put16(bus, 0x100 + i * 2, program[i]);
  Sh2 cpu(bus);
  cpu.reset();
  run(cpu, program.size());
  CHECK(cpu.r(1) == 4);
  CHECK(cpu.r(2) == 0);
  CHECK(cpu.r(3) == 4);
  CHECK(cpu.r(4) == 4);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 denied GBR loads track each retry up to the bus grant",
          "[sh2][retry]")
{
  class PollBus final : public FlatBus {
  public:
    uint32_t operand = 0x20003518;
    bool shortcut = false;
    bool blocked = true;
    bool waiting = false;
    unsigned requests = 0;
    unsigned deferred = 0;

    bool defer_read(uint32_t address, uint32_t size) override
    {
      if (!shortcut || !blocked || address != operand)
        return false;
      if (size == 4)
        read32_addresses.push_back(address);
      ++deferred;
      ++requests;
      return true;
    }
    // FlatBus composes every read width from byte reads. Record the request
    // on its first byte, returning the same wait latch as the adapter bus.
    uint8_t read8(uint32_t address) override
    {
      if (address == operand) {
        ++requests;
        if (blocked)
          waiting = true;
      }
      return FlatBus::read8(address);
    }
    bool take_access_wait() override
    {
      return std::exchange(waiting, false);
    }
  };

  PollBus fast_bus, reference_bus;
  fast_bus.shortcut = true;
  Sh2 fast(fast_bus), reference(reference_bus);
  auto state = reference.save();
  state.pc = 0x12c;
  state.r[15] = 0x8000;
  state.gbr = fast_bus.operand - 6;
  state.fetch_valid = 1;
  state.fetch_address = state.pc;
  state.fetch_data = 0xc5030009;  // MOV.W @(3,GBR),R0 then NOP
  state.cache.ccr = 1;
  bool interrupt = false;
  uint32_t expected_value = 0xffff8765;
  SECTION("the prefetch crosses into an empty cache line")
  {
    state.write_buffer = 2;
  }
  SECTION("the cached prefetch updates LRU")
  {
    auto &entry = state.cache.entries[1][0x13];
    entry.valid = true;
    entry.lru = 0x3f;
  }
  SECTION("a queued prefetch permits a byte load with the cache disabled")
  {
    state.cache.ccr = 0;
    state.fetch_ahead[1] = {1, state.pc + 4, 0x00090009};
    state.fetch_data = 0xc4070009;
    state.gbr = fast_bus.operand - 7;
    expected_value = 0xffffff87;
  }
  SECTION("a full fetch queue permits a longword load without fetching")
  {
    state.cache.ccr = 0;
    state.fetch_ahead = {{{1, 0x140, 0}, {1, 0x144, 0}}};
    state.fetch_data = 0xc6020009;
    state.gbr = fast_bus.operand - 8;
    expected_value = 0x87654321;
  }
  SECTION("an interrupt preempts the waiting load")
  {
    interrupt = true;
  }
  SECTION("burst DMA owns the bus during the first retry")
  {
    state.fetch_ahead[0] = {1, state.pc + 4, 0x00090009};
    auto &channel = state.dmac.channels[0];
    channel.sar = 0x400;
    channel.dar = 0x500;
    channel.tcr = 1;
    channel.chcr = 0x5a15;
    channel.unit_cycles = 0;
    channel.active = true;
    state.dmac.dmaor = 1;
  }

  for (auto *bus : {&fast_bus, &reference_bus}) {
    put32(*bus, bus->operand, 0x87654321);
    put32(*bus, 0x40 * 4, 0x600);
    put32(*bus, 0x400, 0x12345678);
  }
  fast.restore(state);
  reference.restore(state);
  for (int attempt = 0; attempt < 5; ++attempt) {
    CAPTURE(attempt);
    fast_bus.blocked = reference_bus.blocked = interrupt || attempt < 4;
    if (interrupt && attempt == 4) {
      REQUIRE(fast.request_interrupt(0x40, 6));
      REQUIRE(reference.request_interrupt(0x40, 6));
    }
    const auto cycles = reference.step();
    REQUIRE(fast.step() == cycles);
    const auto a = fast.save();
    const auto b = reference.save();
    CHECK(a.pc == b.pc);
    CHECK(a.r == b.r);
    CHECK(a.write_buffer == b.write_buffer);
    CHECK(a.frt.clock_accumulator == b.frt.clock_accumulator);
    CHECK(a.bsc.access_gap == b.bsc.access_gap);
    CHECK(a.dmac.channels[0].tcr == b.dmac.channels[0].tcr);
    CHECK(fast_bus.memory == reference_bus.memory);
    CHECK(fast_bus.read32_addresses == reference_bus.read32_addresses);
    CHECK(fast_bus.requests == reference_bus.requests);
    for (size_t i = 0; i < a.fetch_ahead.size(); ++i) {
      CHECK(a.fetch_ahead[i].valid == b.fetch_ahead[i].valid);
      CHECK(a.fetch_ahead[i].address == b.fetch_ahead[i].address);
      CHECK(a.fetch_ahead[i].data == b.fetch_ahead[i].data);
    }
    for (size_t way = 0; way < 4; ++way) {
      const auto &actual = a.cache.entries[way][0x13];
      const auto &expected = b.cache.entries[way][0x13];
      CHECK(actual.lru == expected.lru);
      CHECK(actual.valid == expected.valid);
      CHECK(actual.data == expected.data);
    }
    if (attempt < 4) {
      CHECK(cycles == 1);
      CHECK(a.pc == state.pc);
      CHECK(a.r[0] == 0);
    }
  }
  REQUIRE(fast_bus.deferred > 0);
  CHECK(fast.pc() == (interrupt ? 0x600 : state.pc + 2));
  if (!interrupt)
    CHECK(fast.r(0) == expected_value);
}

TEST_CASE("SH-2 reset loads the program counter before the stack pointer",
          "[sh2][reset]")
{
  FlatBus bus;
  put32(bus, 0, 0x140);
  put32(bus, 4, 0x06040000);
  put16(bus, 0x140, 0xE12A);  // MOV #42,R1 at the boot entry point
  Sh2 cpu(bus);
  cpu.reset();

  CHECK(cpu.pc() == 0x140);
  CHECK(cpu.r(15) == 0x06040000);
  CHECK(cpu.sr() == 0xF0);
  cpu.step();
  CHECK(cpu.r(1) == 42);
  CHECK(cpu.pc() == 0x142);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 delayed conditional branch executes its slot before target",
          "[sh2]")
{
  auto bus = make_bus();
  const std::vector<uint16_t> program{0xE101, 0xE201, 0x3120, 0x8D01,
                                      0xE105, 0xE107, 0xE10A};
  for (size_t i = 0; i < program.size(); i++)
    put16(bus, 0x100 + i * 2, program[i]);
  Sh2 cpu(bus);
  cpu.reset();
  run(cpu, 4);
  CHECK(cpu.in_delay_slot());
  run(cpu, 1);
  CHECK(cpu.pc() == 0x10C);
  CHECK(cpu.r(1) == 5);
  run(cpu, 1);
  CHECK(cpu.r(1) == 10);
}

TEST_CASE("SH-2 memory instructions preserve width and endian order", "[sh2]")
{
  auto bus = make_bus();
  const std::vector<uint16_t> program{0xE140, 0xE07F, 0x2100,
                                      0x6210, 0x2104, 0x6310};
  for (size_t i = 0; i < program.size(); i++)
    put16(bus, 0x100 + i * 2, program[i]);
  Sh2 cpu(bus);
  cpu.reset();
  run(cpu, program.size());
  CHECK(cpu.r(2) == 0x7F);
  CHECK(cpu.r(1) == 0x3F);
  CHECK(cpu.r(3) == 0x7F);
  CHECK(bus.memory[0x3F] == 0x7F);
  CHECK(bus.memory[0x40] == 0x7F);
  CHECK(bus.memory[0x41] == 0);
  CHECK(bus.memory[0x42] == 0);
  CHECK(bus.memory[0x43] == 0);
}

TEST_CASE("SH-2 BSR and RTS preserve link and delay-slot flow", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0xB006);
  put16(bus, 0x102, 0xE105);
  put16(bus, 0x104, 0xE108);
  put16(bus, 0x110, 0xE107);
  put16(bus, 0x112, 0x000B);
  put16(bus, 0x114, 0x0009);
  Sh2 cpu(bus);
  cpu.reset();
  run(cpu, 2);
  CHECK(cpu.pr() == 0x104);
  CHECK(cpu.pc() == 0x110);
  CHECK(cpu.r(1) == 5);
  run(cpu, 3);
  CHECK(cpu.pc() == 0x104);
  run(cpu, 1);
  CHECK(cpu.r(1) == 8);
}

TEST_CASE("SH-2 signed multiplication writes MACH and MACL", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0xE1FF);
  put16(bus, 0x102, 0xE202);
  put16(bus, 0x104, 0x312D);
  Sh2 cpu(bus);
  cpu.reset();
  run(cpu, 3);
  CHECK(cpu.pc() == 0x106);
  CHECK(cpu.r(1) == 0xFFFFFFFF);
  CHECK(cpu.r(2) == 2);
  CHECK(cpu.fault() == Sh2::Fault::None);
  CHECK(cpu.mach() == 0xFFFFFFFF);
  CHECK(cpu.macl() == 0xFFFFFFFE);
}

TEST_CASE("SH-2 undefined opcodes enter general illegal exception", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0xFFFF);
  put32(bus, 0x10, 0x300);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(15, 0x1000);
  cpu.set_sr(0x30);
  CHECK(cpu.step() == 8);
  CHECK(cpu.pc() == 0x300);
  CHECK(cpu.sr() == 0x30);
  CHECK(cpu.r(15) == 0xFF8);
  CHECK(bus.read32(0xFF8) == 0x100);
  CHECK(bus.read32(0xFFC) == 0x30);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 PC-rewriting delay slots enter slot-illegal exception",
          "[sh2]")
{
  constexpr std::array<uint16_t, 13> opcodes{
      0x442B, 0x440B, 0xA000, 0xB000, 0x000B, 0x002B, 0x8900,
      0x8B00, 0xC300, 0x8F00, 0x8D00, 0x0403, 0x0423,
  };
  for (const uint16_t op : opcodes) {
    INFO(op);
    auto bus = make_bus();
    put16(bus, 0x100, 0xA002);
    put16(bus, 0x102, op);
    put32(bus, 0x1018, 0x300);
    Sh2 cpu(bus);
    cpu.reset();
    auto configured = cpu.save();
    configured.vbr = 0x1000;
    configured.pr = 0x200;
    cpu.restore(configured);
    cpu.set_r(4, 0x200);
    cpu.set_r(15, 0x1000);
    cpu.set_sr(0x30);
    REQUIRE(cpu.step() == 2);
    CHECK(cpu.step() == 8);
    CHECK(cpu.pc() == 0x300);
    CHECK(cpu.sr() == 0x30);
    CHECK(cpu.r(15) == 0xFF8);
    CHECK(bus.read32(0xFF8) == 0x108);
    CHECK(bus.read32(0xFFC) == 0x30);
    CHECK(cpu.fault() == Sh2::Fault::None);
  }
}

TEST_CASE("SH-2 undefined delay slots enter slot-illegal exception", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0xA002);
  put16(bus, 0x102, 0xFFFF);
  put32(bus, 0x1018, 0x300);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  configured.vbr = 0x1000;
  cpu.restore(configured);
  cpu.set_r(15, 0x1000);
  cpu.set_sr(0x30);
  REQUIRE(cpu.step() == 2);
  CHECK(cpu.step() == 8);
  CHECK(cpu.pc() == 0x300);
  CHECK(cpu.sr() == 0x30);
  CHECK(cpu.r(15) == 0xFF8);
  CHECK(bus.read32(0xFF8) == 0x108);
  CHECK(bus.read32(0xFFC) == 0x30);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 post-increment and pre-decrement accesses preserve width",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(1, 0x201);
  cpu.set_r(4, 0x202);
  cpu.set_r(5, 0x204);
  bus.memory[0x201] = 0x80;
  put16(bus, 0x202, 0x8001);
  put32(bus, 0x204, 0x89ABCDEF);
  put16(bus, 0x100, 0x6214);
  put16(bus, 0x102, 0x6315);
  put16(bus, 0x104, 0x6416);
  put16(bus, 0x106, 0x2415);
  put16(bus, 0x108, 0x2516);
  run(cpu, 3);
  CHECK(cpu.r(1) == 0x208);
  CHECK(cpu.r(2) == 0xFFFFFF80);
  CHECK(cpu.r(3) == 0xFFFF8001);
  CHECK(cpu.r(4) == 0x89ABCDEF);
  cpu.set_r(1, 0x12345678);
  cpu.set_r(4, 0x302);
  cpu.set_r(5, 0x304);
  run(cpu, 1);
  CHECK(cpu.r(4) == 0x300);
  CHECK(bus.read16(0x300) == 0x5678);
  run(cpu, 1);
  CHECK(cpu.r(5) == 0x300);
  CHECK(bus.read32(0x300) == 0x12345678);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 displacement and PC-relative addressing use scaled offsets",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(0, 0x11223344);
  cpu.set_r(1, 0x400);
  cpu.set_r(2, 0x11223344);
  put16(bus, 0x100, 0x1123);
  put16(bus, 0x102, 0x8011);
  put16(bus, 0x104, 0x8112);
  run(cpu, 3);
  CHECK(bus.read32(0x40C) == 0x11223344);
  CHECK(bus.memory[0x401] == 0x44);
  CHECK(bus.read16(0x404) == 0x3344);
  bus.memory[0x401] = 0x80;
  put16(bus, 0x106, 0x8411);
  put16(bus, 0x108, 0x5213);
  cpu.invalidate_fetch();
  run(cpu, 1);
  CHECK(cpu.r(0) == 0xFFFFFF80);
  cpu.set_r(2, 0);
  run(cpu, 1);
  CHECK(cpu.r(2) == 0x11223344);
  put16(bus, 0x10A, 0x9400);
  put16(bus, 0x10E, 0x8001);
  cpu.invalidate_fetch();
  run(cpu, 1);
  CHECK(cpu.r(4) == 0xFFFF8001);
  put16(bus, 0x10C, 0xD500);
  put32(bus, 0x110, 0x89ABCDEF);
  cpu.invalidate_fetch();
  run(cpu, 1);
  CHECK(cpu.r(5) == 0x89ABCDEF);
  put16(bus, 0x10E, 0xC701);
  cpu.invalidate_fetch();
  run(cpu, 1);
  CHECK(cpu.r(0) == 0x114);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 GBR addressing scales displacements and uses R0 indexing",
          "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x411E);
  put16(bus, 0x102, 0xC001);
  put16(bus, 0x104, 0xC401);
  put16(bus, 0x106, 0xCC00);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(1, 0x500);
  cpu.set_r(0, 0x7F);
  run(cpu, 3);
  CHECK(cpu.gbr() == 0x500);
  CHECK(bus.memory[0x501] == 0x7F);
  CHECK(cpu.r(0) == 0x7F);
  bus.memory[0x5FF] = 0x80;
  cpu.set_r(0, 0xFF);
  run(cpu, 1);
  CHECK(cpu.r(0) == 0xFFFFFF80);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 arithmetic status flags use original operands", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();

  SECTION("ADDC reports carry")
  {
    put16(bus, 0x100, 0x312E);
    cpu.set_r(1, 0xFFFFFFFF);
    cpu.set_r(2, 0);
    cpu.set_sr(1);
    run(cpu, 1);
    CHECK(cpu.r(1) == 0);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("ADDV reports signed overflow")
  {
    put16(bus, 0x100, 0x312F);
    cpu.set_r(1, 0x7FFFFFFF);
    cpu.set_r(2, 1);
    run(cpu, 1);
    CHECK(cpu.r(1) == 0x80000000);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("SUBC reports borrow")
  {
    put16(bus, 0x100, 0x312A);
    cpu.set_r(1, 0);
    cpu.set_r(2, 0);
    cpu.set_sr(1);
    run(cpu, 1);
    CHECK(cpu.r(1) == 0xFFFFFFFF);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("SUBV reports signed overflow")
  {
    put16(bus, 0x100, 0x312B);
    cpu.set_r(1, 0x80000000);
    cpu.set_r(2, 1);
    run(cpu, 1);
    CHECK(cpu.r(1) == 0x7FFFFFFF);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("CMP STR compares individual bytes")
  {
    put16(bus, 0x100, 0x212C);
    cpu.set_r(1, 0x11223344);
    cpu.set_r(2, 0xAABB3344);
    run(cpu, 1);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("DT decrements and tests zero")
  {
    put16(bus, 0x100, 0x4110);
    cpu.set_r(1, 1);
    run(cpu, 1);
    CHECK(cpu.r(1) == 0);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("NEGC propagates borrow")
  {
    put16(bus, 0x100, 0x621A);
    cpu.set_r(1, 0);
    cpu.set_sr(1);
    run(cpu, 1);
    CHECK(cpu.r(2) == 0xFFFFFFFF);
    CHECK((cpu.sr() & 1) == 1);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 shifts rotations and extensions preserve boundary bits",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();

  SECTION("SHLL and SHLR update T")
  {
    put16(bus, 0x100, 0x4100);
    put16(bus, 0x102, 0x4201);
    cpu.set_r(1, 0x80000001);
    cpu.set_r(2, 0x80000001);
    run(cpu, 2);
    CHECK(cpu.r(1) == 2);
    CHECK(cpu.r(2) == 0x40000000);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("SHAR retains the sign")
  {
    put16(bus, 0x100, 0x4121);
    cpu.set_r(1, 0x80000001);
    run(cpu, 1);
    CHECK(cpu.r(1) == 0xC0000000);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("ROTCL and ROTCR use the previous T")
  {
    put16(bus, 0x100, 0x4124);
    put16(bus, 0x102, 0x4225);
    cpu.set_r(1, 0x80000000);
    cpu.set_r(2, 1);
    cpu.set_sr(1);
    run(cpu, 2);
    CHECK(cpu.r(1) == 1);
    CHECK(cpu.r(2) == 0x80000000);
    CHECK((cpu.sr() & 1) == 1);
  }
  SECTION("extension instructions select signedness")
  {
    put16(bus, 0x100, 0x621C);
    put16(bus, 0x102, 0x631D);
    put16(bus, 0x104, 0x641E);
    put16(bus, 0x106, 0x651F);
    cpu.set_r(1, 0xFFFFFF80);
    cpu.set_sr(0xFFFF);
    run(cpu, 4);
    CHECK(cpu.r(2) == 0x80);
    CHECK(cpu.r(3) == 0xFF80);
    CHECK(cpu.r(4) == 0xFFFFFF80);
    CHECK(cpu.r(5) == 0xFFFFFF80);
  }
  SECTION("SHAD and SHLD support both directions")
  {
    put16(bus, 0x100, 0x421C);
    put16(bus, 0x102, 0x431D);
    cpu.set_r(1, 0xFFFFFFFF);
    cpu.set_r(2, 0x80000000);
    cpu.set_r(3, 0x80000000);
    run(cpu, 2);
    CHECK(cpu.r(2) == 0xC0000000);
    CHECK(cpu.r(3) == 0x40000000);
  }
  SECTION("negative 32-bit shifts do not overflow the host shift")
  {
    put16(bus, 0x100, 0x421C);
    put16(bus, 0x102, 0x431D);
    cpu.set_r(1, 0xFFFFFFE0);
    cpu.set_r(2, 0x80000000);
    cpu.set_r(3, 0x80000000);
    run(cpu, 2);
    CHECK(cpu.r(2) == 0xFFFFFFFF);
    CHECK(cpu.r(3) == 0);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 multiplication and MAC instructions preserve accumulator rules",
          "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x430A);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(3, 0x12345678);

  SECTION("MULS W leaves MACH unchanged")
  {
    put16(bus, 0x102, 0x212F);
    cpu.set_r(1, 0xFFFFFFFE);
    cpu.set_r(2, 3);
    run(cpu, 2);
    CHECK(cpu.mach() == 0x12345678);
    CHECK(cpu.macl() == 0xFFFFFFFA);
  }
  SECTION("MULU W multiplies the full unsigned 16-bit range")
  {
    put16(bus, 0x102, 0x212E);
    cpu.set_r(1, 0xFFFF);
    cpu.set_r(2, 0xFFFF);
    run(cpu, 2);
    CHECK(cpu.mach() == 0x12345678);
    CHECK(cpu.macl() == 0xFFFE0001);
  }
  SECTION("MUL L leaves MACH unchanged")
  {
    put16(bus, 0x102, 0x0127);
    cpu.set_r(1, 0xFFFFFFFF);
    cpu.set_r(2, 0xFFFFFFFF);
    run(cpu, 2);
    CHECK(cpu.mach() == 0x12345678);
    CHECK(cpu.macl() == 1);
  }
  SECTION("DMULU writes the full unsigned product")
  {
    put16(bus, 0x102, 0x3125);
    cpu.set_r(1, 0xFFFFFFFF);
    cpu.set_r(2, 0xFFFFFFFF);
    run(cpu, 2);
    CHECK(cpu.mach() == 0xFFFFFFFE);
    CHECK(cpu.macl() == 1);
  }
  SECTION("MAC W reads memory and advances by two")
  {
    put16(bus, 0x100, 0x412F);
    cpu.set_r(1, 0x200);
    cpu.set_r(2, 0x300);
    put16(bus, 0x200, 0xFFFE);
    put16(bus, 0x300, 3);
    run(cpu, 1);
    CHECK(cpu.mach() == 0xFFFFFFFF);
    CHECK(cpu.macl() == 0xFFFFFFFA);
    CHECK(cpu.r(1) == 0x202);
    CHECK(cpu.r(2) == 0x302);
  }
  SECTION("MAC L reads memory and advances by four")
  {
    put16(bus, 0x100, 0x012F);
    cpu.set_r(1, 0x200);
    cpu.set_r(2, 0x300);
    put32(bus, 0x200, 0xFFFFFFFE);
    put32(bus, 0x300, 3);
    run(cpu, 1);
    CHECK(cpu.mach() == 0xFFFFFFFF);
    CHECK(cpu.macl() == 0xFFFFFFFA);
    CHECK(cpu.r(1) == 0x204);
    CHECK(cpu.r(2) == 0x304);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 JMP JSR and BSRF use register targets and delay slots", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);

  SECTION("JMP does not link")
  {
    put16(bus, 0x100, 0x442B);
    put16(bus, 0x102, 0xE105);
    put16(bus, 0x110, 0xE107);
    cpu.reset();
    cpu.set_r(4, 0x110);
    run(cpu, 2);
    CHECK(cpu.pc() == 0x110);
    CHECK(cpu.pr() == 0);
    CHECK(cpu.r(1) == 5);
  }
  SECTION("JSR links to the instruction after its delay slot")
  {
    put16(bus, 0x100, 0x440B);
    put16(bus, 0x102, 0xE105);
    put16(bus, 0x110, 0xE107);
    cpu.reset();
    cpu.set_r(4, 0x110);
    run(cpu, 2);
    CHECK(cpu.pc() == 0x110);
    CHECK(cpu.pr() == 0x104);
    CHECK(cpu.r(1) == 5);
  }
  SECTION("BSRF adds its register to the branch base")
  {
    put16(bus, 0x100, 0x0503);
    put16(bus, 0x102, 0xE105);
    put16(bus, 0x110, 0xE107);
    cpu.reset();
    cpu.set_r(5, 0xC);
    run(cpu, 2);
    CHECK(cpu.pc() == 0x110);
    CHECK(cpu.pr() == 0x104);
    CHECK(cpu.r(1) == 5);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 unsigned division follows the documented 64 by 32 sequence",
          "[sh2]")
{
  auto bus = make_bus();
  std::vector<uint16_t> program{0x0019};
  for (int i = 0; i < 32; i++) {
    program.push_back(0x4224);
    program.push_back(0x3104);
  }
  program.push_back(0x4224);
  for (size_t i = 0; i < program.size(); i++)
    put16(bus, 0x100 + i * 2, program[i]);
  Sh2 cpu(bus);
  cpu.reset();

  SECTION("ordinary quotient and remainder")
  {
    cpu.set_r(0, 7);
    cpu.set_r(1, 0);
    cpu.set_r(2, 100);
    run(cpu, program.size());
    CHECK(cpu.r(2) == 14);
    CHECK(100 - 7 * cpu.r(2) == 2);
  }
  SECTION("zero dividend")
  {
    cpu.set_r(0, 7);
    cpu.set_r(1, 0);
    cpu.set_r(2, 0);
    run(cpu, program.size());
    CHECK(cpu.r(2) == 0);
  }
  SECTION("maximum dividend")
  {
    cpu.set_r(0, 1);
    cpu.set_r(1, 0);
    cpu.set_r(2, 0xFFFFFFFF);
    run(cpu, program.size());
    CHECK(cpu.r(2) == 0xFFFFFFFF);
  }
  SECTION("high dividend bit")
  {
    cpu.set_r(0, 3);
    cpu.set_r(1, 0);
    cpu.set_r(2, 0x80000000);
    run(cpu, program.size());
    CHECK(cpu.r(2) == 0x2AAAAAAA);
    CHECK(0x80000000 - 3 * cpu.r(2) == 2);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 signed division follows the documented 32 by 32 sequence",
          "[sh2]")
{
  auto bus = make_bus();
  std::vector<uint16_t> program{0x6323, 0x4324, 0x311A, 0x233A, 0x323A, 0x2107};
  for (int i = 0; i < 32; i++) {
    program.push_back(0x4224);
    program.push_back(0x3104);
  }
  program.push_back(0x4224);
  program.push_back(0x323E);
  for (size_t i = 0; i < program.size(); i++)
    put16(bus, 0x100 + i * 2, program[i]);
  Sh2 cpu(bus);
  cpu.reset();

  SECTION("negative dividend")
  {
    cpu.set_r(0, 7);
    cpu.set_r(1, 0);
    cpu.set_r(2, (uint32_t)-100);
    run(cpu, program.size());
    CHECK(cpu.r(2) == (uint32_t)-14);
  }
  SECTION("negative divisor")
  {
    cpu.set_r(0, (uint32_t)-7);
    cpu.set_r(1, 0);
    cpu.set_r(2, 100);
    run(cpu, program.size());
    CHECK(cpu.r(2) == (uint32_t)-14);
  }
  SECTION("negative operands")
  {
    cpu.set_r(0, (uint32_t)-7);
    cpu.set_r(1, 0);
    cpu.set_r(2, (uint32_t)-100);
    run(cpu, program.size());
    CHECK(cpu.r(2) == 14);
  }
  SECTION("minimum signed dividend")
  {
    cpu.set_r(0, 1);
    cpu.set_r(1, 0);
    cpu.set_r(2, 0x80000000);
    run(cpu, program.size());
    CHECK(cpu.r(2) == 0x80000000);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 fixed shifts SWAP and MOVT use their documented encodings",
          "[sh2]")
{
  auto bus = make_bus();
  const std::vector<uint16_t> program{0x4108, 0x4209, 0x4318, 0x4419, 0x4528,
                                      0x4629, 0x0429, 0x6218, 0x6319};
  for (size_t i = 0; i < program.size(); i++)
    put16(bus, 0x100 + i * 2, program[i]);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(1, 1);
  cpu.set_r(2, 0x80);
  cpu.set_r(3, 1);
  cpu.set_r(4, 0x8000);
  cpu.set_r(5, 1);
  cpu.set_r(6, 0x80000001);
  run(cpu, 6);
  CHECK(cpu.r(1) == 4);
  CHECK(cpu.r(2) == 0x20);
  CHECK(cpu.r(3) == 0x100);
  CHECK(cpu.r(4) == 0x80);
  CHECK(cpu.r(5) == 0x10000);
  CHECK(cpu.r(6) == 0x8000);
  cpu.set_sr(1);
  run(cpu, 1);
  CHECK(cpu.r(4) == 1);
  cpu.set_r(1, 0x11223344);
  run(cpu, 2);
  CHECK(cpu.r(2) == 0x11224433);
  CHECK(cpu.r(3) == 0x33441122);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 BRAF branches without linking", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x0523);
  put16(bus, 0x102, 0xE105);
  put16(bus, 0x110, 0xE107);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0xC);
  run(cpu, 2);
  CHECK(cpu.pc() == 0x110);
  CHECK(cpu.pr() == 0);
  CHECK(cpu.r(1) == 5);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 step reports base instruction execution states", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();

  SECTION("ordinary instructions and DIV1 cost one state")
  {
    put16(bus, 0x100, 0x0009);
    put16(bus, 0x102, 0x3104);
    CHECK(cpu.step() == 1);
    CHECK(cpu.step() == 1);
  }
  SECTION("16-bit multiplies include fetch and multiplier contention")
  {
    put16(bus, 0x100, 0x212E);
    put16(bus, 0x102, 0x212F);
    CHECK(cpu.step() == 1);
    CHECK(cpu.step() == 4);
  }
  SECTION("32-bit multiplies include fetch and multiplier contention")
  {
    put16(bus, 0x100, 0x0127);
    put16(bus, 0x102, 0x312D);
    put16(bus, 0x104, 0x3125);
    CHECK(cpu.step() == 3);
    CHECK(cpu.step() == 6);
    CHECK(cpu.step() == 5);
  }
  SECTION("MAC instructions include instruction-fetch contention")
  {
    put16(bus, 0x100, 0x412F);
    put16(bus, 0x102, 0x012F);
    cpu.set_r(1, 0x200);
    cpu.set_r(2, 0x300);
    CHECK(cpu.step() == 4);
    cpu.set_r(1, 0x200);
    cpu.set_r(2, 0x300);
    CHECK(cpu.step() == 5);
  }
  SECTION("BRA and its delay slot are timed independently")
  {
    put16(bus, 0x100, 0xA000);
    put16(bus, 0x102, 0x0009);
    put16(bus, 0x104, 0x0009);
    CHECK(cpu.step() == 2);
    CHECK(cpu.in_delay_slot());
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x104);
  }
  SECTION("taken BT costs three states and skips the following instruction")
  {
    put16(bus, 0x100, 0x8900);
    put16(bus, 0x102, 0xE105);
    put16(bus, 0x104, 0x0009);
    cpu.set_sr(1);
    CHECK(cpu.step() == 3);
    CHECK(cpu.pc() == 0x104);
    CHECK_FALSE(cpu.in_delay_slot());
    CHECK(cpu.r(1) == 0);
  }
  SECTION("non-taken BT costs one state")
  {
    put16(bus, 0x100, 0x8900);
    cpu.set_sr(0);
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x102);
  }
  SECTION("taken BT/S costs two states and executes its delay slot")
  {
    put16(bus, 0x100, 0x8D00);
    put16(bus, 0x102, 0xE105);
    put16(bus, 0x104, 0x0009);
    cpu.set_sr(1);
    CHECK(cpu.step() == 2);
    CHECK(cpu.in_delay_slot());
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x104);
    CHECK(cpu.r(1) == 5);
  }
  SECTION("non-taken BT/S costs one state")
  {
    put16(bus, 0x100, 0x8D00);
    cpu.set_sr(0);
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x102);
  }
  SECTION("JSR and RTS cost two states")
  {
    put16(bus, 0x100, 0x440B);
    put16(bus, 0x102, 0x0009);
    put16(bus, 0x110, 0x000B);
    put16(bus, 0x112, 0x0009);
    cpu.set_r(4, 0x110);
    CHECK(cpu.step() == 2);
    CHECK(cpu.step() == 1);
    CHECK(cpu.step() == 2);
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x104);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 delayed branches fetch destinations during their slots",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  uint16_t op = 0xA006;
  uint32_t target = 0x110;

  SECTION("BRA to a longword boundary")
  {
  }
  SECTION("BSR to a word boundary")
  {
    op = 0xB007;
    target = 0x112;
  }
  SECTION("JMP")
  {
    op = 0x442B;
  }
  SECTION("JSR to a word boundary")
  {
    op = 0x440B;
    target = 0x112;
  }
  SECTION("RTS")
  {
    op = 0x000B;
    target = 0x112;
  }
  SECTION("taken BT/S")
  {
    op = 0x8D06;
  }
  SECTION("RTE to a word boundary")
  {
    op = 0x002B;
    target = 0x112;
  }

  cpu.reset();
  if (op == 0x442B || op == 0x440B)
    cpu.set_r(4, target);
  if (op == 0x000B) {
    auto state = cpu.save();
    state.pr = target;
    cpu.restore(state);
  }
  if (op == 0x8D06)
    cpu.set_sr(1);
  if (op == 0x002B) {
    cpu.set_r(15, 0x1000);
    put32(bus, 0x1000, target);
    put32(bus, 0x1004, 0xF0);
  }
  put16(bus, 0x100, op);
  put16(bus, 0x102, 0xE105);
  put16(bus, target, 0xE107);
  bus.read_wait = 1;
  bus.read32_addresses.clear();

  CHECK(cpu.step() == (op == 0x002B ? 7 : 3));
  CHECK(cpu.step() == 3);
  CHECK(cpu.pc() == target);
  CHECK(cpu.r(1) == 5);
  REQUIRE(bus.read32_addresses.size() == (op == 0x002B ? 5 : 3));
  CHECK(bus.read32_addresses[0] == 0x100);
  if (op == 0x002B) {
    CHECK(bus.read32_addresses[1] == 0x1000);
    CHECK(bus.read32_addresses[2] == 0x1004);
  }
  CHECK(bus.read32_addresses[op == 0x002B ? 3 : 1] == 0x100);
  CHECK(bus.read32_addresses[op == 0x002B ? 4 : 2] == (target & ~3u));
  if (op == 0xB007 || op == 0x440B)
    CHECK(cpu.pr() == 0x104);

  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == target + 2);
  CHECK(cpu.r(1) == 7);
  CHECK(bus.read32_addresses.size() == (op == 0x002B ? 5 : 3));
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 delay-slot memory contention follows destination alignment",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  uint16_t op = 0xA006;
  uint32_t target = 0x110;

  SECTION("longword destination has no following fetch split")
  {
  }
  SECTION("word destination splits the following fetch")
  {
    op = 0xB007;
    target = 0x112;
  }

  put16(bus, 0x100, op);
  put16(bus, 0x102, 0x6212);
  put16(bus, target, 0x0009);
  put32(bus, 0x300, 0x11223344);
  cpu.set_r(1, 0x300);
  bus.read_wait = 1;
  REQUIRE(cpu.step() == 3);
  bus.read32_addresses.clear();

  CHECK(cpu.step() == (target == 0x110 ? 4 : 6));
  CHECK(cpu.r(2) == 0x11223344);
  REQUIRE(bus.read32_addresses.size() == (target == 0x110 ? 3 : 4));
  CHECK(bus.read32_addresses[0] == 0x100);
  CHECK(bus.read32_addresses[1] == 0x110);
  CHECK(bus.read32_addresses[2] == 0x300);
  if (target != 0x110)
    CHECK(bus.read32_addresses[3] == 0x114);
  const auto saved = cpu.save();
  CHECK(saved.fetch_valid == 1);
  Sh2 restored(bus);
  restored.restore(saved);
  bus.read32_addresses.clear();
  CHECK(cpu.step() == 1);
  CHECK(restored.step() == 1);
  CHECK(restored.pc() == cpu.pc());
  CHECK(bus.read32_addresses.empty());
  if (target != 0x110) {
    CHECK(cpu.step() == 1);
    CHECK(restored.step() == 1);
    CHECK(bus.read32_addresses.empty());
  }
}

TEST_CASE("SH-2 conditional branches fetch only taken destinations", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  uint16_t op = 0x8906;
  uint32_t target = 0x110;
  bool taken = true;

  SECTION("taken BT to a longword boundary")
  {
    cpu.set_sr(1);
  }
  SECTION("taken BF to a word boundary")
  {
    op = 0x8B07;
    target = 0x112;
    cpu.set_sr(0);
  }
  SECTION("non-taken BT")
  {
    taken = false;
    cpu.set_sr(0);
  }
  SECTION("non-taken BF")
  {
    op = 0x8B06;
    taken = false;
    cpu.set_sr(1);
  }

  put16(bus, 0x100, op);
  put16(bus, 0x102, 0xE105);
  put16(bus, 0x104, 0x0009);
  put16(bus, target, 0xE107);
  bus.read_wait = 1;
  bus.read32_addresses.clear();

  CHECK(cpu.step() == (taken ? 6 : 2));
  if (taken) {
    CHECK(cpu.pc() == target);
    REQUIRE(bus.read32_addresses.size() == 3);
    CHECK(bus.read32_addresses[0] == 0x100);
    CHECK(bus.read32_addresses[1] == 0x104);
    CHECK(bus.read32_addresses[2] == (target & ~3u));
    CHECK(cpu.r(1) == 0);
    CHECK(cpu.step() == 1);
    CHECK(cpu.r(1) == 7);
    CHECK(bus.read32_addresses.size() == 3);
  } else {
    CHECK(cpu.pc() == 0x102);
    REQUIRE(bus.read32_addresses.size() == 1);
    CHECK(bus.read32_addresses[0] == 0x100);
    CHECK(cpu.step() == 1);
    CHECK(cpu.r(1) == 5);
    REQUIRE(bus.read32_addresses.size() == 1);
  }
}

TEST_CASE("SH-2 cached branch destinations fill during the delay slot", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  REQUIRE(peripheral_write8(cpu, bus, 0xFFFFFE92, 1) == 1);
  uint16_t op = 0xA005;
  uint32_t target = 0x110;

  SECTION("longword destination")
  {
  }
  SECTION("word destination")
  {
    op = 0xA006;
    target = 0x112;
  }

  put16(bus, 0x102, op);
  put16(bus, 0x104, 0xE105);
  put16(bus, target, 0xE107);
  cpu.invalidate_fetch();
  bus.read_wait = 1;
  bus.read32_addresses.clear();

  CHECK(cpu.step() == 10);
  CHECK(cpu.step() == 9);
  CHECK(cpu.r(1) == 5);
  REQUIRE(bus.read32_addresses.size() == 8);
  CHECK(bus.read32_addresses[0] == 0x104);
  CHECK(bus.read32_addresses[1] == 0x108);
  CHECK(bus.read32_addresses[2] == 0x10C);
  CHECK(bus.read32_addresses[3] == 0x100);
  CHECK(bus.read32_addresses[4] == 0x114);
  CHECK(bus.read32_addresses[5] == 0x118);
  CHECK(bus.read32_addresses[6] == 0x11C);
  CHECK(bus.read32_addresses[7] == 0x110);
  CHECK(cpu.step() == 1);
  CHECK(cpu.r(1) == 7);
  CHECK(bus.read32_addresses.size() == 8);
}

TEST_CASE("SH-2 branch and exception overruns fetch and wait in program order",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  bus.read_wait = 1;

  SECTION("taken BT discards the third sequential instruction")
  {
    put16(bus, 0x100, 0x8900);
    put16(bus, 0x102, 0x0009);
    put16(bus, 0x104, 0x0009);
    cpu.set_sr(1);
    bus.read32_addresses.clear();
    CHECK(cpu.step() == 6);
    REQUIRE(bus.read32_addresses.size() == 3);
    CHECK(bus.read32_addresses[0] == 0x100);
    CHECK(bus.read32_addresses[1] == 0x104);
    CHECK(bus.read32_addresses[2] == 0x104);
  }

  SECTION("TRAPA discards two instructions before its vector fetch")
  {
    put16(bus, 0x100, 0x452E);
    put16(bus, 0x102, 0xC320);
    put32(bus, 0x1080, 0x200);
    cpu.set_r(5, 0x1000);
    cpu.set_r(15, 0x1000);
    REQUIRE(cpu.step() == 2);
    bus.read32_addresses.clear();
    CHECK(cpu.step() == 11);
    REQUIRE(bus.read32_addresses.size() == 3);
    CHECK(bus.read32_addresses[0] == 0x104);
    CHECK(bus.read32_addresses[1] == 0x104);
    CHECK(bus.read32_addresses[2] == 0x1080);
  }

  SECTION("interrupt entry fetches one overrun before its vector")
  {
    put16(bus, 0x100, 0x452E);
    put16(bus, 0x102, 0x0009);
    put32(bus, 0x1100, 0x300);
    cpu.set_r(5, 0x1000);
    REQUIRE(cpu.step() == 2);
    cpu.set_sr(0);
    REQUIRE(cpu.request_interrupt(0x40, 1));
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x104);
    bus.read32_addresses.clear();
    CHECK(cpu.step() == 11);
    REQUIRE(bus.read32_addresses.size() == 2);
    CHECK(bus.read32_addresses[0] == 0x104);
    CHECK(bus.read32_addresses[1] == 0x1100);
  }

  SECTION("address error entry fetches one overrun before its vector")
  {
    put16(bus, 0x100, 0x452E);
    put16(bus, 0x102, 0x2122);
    put32(bus, 0x1024, 0x300);
    cpu.set_r(5, 0x1000);
    cpu.set_r(1, 1);
    cpu.set_r(15, 0x1000);
    REQUIRE(cpu.step() == 2);
    bus.read32_addresses.clear();
    CHECK(cpu.step() == 12);
    REQUIRE(bus.read32_addresses.size() == 3);
    CHECK(bus.read32_addresses[0] == 0x104);
    CHECK(bus.read32_addresses[1] == 0x104);
    CHECK(bus.read32_addresses[2] == 0x1024);
  }
}


TEST_CASE("SH-2 TRAPA and RTE preserve stack and processor state", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x452E);
  put16(bus, 0x102, 0xC320);
  put16(bus, 0x104, 0xE105);
  put16(bus, 0x200, 0xE107);
  put16(bus, 0x202, 0x002B);
  put16(bus, 0x204, 0x0009);
  put32(bus, 0x1080, 0x200);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  CHECK(cpu.sr() == 0xF0);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 8);
  CHECK(cpu.pc() == 0x200);
  CHECK(cpu.r(15) == 0x7FF8);
  CHECK(bus.read32(0x7FF8) == 0x104);
  CHECK(bus.read32(0x7FFC) == 0xF0);
  CHECK(cpu.sr() == 0xF0);
  CHECK(cpu.step() == 1);
  CHECK(cpu.r(1) == 7);
  CHECK(cpu.step() == 4);
  CHECK(cpu.in_delay_slot());
  CHECK(cpu.r(15) == 0x8000);
  CHECK(cpu.sr() == 0xF0);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x104);
  CHECK(cpu.step() == 1);
  CHECK(cpu.r(1) == 5);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 interrupts honor masks and unwind nested entries", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x452E);
  put16(bus, 0x102, 0x0009);
  put16(bus, 0x104, 0x0009);
  put16(bus, 0x300, 0x002B);
  put16(bus, 0x302, 0x0009);
  put16(bus, 0x400, 0x002B);
  put16(bus, 0x402, 0x0009);
  put32(bus, 0x1100, 0x300);
  put32(bus, 0x1104, 0x400);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  CHECK_FALSE(cpu.request_interrupt(0x40, 15));
  CHECK(cpu.step() == 1);
  cpu.set_sr(0x30);
  CHECK_FALSE(cpu.request_interrupt(0x40, 3));
  CHECK(cpu.request_interrupt(0x40, 4));
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x104);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x300);
  CHECK(cpu.sr() == 0x40);
  CHECK(cpu.r(15) == 0x7FF8);
  CHECK(bus.read32(0x7FF8) == 0x104);
  CHECK(bus.read32(0x7FFC) == 0x30);
  CHECK_FALSE(cpu.request_interrupt(0x41, 4));
  CHECK(cpu.request_interrupt(0x41, 5));
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x400);
  CHECK(cpu.sr() == 0x50);
  CHECK(cpu.r(15) == 0x7FF0);
  CHECK(bus.read32(0x7FF0) == 0x300);
  CHECK(bus.read32(0x7FF4) == 0x40);
  CHECK(cpu.step() == 4);
  CHECK(cpu.sr() == 0x40);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x300);
  CHECK(cpu.step() == 4);
  CHECK(cpu.sr() == 0x30);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x104);
  CHECK(cpu.r(15) == 0x8000);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 interrupt-disabled instructions defer pending interrupts",
          "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x450E);
  put16(bus, 0x102, 0x0009);
  put16(bus, 0x104, 0x0009);
  put32(bus, 0x1100, 0x300);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  configured.vbr = 0x1000;
  cpu.restore(configured);
  cpu.set_sr(0);
  cpu.set_r(5, 0);
  cpu.set_r(15, 0x1000);
  REQUIRE(cpu.step() == 1);
  CHECK(cpu.pc() == 0x102);
  REQUIRE(cpu.request_interrupt(0x40, 4));

  const auto saved = cpu.save();
  Sh2 restored(bus);
  restored.restore(saved);
  CHECK(cpu.step() == 1);
  CHECK(restored.step() == 1);
  CHECK(cpu.pc() == 0x104);
  CHECK(restored.pc() == 0x104);
  CHECK(cpu.step() == 9);
  CHECK(restored.step() == 9);
  CHECK(cpu.pc() == 0x300);
  CHECK(restored.pc() == 0x300);
  CHECK(cpu.sr() == 0x40);
  CHECK(restored.sr() == 0x40);
  CHECK(bus.read32(0xFF8) == 0x104);
  CHECK(bus.read32(0xFFC) == 0);
  CHECK(cpu.fault() == Sh2::Fault::None);
  CHECK(restored.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 deferred interrupts recheck the current mask before entry",
          "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x0102);  // STC SR,R1
  put16(bus, 0x102, 0x440E);  // LDC R4,SR
  put16(bus, 0x104, 0x0009);
  put16(bus, 0x106, 0x0009);
  put16(bus, 0x108, 0x450E);  // LDC R5,SR
  put16(bus, 0x10A, 0x0009);
  put16(bus, 0x10C, 0x0009);
  put32(bus, 0x1100, 0x300);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  configured.vbr = 0x1000;
  configured.sr = 0;
  cpu.restore(configured);
  cpu.set_r(4, 0x40);
  cpu.set_r(5, 0);
  cpu.set_r(15, 0x1000);

  REQUIRE(cpu.step() == 1);
  REQUIRE(cpu.request_interrupt(0x40, 4));
  CHECK(cpu.step() == 1);
  CHECK(cpu.sr() == 0x40);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x106);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x108);
  CHECK(cpu.save().pending_level == 4);

  CHECK(cpu.step() == 1);
  CHECK(cpu.sr() == 0);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x10C);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x300);
  CHECK(cpu.sr() == 0x40);
  CHECK(bus.read32(0xFF8) == 0x10C);
  CHECK(bus.read32(0xFFC) == 0);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 register transfers cover every interrupt-disabled encoding",
          "[sh2]")
{
  constexpr std::array<uint16_t, 24> opcodes{
      0x0002, 0x0012, 0x0022, 0x000A, 0x001A, 0x002A, 0x4002, 0x4012,
      0x4022, 0x4003, 0x4013, 0x4023, 0x4006, 0x4016, 0x4026, 0x4007,
      0x4017, 0x4027, 0x400A, 0x401A, 0x402A, 0x400E, 0x401E, 0x402E,
  };
  for (const uint16_t op : opcodes) {
    INFO(op);
    auto bus = make_bus();
    put16(bus, 0x100, op);
    put16(bus, 0x102, 0x0009);
    Sh2 cpu(bus);
    cpu.reset();
    cpu.set_r(0, 0x300);
    cpu.set_r(15, 0x1000);
    cpu.step();
    CHECK(cpu.save().interrupt_block == 1);
    CHECK(cpu.fault() == Sh2::Fault::None);
  }
}

TEST_CASE("SH-2 STC and STS select control sources and any destination",
          "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x0102);
  put16(bus, 0x102, 0x0212);
  put16(bus, 0x104, 0x0322);
  put16(bus, 0x106, 0x040A);
  put16(bus, 0x108, 0x051A);
  put16(bus, 0x10A, 0x062A);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  configured.sr = 0xF0;
  configured.gbr = 0x11223344;
  configured.vbr = 0x55667788;
  configured.mach = 0x89ABCDEF;
  configured.macl = 0x10203040;
  configured.pr = 0x50607080;
  cpu.restore(configured);
  run(cpu, 6);
  CHECK(cpu.r(1) == 0xF0);
  CHECK(cpu.r(2) == 0x11223344);
  CHECK(cpu.r(3) == 0x55667788);
  CHECK(cpu.r(4) == 0x89ABCDEF);
  CHECK(cpu.r(5) == 0x10203040);
  CHECK(cpu.r(6) == 0x50607080);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 interrupt entry waits for a delayed branch to complete",
          "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x452E);
  put16(bus, 0x102, 0xA000);
  put16(bus, 0x104, 0x0009);
  put16(bus, 0x106, 0x0009);
  put32(bus, 0x1100, 0x500);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 2);
  CHECK(cpu.request_interrupt(0x40, 1));
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x106);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x500);
  CHECK(bus.read32(0x7FF8) == 0x106);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 32X external vectors support common-handler SR dispatch",
          "[sh2]")
{
  auto bus = make_bus();
  constexpr std::array<uint8_t, 5> levels{6, 8, 10, 12, 14};
  for (const uint8_t level : levels) {
    const uint8_t vector = 0x40 + level - 6;
    put32(bus, 0x1000 + (uint32_t)vector * 4, 0x500);
  }
  put16(bus, 0x100, 0x0009);
  put16(bus, 0x500, 0x0302);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  configured.vbr = 0x1000;
  configured.sr = 0;

  for (const uint8_t level : levels) {
    CAPTURE(level);
    cpu.restore(configured);
    const uint8_t vector = 0x40 + level - 6;
    REQUIRE(cpu.step() == 1);
    REQUIRE(cpu.request_interrupt(vector, level));
    CHECK(cpu.step() == 9);
    CHECK(cpu.pc() == 0x500);
    CHECK(cpu.sr() == (uint32_t)level << 4);
    CHECK(cpu.step() == 1);
    CHECK(cpu.r(3) == (uint32_t)level << 4);
    CHECK(bus.read32(0x7FF8) == 0x102);
    CHECK(bus.read32(0x7FFC) == 0);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 32X FRT workaround retains TOCR toggles without interrupts",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_write8(cpu, bus, 0xFFFFFE10, 0x01);
  peripheral_write8(cpu, bus, 0xFFFFFE14, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE15, 2);
  peripheral_write8(cpu, bus, 0xFFFFFE11, 0x01);
  peripheral_write8(cpu, bus, 0xFFFFFE17, 0xE2);
  peripheral_write8(cpu, bus, 0xFFFFFE16, 0);

  peripheral_nops(cpu, bus, 160);
  CHECK(cpu.save().frt.ocra == 2);
  CHECK(cpu.save().frt.frc < 2);
  CHECK((cpu.save().frt.ftcsr & 9) == 9);
  CHECK(cpu.save().pending_level == 0);
  peripheral_read8(cpu, bus, 0xFFFFFE17);
  CHECK((uint8_t)cpu.r(2) == 0xE2);
  peripheral_write8(cpu, bus, 0xFFFFFE17, 0xE0);
  peripheral_read8(cpu, bus, 0xFFFFFE17);
  CHECK((uint8_t)cpu.r(2) == 0xE0);
  peripheral_write8(cpu, bus, 0xFFFFFE17, 0xE2);
  peripheral_read8(cpu, bus, 0xFFFFFE17);
  CHECK((uint8_t)cpu.r(2) == 0xE2);
  peripheral_nops(cpu, bus, 160);
  CHECK(cpu.save().frt.frc < 2);
  CHECK(cpu.save().pending_level == 0);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 FRT registers count and report compare events", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_read8(cpu, bus, 0xFFFFFE10);
  CHECK(cpu.r(2) == 1);
  peripheral_read8(cpu, bus, 0xFFFFFE17);
  CHECK((uint8_t)cpu.r(2) == 0xE0);
  peripheral_write8(cpu, bus, 0xFFFFFE14, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE15, 3);
  peripheral_write8(cpu, bus, 0xFFFFFE17, 0xF0);
  peripheral_write8(cpu, bus, 0xFFFFFE14, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE15, 5);
  peripheral_read8(cpu, bus, 0xFFFFFE14);
  CHECK(cpu.r(2) == 0);
  peripheral_read8(cpu, bus, 0xFFFFFE15);
  CHECK(cpu.r(2) == 5);
  peripheral_write8(cpu, bus, 0xFFFFFE17, 0xE0);
  peripheral_write8(cpu, bus, 0xFFFFFE10, 0x0F);
  peripheral_write8(cpu, bus, 0xFFFFFE12, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE13, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE16, 0);

  SECTION("32-cycle prescaler")
  {
    peripheral_write8(cpu, bus, 0xFFFFFE16, 1);
    CHECK(peripheral_nops(cpu, bus, 30) == 30);
    peripheral_read8(cpu, bus, 0xFFFFFE12);
    CHECK(cpu.r(2) == 0);
    peripheral_read8(cpu, bus, 0xFFFFFE13);
    CHECK(cpu.r(2) == 0);
    peripheral_nops(cpu, bus, 1);
    peripheral_read8(cpu, bus, 0xFFFFFE12);
    CHECK(cpu.r(2) == 0);
    peripheral_read8(cpu, bus, 0xFFFFFE13);
    CHECK(cpu.r(2) == 1);
  }
  SECTION("compare A and B set independent flags")
  {
    peripheral_nops(cpu, bus, 24);
    peripheral_read8(cpu, bus, 0xFFFFFE12);
    CHECK(cpu.r(2) == 0);
    peripheral_read8(cpu, bus, 0xFFFFFE13);
    CHECK(cpu.r(2) == 3);
    peripheral_read8(cpu, bus, 0xFFFFFE11);
    CHECK((cpu.r(2) & 8) != 0);
    peripheral_write8(cpu, bus, 0xFFFFFE16, 0);
    peripheral_nops(cpu, bus, 40);
    peripheral_read8(cpu, bus, 0xFFFFFE11);
    CHECK((cpu.r(2) & 0x0C) == 0x0C);
  }
  SECTION("compare A can clear the counter")
  {
    peripheral_write8(cpu, bus, 0xFFFFFE11, 1);
    peripheral_write8(cpu, bus, 0xFFFFFE16, 0);
    peripheral_nops(cpu, bus, 24);
    peripheral_read8(cpu, bus, 0xFFFFFE12);
    CHECK(cpu.r(2) == 0);
    peripheral_read8(cpu, bus, 0xFFFFFE13);
    CHECK(cpu.r(2) == 0);
    peripheral_read8(cpu, bus, 0xFFFFFE11);
    CHECK((cpu.r(2) & 8) != 0);
  }
  SECTION("overflow flags require a read before software clear")
  {
    peripheral_write8(cpu, bus, 0xFFFFFE12, 0xFF);
    peripheral_write8(cpu, bus, 0xFFFFFE13, 0xFF);
    peripheral_write8(cpu, bus, 0xFFFFFE16, 0);
    peripheral_nops(cpu, bus, 8);
    peripheral_read8(cpu, bus, 0xFFFFFE11);
    CHECK((cpu.r(2) & 2) != 0);
    peripheral_write8(cpu, bus, 0xFFFFFE11, 0);
    peripheral_read8(cpu, bus, 0xFFFFFE11);
    CHECK((cpu.r(2) & 2) == 0);
  }
  SECTION("external clock mode does not use CPU cycles")
  {
    peripheral_write8(cpu, bus, 0xFFFFFE16, 3);
    peripheral_nops(cpu, bus, 1024);
    peripheral_read8(cpu, bus, 0xFFFFFE12);
    CHECK(cpu.r(2) == 0);
    peripheral_read8(cpu, bus, 0xFFFFFE13);
    CHECK(cpu.r(2) == 0);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 DIVU executes signed division with deterministic timing",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();

  SECTION("32-bit division returns quotient and remainder")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF00, 7);
    peripheral_write32(cpu, bus, 0xFFFFFF04, 100);
    peripheral_nops(cpu, bus, 38);
    CHECK(peripheral_read32(cpu, bus, 0xFFFFFF04) == 1);
    CHECK(cpu.r(3) == 14);
    peripheral_read32(cpu, bus, 0xFFFFFF10);
    CHECK(cpu.r(3) == 2);
  }
  SECTION("negative division preserves signed results")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF00, 7);
    peripheral_write32(cpu, bus, 0xFFFFFF04, (uint32_t)-100);
    peripheral_nops(cpu, bus, 38);
    peripheral_read32(cpu, bus, 0xFFFFFF04);
    CHECK(cpu.r(3) == (uint32_t)-14);
    peripheral_read32(cpu, bus, 0xFFFFFF10);
    CHECK(cpu.r(3) == (uint32_t)-2);
  }
  SECTION("64-bit division uses DVDNTH and DVDNTL")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF00, 7);
    peripheral_write32(cpu, bus, 0xFFFFFF10, 0);
    peripheral_write32(cpu, bus, 0xFFFFFF14, 100);
    peripheral_nops(cpu, bus, 38);
    peripheral_read32(cpu, bus, 0xFFFFFF14);
    CHECK(cpu.r(3) == 14);
    peripheral_read32(cpu, bus, 0xFFFFFF10);
    CHECK(cpu.r(3) == 2);
  }
  SECTION("access during operation stalls until completion")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF00, 7);
    peripheral_write32(cpu, bus, 0xFFFFFF04, 100);
    peripheral_nops(cpu, bus, 1);
    CHECK(peripheral_read32(cpu, bus, 0xFFFFFF04) == 38);
    CHECK(cpu.r(3) == 14);
  }
  SECTION("divide by zero completes in six cycles and saturates")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF00, 0);
    peripheral_write32(cpu, bus, 0xFFFFFF04, 100);
    peripheral_nops(cpu, bus, 4);
    CHECK(peripheral_read32(cpu, bus, 0xFFFFFF08) == 1);
    CHECK(cpu.r(3) == 1);
    peripheral_read32(cpu, bus, 0xFFFFFF04);
    CHECK(cpu.r(3) == 0x7FFFFFFF);
    peripheral_read32(cpu, bus, 0xFFFFFF14);
    CHECK(cpu.r(3) == 0x7FFFFFFF);
  }
  SECTION("negative overflow uses the minimum quotient")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF00, 0);
    peripheral_write32(cpu, bus, 0xFFFFFF04, (uint32_t)-100);
    peripheral_nops(cpu, bus, 5);
    peripheral_read32(cpu, bus, 0xFFFFFF04);
    CHECK(cpu.r(3) == 0x80000000);
  }
  SECTION("overflow interrupt controls and vector are readable")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF0C, 0x40);
    peripheral_write32(cpu, bus, 0xFFFFFF08, 2);
    peripheral_write32(cpu, bus, 0xFFFFFF00, 0);
    peripheral_write32(cpu, bus, 0xFFFFFF04, 100);
    peripheral_nops(cpu, bus, 5);
    peripheral_read32(cpu, bus, 0xFFFFFF08);
    CHECK(cpu.r(3) == 3);
    peripheral_read32(cpu, bus, 0xFFFFFF0C);
    CHECK(cpu.r(3) == 0x40);
    peripheral_write32(cpu, bus, 0xFFFFFF08, 0);
    peripheral_read32(cpu, bus, 0xFFFFFF08);
    CHECK(cpu.r(3) == 0);
  }
  SECTION("signed quotient overflow saturates positive")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF00, (uint32_t)-1);
    peripheral_write32(cpu, bus, 0xFFFFFF04, 0x80000000);
    peripheral_nops(cpu, bus, 5);
    peripheral_read32(cpu, bus, 0xFFFFFF04);
    CHECK(cpu.r(3) == 0x7FFFFFFF);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 INTC priority and vector registers retain valid bits", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_read16(cpu, bus, 0xFFFFFEE2);
  CHECK(cpu.r(3) == 0);
  peripheral_read16(cpu, bus, 0xFFFFFE60);
  CHECK(cpu.r(3) == 0);
  peripheral_write16(cpu, bus, 0xFFFFFEE2, 0xA000);
  peripheral_read16(cpu, bus, 0xFFFFFEE2);
  CHECK((uint16_t)cpu.r(3) == 0xA000);
  peripheral_write16(cpu, bus, 0xFFFFFE60, 0x0800);
  peripheral_read16(cpu, bus, 0xFFFFFE60);
  CHECK(cpu.r(3) == 0x0800);
  peripheral_write16(cpu, bus, 0xFFFFFE66, 0x2242);
  peripheral_read16(cpu, bus, 0xFFFFFE66);
  CHECK(cpu.r(3) == 0x2242);
  peripheral_write16(cpu, bus, 0xFFFFFE68, 0x4300);
  peripheral_read16(cpu, bus, 0xFFFFFE68);
  CHECK(cpu.r(3) == 0x4300);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 INTC dispatches a pending DIVU overflow after unmasking",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0);
  put16(bus, cpu.pc(), 0x452E);
  CHECK(cpu.step() == 1);
  peripheral_write32(cpu, bus, 0xFFFFFF0C, 0x40);
  peripheral_write32(cpu, bus, 0xFFFFFF08, 2);
  peripheral_write32(cpu, bus, 0xFFFFFF00, 0);
  peripheral_write32(cpu, bus, 0xFFFFFF04, 100);
  peripheral_nops(cpu, bus, 5);
  const auto pc = cpu.pc();
  peripheral_nops(cpu, bus, 1);
  CHECK(cpu.pc() == pc + 2);
  peripheral_write16(cpu, bus, 0xFFFFFEE2, 0x4000);
  put32(bus, 0x1100, 0x300);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x300);
  CHECK(cpu.sr() == 0x40);
  peripheral_write32(cpu, bus, 0xFFFFFF08, 0);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 INTC equal priorities follow default source order", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x0009);
  put32(bus, 0x1140, 0x500);
  put32(bus, 0x1180, 0x600);
  put32(bus, 0x1184, 0x610);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  configured.vbr = 0x1000;
  configured.sr = 0;
  configured.intc.ipra = 0x5500;
  configured.divu.dvcr = 3;
  configured.divu.vcrdiv = 0x50;
  configured.dmac.channels[0].chcr = 6;
  configured.dmac.channels[0].vcr = 0x60;
  configured.dmac.channels[1].chcr = 6;
  configured.dmac.channels[1].vcr = 0x61;
  uint8_t expected_vector = 0x50;
  uint32_t expected_handler = 0x500;

  SECTION("DIVU precedes both DMAC channels")
  {
  }
  SECTION("DMAC0 precedes DMAC1")
  {
    configured.divu.dvcr = 0;
    expected_vector = 0x60;
    expected_handler = 0x600;
  }

  cpu.restore(configured);
  CHECK(cpu.step() == 1);
  REQUIRE(cpu.save().pending_vector == expected_vector);
  CHECK(cpu.save().pending_level == 5);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == expected_handler);
  CHECK(cpu.sr() == 0x50);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 INTC dispatches FRT compare interrupts through VCRC", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0);
  put32(bus, 0x1108, 0x400);
  put16(bus, cpu.pc(), 0x452E);
  CHECK(cpu.step() == 1);
  peripheral_write16(cpu, bus, 0xFFFFFE60, 0x0500);
  peripheral_write16(cpu, bus, 0xFFFFFE66, 0x0042);
  peripheral_write8(cpu, bus, 0xFFFFFE16, 3);
  peripheral_write8(cpu, bus, 0xFFFFFE14, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE15, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE10, 0x08);
  peripheral_write8(cpu, bus, 0xFFFFFE12, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE13, 0);
  peripheral_write8(cpu, bus, 0xFFFFFE16, 0);
  uint32_t entry_cycles = 0;
  for (size_t i = 0; i < 16 && cpu.pc() != 0x400; i++) {
    put16(bus, cpu.pc(), 0x0009);
    entry_cycles = cpu.step();
  }
  CHECK(entry_cycles == 9);
  CHECK(cpu.pc() == 0x400);
  CHECK(cpu.sr() == 0x50);
  peripheral_read8(cpu, bus, 0xFFFFFE11);
  CHECK((cpu.r(2) & 8) != 0);
  peripheral_write8(cpu, bus, 0xFFFFFE11, 0);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 INTC dispatches FRT overflow interrupts through VCRD", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0);
  put32(bus, 0x110C, 0x500);
  put16(bus, cpu.pc(), 0x452E);
  CHECK(cpu.step() == 1);
  peripheral_write16(cpu, bus, 0xFFFFFE60, 0x0600);
  peripheral_write16(cpu, bus, 0xFFFFFE68, 0x4300);
  peripheral_write8(cpu, bus, 0xFFFFFE10, 0x02);
  peripheral_write8(cpu, bus, 0xFFFFFE12, 0xFF);
  peripheral_write8(cpu, bus, 0xFFFFFE13, 0xFF);
  peripheral_write8(cpu, bus, 0xFFFFFE16, 0);
  for (size_t i = 0; i < 16 && cpu.pc() != 0x500; i++) {
    put16(bus, cpu.pc(), 0x0009);
    (void)cpu.step();
  }
  CHECK(cpu.pc() == 0x500);
  CHECK(cpu.sr() == 0x60);
  peripheral_read8(cpu, bus, 0xFFFFFE11);
  CHECK((cpu.r(2) & 2) != 0);
  peripheral_write8(cpu, bus, 0xFFFFFE11, 0);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 DMAC transfers longwords and reports completion", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  put32(bus, 0x204, 0x55667788);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0);
  put16(bus, cpu.pc(), 0x452E);
  CHECK(cpu.step() == 1);
  peripheral_write32(cpu, bus, 0xFFFFFFA0, 0x40);
  peripheral_write32(cpu, bus, 0xFFFFFF80, 0x200);
  peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
  peripheral_write32(cpu, bus, 0xFFFFFF88, 2);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
  put32(bus, 0x1100, 0x300);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5A05);
  peripheral_nops(cpu, bus, 3);
  CHECK(bus.read32(0x400) == 0x11223344);
  CHECK(bus.read32(0x404) == 0x55667788);
  peripheral_read32(cpu, bus, 0xFFFFFF80);
  CHECK(cpu.r(3) == 0x208);
  peripheral_read32(cpu, bus, 0xFFFFFF84);
  CHECK(cpu.r(3) == 0x408);
  peripheral_read32(cpu, bus, 0xFFFFFF88);
  CHECK(cpu.r(3) == 0);
  peripheral_write16(cpu, bus, 0xFFFFFEE2, 0x0400);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x300);
  CHECK(cpu.sr() == 0x40);
  peripheral_read32(cpu, bus, 0xFFFFFF8C);
  CHECK((cpu.r(3) & 2) != 0);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5A04);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 DMAC supports decrementing byte addresses", "[sh2]")
{
  auto bus = make_bus();
  bus.memory[0x200] = 0x10;
  bus.memory[0x201] = 0x20;
  bus.memory[0x202] = 0x30;
  bus.memory[0x203] = 0x40;
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_write32(cpu, bus, 0xFFFFFF80, 0x203);
  peripheral_write32(cpu, bus, 0xFFFFFF84, 0x403);
  peripheral_write32(cpu, bus, 0xFFFFFF88, 4);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0xA201);
  peripheral_nops(cpu, bus, 7);
  CHECK(bus.memory[0x400] == 0x10);
  CHECK(bus.memory[0x401] == 0x20);
  CHECK(bus.memory[0x402] == 0x30);
  CHECK(bus.memory[0x403] == 0x40);
  peripheral_read32(cpu, bus, 0xFFFFFF80);
  CHECK(cpu.r(3) == 0x1FF);
  peripheral_read32(cpu, bus, 0xFFFFFF84);
  CHECK(cpu.r(3) == 0x3FF);
  peripheral_read32(cpu, bus, 0xFFFFFF8C);
  CHECK((cpu.r(3) & 2) != 0);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 DMAC channel 1 transfers 16-byte units", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x300, 0x01234567);
  put32(bus, 0x304, 0x89ABCDEF);
  put32(bus, 0x308, 0x10203040);
  put32(bus, 0x30C, 0x50607080);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0);
  put16(bus, cpu.pc(), 0x452E);
  CHECK(cpu.step() == 1);
  peripheral_write32(cpu, bus, 0xFFFFFFA8, 0x41);
  peripheral_write32(cpu, bus, 0xFFFFFF90, 0x300);
  peripheral_write32(cpu, bus, 0xFFFFFF94, 0x500);
  peripheral_write32(cpu, bus, 0xFFFFFF98, 4);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
  put32(bus, 0x1104, 0x400);
  peripheral_write32(cpu, bus, 0xFFFFFF9C, 0x5E05);
  peripheral_nops(cpu, bus, 7);
  CHECK(bus.read32(0x500) == 0x01234567);
  CHECK(bus.read32(0x504) == 0x89ABCDEF);
  CHECK(bus.read32(0x508) == 0x10203040);
  CHECK(bus.read32(0x50C) == 0x50607080);
  peripheral_read32(cpu, bus, 0xFFFFFF90);
  CHECK(cpu.r(3) == 0x310);
  peripheral_read32(cpu, bus, 0xFFFFFF94);
  CHECK(cpu.r(3) == 0x510);
  peripheral_write16(cpu, bus, 0xFFFFFEE2, 0x0400);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x400);
  CHECK(cpu.sr() == 0x40);
  peripheral_read32(cpu, bus, 0xFFFFFF9C);
  CHECK((cpu.r(3) & 2) != 0);
  peripheral_write32(cpu, bus, 0xFFFFFF9C, 0x5E04);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 final 16-byte DMA blocks read four source longwords", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x300, 0x01234567);
  put32(bus, 0x304, 0x89ABCDEF);
  put32(bus, 0x308, 0x10203040);
  put32(bus, 0x30C, 0x50607080);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  auto &channel = configured.dmac.channels[0];
  channel.sar = 0x300;
  channel.dar = 0x500;
  channel.tcr = 2;
  channel.chcr = 0x5E05;
  configured.dmac.dmaor = 1;
  cpu.restore(configured);
  for (uint32_t address = 0x100; address <= 0x120; address += 2)
    put16(bus, address, 0x0009);
  cpu.invalidate_fetch();
  bus.read32_addresses.clear();

  run(cpu, 8);

  CHECK(bus.read32(0x500) == 0x01234567);
  CHECK(bus.read32(0x504) == 0x89ABCDEF);
  CHECK(bus.read32(0x508) == 0);
  CHECK(bus.read32(0x50C) == 0);
  const auto &completed = cpu.save().dmac.channels[0];
  CHECK(completed.sar == 0x310);
  CHECK(completed.dar == 0x508);
  CHECK(completed.tcr == 0);
  CHECK((completed.chcr & 2) != 0);
  std::array<uint32_t, 4> source_reads{};
  for (const uint32_t address : bus.read32_addresses) {
    if (address >= 0x300 && address < 0x310)
      source_reads[(address - 0x300) / 4]++;
  }
  CHECK(source_reads[0] == 1);
  CHECK(source_reads[1] == 1);
  CHECK(source_reads[2] == 1);
  CHECK(source_reads[3] == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 DMAC fixed priority completes channel 0 before channel 1",
          "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  put32(bus, 0x300, 0x55667788);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0);
  put32(bus, 0x1100, 0x300);
  put32(bus, 0x1104, 0x400);
  put16(bus, cpu.pc(), 0x452E);
  CHECK(cpu.step() == 1);
  peripheral_write16(cpu, bus, 0xFFFFFEE2, 0x0400);
  peripheral_write32(cpu, bus, 0xFFFFFFA0, 0x40);
  peripheral_write32(cpu, bus, 0xFFFFFFA8, 0x41);
  peripheral_write32(cpu, bus, 0xFFFFFF80, 0x200);
  peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
  peripheral_write32(cpu, bus, 0xFFFFFF88, 1);
  peripheral_write32(cpu, bus, 0xFFFFFF90, 0x300);
  peripheral_write32(cpu, bus, 0xFFFFFF94, 0x500);
  peripheral_write32(cpu, bus, 0xFFFFFF98, 1);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5A05);
  peripheral_write32(cpu, bus, 0xFFFFFF9C, 0x5A05);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
  uint32_t entry_cycles = 0;
  for (size_t i = 0; i < 4 && cpu.pc() != 0x300; i++) {
    put16(bus, cpu.pc(), 0x0009);
    entry_cycles = cpu.step();
  }
  CHECK((cpu.save().dmac.channels[0].chcr & 6) == 6);
  CHECK(cpu.pc() == 0x300);
  peripheral_read32(cpu, bus, 0xFFFFFF8C);
  CHECK((cpu.r(3) & 2) != 0);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5A04);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  CHECK((cpu.save().dmac.channels[1].chcr & 6) == 6);
  for (size_t i = 0; i < 16 && cpu.pc() != 0x400; i++) {
    put16(bus, cpu.pc(), 0x0009);
    entry_cycles = cpu.step();
  }
  CHECK(entry_cycles == 9);
  CHECK(cpu.pc() == 0x400);
  CHECK(bus.read32(0x400) == 0x11223344);
  CHECK(bus.read32(0x500) == 0x55667788);
  peripheral_read32(cpu, bus, 0xFFFFFF9C);
  CHECK((cpu.r(3) & 2) != 0);
  peripheral_write32(cpu, bus, 0xFFFFFF9C, 0x5A04);
  CHECK(cpu.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 burst DMAC arbitrates external CPU accesses", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  put32(bus, 0x300, 0x55667788);
  for (uint32_t address = 0x100; address < 0x110; address += 2)
    put16(bus, address, 0x0009);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  auto &channel = configured.dmac.channels[0];
  channel.sar = 0x200;
  channel.dar = 0x400;
  channel.tcr = 1;
  channel.chcr = 0x5A15;
  channel.unit_cycles = 0;
  channel.active = true;
  configured.dmac.dmaor = 1;

  SECTION("uncached instruction fetch waits for burst completion")
  {
    cpu.restore(configured);
    cpu.invalidate_fetch();
    bus.bus_events.clear();

    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x100);
    CHECK(bus.memory[0x400] == 0x11);
    CHECK(bus.memory[0x403] == 0x44);
    REQUIRE(bus.bus_events.size() == 2);
    CHECK(bus.bus_events[0].address == 0x200);
    CHECK(bus.bus_events[1].address == 0x400);

    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x102);
  }

  SECTION("cached instruction with an external operand waits")
  {
    put16(bus, 0x100, 0x6312);
    configured.cache.ccr = 1;
    auto &entry = configured.cache.entries[0][16];
    entry.valid = true;
    for (size_t offset = 0; offset < entry.data.size(); offset += 2) {
      const uint16_t op = offset == 0 ? 0x6312 : 0x0009;
      entry.data[offset] = op >> 8;
      entry.data[offset + 1] = op & 0xFF;
    }
    cpu.restore(configured);
    cpu.set_r(1, 0x300);
    cpu.invalidate_fetch();
    bus.bus_events.clear();

    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x100);
    CHECK(cpu.r(3) == 0);
    REQUIRE(bus.bus_events.size() == 2);
    CHECK(bus.bus_events[0].address == 0x200);
    CHECK(bus.bus_events[1].address == 0x400);

    CHECK(cpu.step() == 5);
    CHECK(cpu.pc() == 0x102);
    CHECK(cpu.r(3) == 0x55667788);
  }

  SECTION("cached instruction executes in parallel with burst DMA")
  {
    configured.cache.ccr = 1;
    auto &entry = configured.cache.entries[0][16];
    entry.valid = true;
    for (size_t offset = 0; offset < entry.data.size(); offset += 2) {
      entry.data[offset] = 0;
      entry.data[offset + 1] = 9;
    }
    cpu.restore(configured);
    cpu.invalidate_fetch();
    bus.bus_events.clear();

    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x102);
    CHECK(bus.memory[0x400] == 0x11);
    CHECK(bus.memory[0x403] == 0x44);
    REQUIRE(bus.bus_events.size() == 2);
    CHECK(bus.bus_events[0].address == 0x200);
    CHECK(bus.bus_events[1].address == 0x400);
  }
}


TEST_CASE("SH-2 cycle-steal DMAC alternates external bus access", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  put32(bus, 0x204, 0x55667788);
  for (uint32_t address = 0x100; address < 0x110; address += 2)
    put16(bus, address, 0x0009);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  auto &channel = configured.dmac.channels[0];
  channel.sar = 0x200;
  channel.dar = 0x400;
  channel.tcr = 2;
  channel.chcr = 0x5A05;
  channel.unit_cycles = 1;
  channel.active = true;
  configured.dmac.dmaor = 1;

  SECTION("uncached CPU accesses alternate with transfer units")
  {
    for (uint32_t address = 0x100; address < 0x110; address += 2)
      put16(bus, address, 0x2122);
    cpu.restore(configured);
    cpu.set_r(1, 0x500);
    cpu.set_r(2, 0xAABBCCDD);
    cpu.invalidate_fetch();
    bus.bus_events.clear();

    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x100);
    CHECK(bus.memory[0x400] == 0x11);
    CHECK(bus.memory[0x404] == 0);
    REQUIRE(bus.bus_events.size() == 2);
    CHECK(bus.bus_events[0].address == 0x200);
    CHECK(bus.bus_events[1].address == 0x400);

    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x102);
    CHECK(bus.memory[0x404] == 0);
    REQUIRE(bus.bus_events.size() == 5);
    CHECK(bus.bus_events[2].address == 0x100);
    CHECK(bus.bus_events[3].address == 0x104);
    CHECK(bus.bus_events[4].address == 0x500);
    CHECK(bus.bus_events[4].write);

    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x102);
    CHECK(bus.memory[0x404] == 0x55);
    CHECK(bus.memory[0x407] == 0x88);
    REQUIRE(bus.bus_events.size() == 7);
    CHECK(bus.bus_events[5].address == 0x204);
    CHECK(bus.bus_events[6].address == 0x404);
  }

  SECTION("cached instructions proceed during either bus owner slot")
  {
    configured.cache.ccr = 1;
    auto &entry = configured.cache.entries[0][16];
    entry.valid = true;
    for (size_t offset = 0; offset < entry.data.size(); offset += 2) {
      entry.data[offset] = 0;
      entry.data[offset + 1] = 9;
    }
    cpu.restore(configured);
    cpu.invalidate_fetch();
    bus.bus_events.clear();

    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x102);
    CHECK(bus.memory[0x400] == 0x11);
    CHECK(bus.memory[0x404] == 0);
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x104);
    CHECK(bus.memory[0x404] == 0);
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x106);
    CHECK(bus.memory[0x404] == 0x55);
    CHECK(bus.memory[0x407] == 0x88);
    REQUIRE(bus.bus_events.size() == 4);
    CHECK(bus.bus_events[0].address == 0x200);
    CHECK(bus.bus_events[1].address == 0x400);
    CHECK(bus.bus_events[2].address == 0x204);
    CHECK(bus.bus_events[3].address == 0x404);
  }
}


TEST_CASE("SH-2 BSC registers honor masks and longword write keys", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  const auto read16 = [&](uint32_t address) {
    peripheral_read16(cpu, bus, address);
    return (uint16_t)cpu.r(3);
  };
  const auto read32 = [&](uint32_t address) {
    peripheral_read32(cpu, bus, address);
    return cpu.r(3);
  };

  CHECK(read16(0xFFFFFFE2) == 0x03F0);
  CHECK(read16(0xFFFFFFE6) == 0x00FC);
  CHECK(read16(0xFFFFFFEA) == 0xAAFF);
  CHECK(read16(0xFFFFFFEE) == 0);
  CHECK(read16(0xFFFFFFF2) == 0);
  CHECK(read16(0xFFFFFFF6) == 0);
  CHECK(read16(0xFFFFFFFA) == 0);

  peripheral_write16(cpu, bus, 0xFFFFFFE2, 0xFFFF);
  CHECK(read16(0xFFFFFFE2) == 0x1FF7);
  peripheral_write16(cpu, bus, 0xFFFFFFEE, 0xFFFF);
  CHECK(read16(0xFFFFFFEE) == 0xFEFC);

  peripheral_write32(cpu, bus, 0xFFFFFFE0, 0x12340001);
  CHECK(read16(0xFFFFFFE2) == 0x1FF7);
  peripheral_write32(cpu, bus, 0xFFFFFFE0, 0xA55A0001);
  CHECK(read32(0xFFFFFFE0) == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 BSC refresh timer preserves requests across CMF clear", "[sh2]")
{
  Sh2Bsc bsc;
  bsc.reset();
  bsc.advance(100);
  CHECK(bsc.read16(0xFFFFFFF6) == 0);

  bsc.write16(0xFFFFFFFA, 2);
  bsc.write16(0xFFFFFFF2, 0x08);
  bsc.advance(3);
  CHECK(bsc.read16(0xFFFFFFF6) == 0);
  bsc.advance(1);
  CHECK(bsc.read16(0xFFFFFFF6) == 1);
  bsc.advance(3);
  const auto saved = bsc.save();
  Sh2Bsc restored;
  restored.restore(saved);
  bsc.advance(1);
  restored.advance(1);
  CHECK(bsc.read16(0xFFFFFFF6) == 0);
  CHECK(restored.read16(0xFFFFFFF6) == 0);
  CHECK(bsc.read16(0xFFFFFFF2) == 0x88);
  CHECK(restored.read16(0xFFFFFFF2) == 0x88);
  CHECK_FALSE(bsc.refresh_pending());

  bsc.write16(0xFFFFFFF2, 0x08);
  CHECK(bsc.read16(0xFFFFFFF2) == 0x08);
  bsc.write16(0xFFFFFFEE, 0x08);
  bsc.write16(0xFFFFFFFA, 1);
  bsc.write16(0xFFFFFFF6, 0);
  bsc.write16(0xFFFFFFF2, 0x48);
  bsc.advance(4);
  CHECK(bsc.refresh_pending());
  CHECK(bsc.compare_interrupt_pending());
  CHECK(bsc.read16(0xFFFFFFF2) == 0xC8);
  bsc.write16(0xFFFFFFF2, 0x48);
  CHECK_FALSE(bsc.compare_interrupt_pending());
  CHECK(bsc.refresh_pending());
  CHECK(bsc.take_refresh_request());
  CHECK_FALSE(bsc.take_refresh_request());

  bsc.write16(0xFFFFFFEE, 0x0C);
  bsc.write16(0xFFFFFFF2, 0x08);
  bsc.write16(0xFFFFFFF6, 0);
  bsc.advance(4);
  CHECK_FALSE(bsc.refresh_pending());
  CHECK(Sh2Bsc::valid_saved_state(bsc.save()));
}

TEST_CASE("SH-2 BSC self-refresh excludes configured dynamic areas", "[sh2]")
{
  Sh2Bsc bsc;
  bsc.reset();
  bsc.write16(0xFFFFFFEE, 0x0C);
  bsc.write16(0xFFFFFFE2, 1);
  CHECK(bsc.self_refresh_active());
  CHECK(bsc.self_refresh_blocks(0x06000000));
  CHECK(bsc.self_refresh_blocks(0x26000000));
  CHECK_FALSE(bsc.self_refresh_blocks(0x04000000));
  CHECK_FALSE(bsc.self_refresh_blocks(0x02000000));

  const auto saved = bsc.save();
  Sh2Bsc restored;
  restored.restore(saved);
  CHECK(restored.self_refresh_active());
  CHECK(restored.self_refresh_blocks(0x06000000));
  restored.write16(0xFFFFFFE2, 4);
  CHECK(restored.self_refresh_blocks(0x04000000));
  CHECK_FALSE(restored.self_refresh_blocks(0x06000000));
  restored.write16(0xFFFFFFE2, 3);
  CHECK(restored.self_refresh_blocks(0x06000000));
  restored.write16(0xFFFFFFE2, 2);
  CHECK_FALSE(restored.self_refresh_blocks(0x06000000));
  restored.write16(0xFFFFFFEE, 0x08);
  CHECK_FALSE(restored.self_refresh_active());
  CHECK_FALSE(restored.self_refresh_blocks(0x06000000));
}

TEST_CASE("SH-2 BSC self-refresh release enforces memory recovery", "[sh2]")
{
  Sh2Bsc bsc;
  bsc.reset();
  bsc.write16(0xFFFFFFE2, 1);
  bsc.write16(0xFFFFFFEE, 0x0C);
  bsc.write16(0xFFFFFFEE, 0x08);
  CHECK_FALSE(bsc.self_refresh_active());
  CHECK(bsc.self_refresh_release_cycles() == 3);
  CHECK(bsc.self_refresh_blocks(0x06000000));
  bsc.advance(2);
  CHECK(bsc.self_refresh_release_cycles() == 1);
  CHECK(bsc.self_refresh_blocks(0x26000000));

  const auto saved = bsc.save();
  Sh2Bsc restored;
  restored.restore(saved);
  CHECK(Sh2Bsc::valid_saved_state(saved));
  CHECK(restored.self_refresh_release_cycles() == 1);
  restored.advance(1);
  CHECK(restored.self_refresh_release_cycles() == 0);
  CHECK_FALSE(restored.self_refresh_blocks(0x06000000));

  restored.write16(0xFFFFFFEE, 0x080C);
  restored.write16(0xFFFFFFEE, 0x0808);
  CHECK(restored.self_refresh_release_cycles() == 4);
  restored.write16(0xFFFFFFE2, 3);
  restored.write16(0xFFFFFFEE, 0x0C);
  restored.write16(0xFFFFFFEE, 0x08);
  CHECK(restored.self_refresh_release_cycles() == 5);
  restored.advance(4);
  CHECK(restored.self_refresh_blocks(0x06000000));
  restored.advance(1);
  CHECK_FALSE(restored.self_refresh_blocks(0x06000000));
  restored.write16(0xFFFFFFEE, 0x880C);
  restored.write16(0xFFFFFFEE, 0x8808);
  CHECK(restored.self_refresh_release_cycles() == 7);
}

TEST_CASE("SH-2 BSC WCR adjusts ordinary and dynamic memory waits", "[sh2]")
{
  Sh2Bsc bsc;
  bsc.reset();
  CHECK(bsc.access_wait_states(0x00000100, false, 10) == 10);
  CHECK(bsc.access_wait_states(0x02000000, false, 10) == 10);

  bsc.write16(0xFFFFFFEA, 0xAAFC);
  CHECK(bsc.access_wait_states(0x00000100, false, 10) == 4);
  bsc.write16(0xFFFFFFEA, 0xAAFD);
  CHECK(bsc.access_wait_states(0x00000100, false, 10) == 5);
  bsc.write16(0xFFFFFFEA, 0xAAFE);
  CHECK(bsc.access_wait_states(0x00000100, false, 10) == 6);
  bsc.write16(0xFFFFFFEA, 0xAAFF);
  bsc.write16(0xFFFFFFE2, 0x03C0);
  CHECK(bsc.access_wait_states(0x00000100, false, 10) == 7);

  bsc.write16(0xFFFFFFE2, 0x03F5);
  bsc.write16(0xFFFFFFEA, 0xAA3F);
  CHECK(bsc.access_wait_states(0x06000000, false, 12) == 9);
  CHECK(bsc.access_wait_states(0x04000000, false, 12) == 12);
  bsc.write16(0xFFFFFFE2, 0x03F2);
  bsc.write16(0xFFFFFFEA, 0xAA7F);
  CHECK(bsc.access_wait_states(0x06000000, false, 12) == 11);
  bsc.write16(0xFFFFFFEA, 0xAABF);
  CHECK(bsc.access_wait_states(0x06000000, false, 12) == 12);
  bsc.write16(0xFFFFFFEA, 0xAAFF);
  CHECK(bsc.access_wait_states(0x06000000, false, 12) == 12);
  CHECK(bsc.access_wait_states(0xFFFFFE00, false, 12) == 12);
}

TEST_CASE("SH-2 BSC WCR idle adjustments survive save and restore", "[sh2]")
{
  Sh2Bsc bsc;
  bsc.reset();
  bsc.write16(0xFFFFFFEA, 0x00FF);
  bsc.record_access(0x00000100, false);
  CHECK(bsc.access_wait_states(0x00000104, false, 10) == 10);
  CHECK(bsc.access_wait_states(0x02000000, false, 10) == 8);
  CHECK(bsc.access_wait_states(0x00000104, true, 10) == 9);
  bsc.advance(1);
  CHECK(bsc.access_wait_states(0x02000000, false, 10) == 9);
  bsc.advance(1);
  CHECK(bsc.access_wait_states(0x02000000, false, 10) == 10);

  const auto saved = bsc.save();
  Sh2Bsc restored;
  restored.restore(saved);
  CHECK(Sh2Bsc::valid_saved_state(saved));
  CHECK(restored.access_wait_states(0x02000000, false, 10) ==
        bsc.access_wait_states(0x02000000, false, 10));
  restored.record_access(0x00000100, true);
  CHECK(restored.access_wait_states(0x02000000, false, 10) == 10);
  restored.write16(0xFFFFFFEA, 0x01FF);
  restored.record_access(0x00000100, false);
  CHECK(restored.access_wait_states(0x02000000, false, 10) == 9);
  CHECK(restored.access_wait_states(0x00000104, true, 10) == 9);
}

TEST_CASE("SH-2 WCR wait and idle settings change fetch cycles", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  put16(bus, 0x100, 0x0009);
  bus.read_wait = 6;
  CHECK(cpu.step() == 7);

  auto configured = cpu.save();
  configured.pc = 0x100;
  configured.bsc.wcr = 0xAAFC;
  configured.bsc.last_area = 4;
  configured.bsc.last_read = 0;
  configured.bsc.access_gap = 2;
  cpu.restore(configured);
  CHECK(cpu.step() == 1);

  configured = cpu.save();
  configured.pc = 0x02000100;
  configured.bsc.wcr = 0x00FF;
  configured.bsc.last_area = 0;
  configured.bsc.last_read = 1;
  configured.bsc.access_gap = 0;
  cpu.restore(configured);
  CHECK(cpu.step() == 5);
  configured.bsc.access_gap = 1;
  cpu.restore(configured);
  CHECK(cpu.step() == 6);
  configured.bsc.access_gap = 2;
  cpu.restore(configured);
  CHECK(cpu.step() == 7);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 INTC dispatches BSC compare interrupts through VCRWDT", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  put32(bus, 0x1A0, 0x600);
  put32(bus, 0x0A8, 0x700);
  peripheral_write16(cpu, bus, 0xFFFFFEE2, 0x0070);
  peripheral_write16(cpu, bus, 0xFFFFFEE4, 0x2A68);
  peripheral_write16(cpu, bus, 0xFFFFFFFA, 1);
  peripheral_write16(cpu, bus, 0xFFFFFFF2, 0x48);

  const auto masked_pc = cpu.pc();
  peripheral_nops(cpu, bus, 8);
  CHECK(cpu.pc() == masked_pc + 16);
  CHECK((cpu.save().bsc.rtcsr & 0xC0) == 0xC0);
  CHECK(cpu.save().pending_level == 0);

  cpu.set_sr(0x70);
  const auto equal_mask_pc = cpu.pc();
  peripheral_nops(cpu, bus, 2);
  CHECK(cpu.pc() == equal_mask_pc + 4);

  cpu.set_sr(0x60);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  const auto return_pc = cpu.pc();
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x600);
  CHECK(cpu.sr() == 0x70);
  CHECK(bus.read32(0x7FF8) == return_pc);
  CHECK(bus.read32(0x7FFC) == 0x60);

  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == return_pc);
  CHECK(cpu.sr() == 0x60);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x600);

  peripheral_read16(cpu, bus, 0xFFFFFFF2);
  CHECK((uint16_t)cpu.r(3) == 0xC8);
  peripheral_write16(cpu, bus, 0xFFFFFFF2, 0x40);
  CHECK((cpu.save().bsc.rtcsr & 0x80) == 0);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == return_pc);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == return_pc + 2);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 BSC compare interrupt resumes after save and restore", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  put32(bus, 0x140, 0x500);
  peripheral_write16(cpu, bus, 0xFFFFFEE2, 0x0050);
  peripheral_write16(cpu, bus, 0xFFFFFEE4, 0x0050);
  peripheral_write16(cpu, bus, 0xFFFFFFFA, 1);
  peripheral_write16(cpu, bus, 0xFFFFFFF2, 0x48);
  peripheral_nops(cpu, bus, 8);

  const auto saved = cpu.save();
  CHECK(Sh2::valid_saved_state(saved));
  CHECK((saved.bsc.rtcsr & 0xC0) == 0xC0);
  CHECK(saved.pending_level == 0);
  FlatBus restored_bus = bus;
  Sh2 restored(restored_bus);
  restored.restore(saved);
  cpu.set_sr(0);
  restored.set_sr(0);

  for (size_t i = 0; i < 8 && (cpu.pc() != 0x500 || restored.pc() != 0x500);
       i++) {
    put16(bus, cpu.pc(), 0x0009);
    put16(restored_bus, restored.pc(), 0x0009);
    const auto cycles = cpu.step();
    CHECK(restored.step() == cycles);
    CHECK(restored.pc() == cpu.pc());
    CHECK(restored.sr() == cpu.sr());
  }
  CHECK(cpu.pc() == 0x500);
  CHECK(restored.pc() == 0x500);
  CHECK(cpu.sr() == 0x50);
  CHECK(restored.sr() == 0x50);
  CHECK(cpu.fault() == Sh2::Fault::None);
  CHECK(restored.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 cache control supports ways and purge operations", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_read8(cpu, bus, 0xFFFFFE92);
  CHECK(cpu.r(2) == 0);
  peripheral_write8(cpu, bus, 0xFFFFFE92, 0xC3);
  peripheral_read8(cpu, bus, 0xFFFFFE92);
  CHECK((uint8_t)cpu.r(2) == 0xC3);
  peripheral_write32(cpu, bus, 0x60000024, 0);
  peripheral_read32(cpu, bus, 0x60000024);
  CHECK(cpu.r(3) == 0x00000004);
  peripheral_write8(cpu, bus, 0xFFFFFE92, 0x43);
  peripheral_read32(cpu, bus, 0x60000024);
  CHECK(cpu.r(3) == 0);
  peripheral_write32(cpu, bus, 0x60000024, 0);
  peripheral_read32(cpu, bus, 0x60000024);
  CHECK(cpu.r(3) == 0x00000004);
  peripheral_write8(cpu, bus, 0xFFFFFE92, 0x13);
  peripheral_read8(cpu, bus, 0xFFFFFE92);
  CHECK(cpu.r(2) == 3);
  peripheral_read32(cpu, bus, 0x60000024);
  CHECK(cpu.r(3) == 0);
  peripheral_write8(cpu, bus, 0xFFFFFE92, 0xC3);
  peripheral_write32(cpu, bus, 0x60000024, 0);
  peripheral_read32(cpu, bus, 0x60000024);
  CHECK(cpu.r(3) == 0x00000004);
  peripheral_read32(cpu, bus, 0x40000024);
  peripheral_read32(cpu, bus, 0x60000024);
  CHECK(cpu.r(3) == 0);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 external DREQ starts after three cycles", "[sh2]")
{
  auto bus = make_bus();
  bus.memory[0x200] = 0x11;
  bus.memory[0x201] = 0x22;
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  auto &channel = configured.dmac.channels[0];
  channel.sar = 0x200;
  channel.dar = 0x400;
  channel.tcr = 2;
  channel.chcr = 0x5021;
  configured.dmac.dmaor = 1;
  cpu.restore(configured);
  for (uint32_t address = 0x100; address <= 0x110; address += 2)
    put16(bus, address, 0x0009);
  cpu.invalidate_fetch();
  cpu.set_dreq(0, false);
  cpu.set_dreq(0, true);

  CHECK(cpu.step() == 1);
  CHECK(bus.memory[0x400] == 0);
  CHECK(cpu.step() == 1);
  CHECK(bus.memory[0x400] == 0);
  CHECK(cpu.save().dmac.channels[0].tcr == 2);
  CHECK(cpu.step() == 1);
  CHECK(bus.memory[0x400] == 0x11);
  CHECK(bus.memory[0x401] == 0);
  CHECK(cpu.save().dmac.channels[0].tcr == 1);
  CHECK(cpu.step() == 1);
  CHECK(bus.memory[0x401] == 0);
  CHECK(cpu.step() == 1);
  CHECK(bus.memory[0x400] == 0x11);
  CHECK(bus.memory[0x401] == 0x22);
  CHECK(cpu.save().dmac.channels[0].tcr == 0);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 DMAC level DREQ starts only while asserted", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0);
  put16(bus, cpu.pc(), 0x452E);
  CHECK(cpu.step() == 1);
  cpu.set_dreq(0, false);
  peripheral_write32(cpu, bus, 0xFFFFFFA0, 0x40);
  peripheral_write32(cpu, bus, 0xFFFFFF80, 0x200);
  peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
  peripheral_write32(cpu, bus, 0xFFFFFF88, 1);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
  put32(bus, 0x1100, 0x300);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5825);
  peripheral_nops(cpu, bus, 4);
  CHECK(bus.read32(0x400) == 0);
  cpu.set_dreq(0, true);
  peripheral_nops(cpu, bus, 3);
  CHECK(bus.read32(0x400) == 0x11223344);
  peripheral_read32(cpu, bus, 0xFFFFFF88);
  CHECK(cpu.r(3) == 0);
  peripheral_write16(cpu, bus, 0xFFFFFEE2, 0x0400);
  CHECK(cpu.step() == 9);
  CHECK(cpu.pc() == 0x300);
  peripheral_read32(cpu, bus, 0xFFFFFF8C);
  CHECK((cpu.r(3) & 2) != 0);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5824);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 DMAC edge DREQ consumes one request per transition", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  put32(bus, 0x204, 0x55667788);
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_write32(cpu, bus, 0xFFFFFF80, 0x200);
  peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
  peripheral_write32(cpu, bus, 0xFFFFFF88, 2);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5865);
  cpu.set_dreq(0, true);
  peripheral_nops(cpu, bus, 3);
  CHECK(bus.read32(0x400) == 0x11223344);
  CHECK(bus.read32(0x404) == 0);
  peripheral_read32(cpu, bus, 0xFFFFFF88);
  CHECK(cpu.r(3) == 1);
  cpu.set_dreq(0, true);
  peripheral_nops(cpu, bus, 2);
  CHECK(bus.read32(0x404) == 0);
  peripheral_read32(cpu, bus, 0xFFFFFF88);
  CHECK(cpu.r(3) == 1);
  cpu.set_dreq(0, false);
  peripheral_nops(cpu, bus, 1);
  cpu.set_dreq(0, true);
  peripheral_nops(cpu, bus, 3);
  CHECK(bus.read32(0x404) == 0x55667788);
  peripheral_read32(cpu, bus, 0xFFFFFF88);
  CHECK(cpu.r(3) == 0);
  peripheral_read32(cpu, bus, 0xFFFFFF8C);
  CHECK((cpu.r(3) & 2) != 0);
  CHECK(cpu.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 NMI ignores masks and preserves pending state", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x452E);
  put16(bus, 0x102, 0x0009);
  put16(bus, 0x500, 0x002B);
  put16(bus, 0x502, 0x0009);
  put32(bus, 0x102C, 0x500);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  CHECK(cpu.step() == 1);
  CHECK_FALSE(cpu.request_interrupt(0x40, 16));
  cpu.request_nmi();

  const auto pending = cpu.save();
  REQUIRE(Sh2::valid_saved_state(pending));
  CHECK(pending.pending_vector == 11);
  CHECK(pending.pending_level == 16);
  CHECK(pending.interrupt_block == 1);
  Sh2 restored(bus);
  restored.restore(pending);
  CHECK(restored.step() == 1);
  CHECK(restored.pc() == 0x104);
  CHECK(restored.step() == 9);
  CHECK(restored.pc() == 0x500);
  CHECK(restored.sr() == 0xF0);
  CHECK(restored.r(15) == 0x7FF8);
  CHECK(bus.read32(0x7FF8) == 0x104);
  CHECK(bus.read32(0x7FFC) == 0xF0);
  CHECK((restored.save().dmac.dmaor & 2) != 0);
  peripheral_write32(restored, bus, 0xFFFFFFB0, 0);
  CHECK((restored.save().dmac.dmaor & 2) == 0);
  put16(bus, restored.pc(), 0x002B);
  restored.invalidate_fetch();
  CHECK(restored.step() == 4);
  put16(bus, restored.pc(), 0x0009);
  restored.invalidate_fetch();
  CHECK(restored.step() == 1);
  CHECK(restored.pc() == 0x104);
  CHECK(restored.r(15) == 0x8000);
  CHECK(restored.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 CPU address errors use vector 9 without changing SR", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x452E);
  put32(bus, 0x1024, 0x600);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0x30);
  CHECK(cpu.step() == 1);

  SECTION("odd instruction fetch")
  {
    put16(bus, 0x102, 0x442B);
    put16(bus, 0x104, 0x0009);
    cpu.set_r(4, 0x101);
    cpu.invalidate_fetch();
    CHECK(cpu.step() == 2);
    CHECK(cpu.step() == 1);
    CHECK(cpu.pc() == 0x101);
    CHECK(cpu.step() == 8);
    CHECK(bus.read32(0x7FF8) == 0x101);
  }
  SECTION("misaligned word read")
  {
    put16(bus, 0x102, 0x6211);
    cpu.set_r(1, 0x201);
    bus.memory[0x201] = 0x80;
    cpu.invalidate_fetch();
    CHECK(cpu.step() == 9);
    CHECK(cpu.r(2) == 0);
    CHECK(bus.memory[0x201] == 0x80);
    CHECK(bus.read32(0x7FF8) == 0x104);
  }
  SECTION("misaligned longword write")
  {
    put16(bus, 0x102, 0x2216);
    put32(bus, 0x1FC, 0xAABBCCDD);
    cpu.set_r(1, 0x11223344);
    cpu.set_r(2, 0x203);
    cpu.invalidate_fetch();
    CHECK(cpu.step() == 9);
    CHECK(cpu.r(2) == 0x1FF);
    CHECK(bus.read32(0x1FC) == 0xAABBCCDD);
    CHECK(bus.read32(0x7FF8) == 0x104);
  }
  SECTION("byte access to longword-only peripheral space")
  {
    put16(bus, 0x102, 0x6210);
    cpu.set_r(1, 0xFFFFFF00);
    cpu.invalidate_fetch();
    CHECK(cpu.step() == 9);
    CHECK(cpu.r(2) == 0);
    CHECK(bus.read32(0x7FF8) == 0x104);
  }
  SECTION("byte write to longword-only peripheral space")
  {
    put16(bus, 0x102, 0x2100);
    cpu.set_r(1, 0xFFFFFF00);
    cpu.set_r(0, 0xAA);
    cpu.invalidate_fetch();
    CHECK(cpu.step() == 9);
    CHECK(bus.read32(0x7FF8) == 0x104);
  }
  CHECK(cpu.pc() == 0x600);
  CHECK(cpu.sr() == 0x30);
  CHECK(cpu.r(15) == 0x7FF8);
  CHECK(bus.read32(0x7FFC) == 0x30);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 DMA address errors preserve registers and use vector 10",
          "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x452E);
  put32(bus, 0x1028, 0x700);
  put16(bus, 0x200, 0x1234);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  cpu.set_sr(0x30);
  CHECK(cpu.step() == 1);
  peripheral_write32(cpu, bus, 0xFFFFFF80, 0x201);
  peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
  peripheral_write32(cpu, bus, 0xFFFFFF88, 1);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5605);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 8);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x702);
  CHECK(cpu.sr() == 0x30);
  CHECK(bus.read32(0x7FF8) == 0x10C);
  CHECK(bus.read32(0x7FFC) == 0x30);
  CHECK(bus.read16(0x400) == 0);
  peripheral_read32(cpu, bus, 0xFFFFFF80);
  CHECK(cpu.r(3) == 0x201);
  peripheral_read32(cpu, bus, 0xFFFFFF84);
  CHECK(cpu.r(3) == 0x400);
  peripheral_read32(cpu, bus, 0xFFFFFF88);
  CHECK(cpu.r(3) == 1);
  peripheral_read32(cpu, bus, 0xFFFFFFB0);
  CHECK((cpu.r(3) & 4) != 0);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 0);
  CHECK((cpu.save().dmac.dmaor & 6) == 0);
  cpu.invalidate_fetch();
  put16(bus, cpu.pc(), 0x002B);
  CHECK(cpu.step() == 4);
  put16(bus, cpu.pc(), 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x10C);
  CHECK(cpu.r(15) == 0x8000);
  CHECK(cpu.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 single-address DMA transfers only the memory-side address",
          "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  Sh2 cpu(bus);
  cpu.reset();

  SECTION("memory to device")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF80, 0x200);
    peripheral_write32(cpu, bus, 0xFFFFFF84, 0xDEADBEEF);
    peripheral_write32(cpu, bus, 0xFFFFFF88, 1);
    peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
    cpu.set_dreq(0, false);
    peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x1809);
    peripheral_nops(cpu, bus, 2);
    CHECK(bus.device_writes == 1);
    CHECK(bus.device_reads == 0);
    CHECK(bus.device_width == 4);
    CHECK(bus.device_written_value == 0x11223344);
    CHECK(bus.read32(0x400) == 0);
    const auto state = cpu.save().dmac;
    CHECK(state.channels[0].sar == 0x204);
    CHECK(state.channels[0].dar == 0xDEADBEEF);
    CHECK(state.channels[0].tcr == 0);
    REQUIRE(bus.dack_events.size() == 2);
    CHECK(bus.dack_events[0].asserted);
    CHECK_FALSE(bus.dack_events[0].active_high);
    CHECK_FALSE(bus.dack_events[1].asserted);
  }
  SECTION("device to memory")
  {
    bus.device_read_value = 0xAABB;
    peripheral_write32(cpu, bus, 0xFFFFFF80, 0xDEADBEEF);
    peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
    peripheral_write32(cpu, bus, 0xFFFFFF88, 1);
    peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
    cpu.set_dreq(0, false);
    peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x4589);
    peripheral_nops(cpu, bus, 2);
    CHECK(bus.device_reads == 1);
    CHECK(bus.device_writes == 0);
    CHECK(bus.device_width == 2);
    CHECK(bus.read16(0x400) == 0xAABB);
    const auto state = cpu.save().dmac;
    CHECK(state.channels[0].sar == 0xDEADBEEF);
    CHECK(state.channels[0].dar == 0x402);
    CHECK(state.channels[0].tcr == 0);
    REQUIRE(bus.dack_events.size() == 2);
    CHECK(bus.dack_events[0].active_high);
  }
  SECTION("auto-request is not valid in single-address mode")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF80, 0x200);
    peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
    peripheral_write32(cpu, bus, 0xFFFFFF88, 1);
    peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
    peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x1A09);
    peripheral_nops(cpu, bus, 3);
    CHECK(bus.device_writes == 0);
    CHECK(cpu.save().dmac.channels[0].tcr == 1);
    CHECK(bus.dack_events.empty());
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 dual-address DMA drives DACK on the selected cycle", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_write32(cpu, bus, 0xFFFFFF80, 0x200);
  peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
  peripheral_write32(cpu, bus, 0xFFFFFF88, 1);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);

  SECTION("read cycle")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5A05);
  }
  SECTION("write cycle")
  {
    peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5B05);
  }
  peripheral_nops(cpu, bus, 2);
  CHECK(bus.read32(0x400) == 0x11223344);
  REQUIRE(bus.dack_events.size() == 2);
  CHECK(bus.dack_events[0].asserted);
  CHECK_FALSE(bus.dack_events[1].asserted);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 SCI DMA requests clear after each cycle-steal transfer",
          "[sh2]")
{
  auto bus = make_bus();
  bus.memory[0x200] = 0x11;
  bus.memory[0x201] = 0x22;
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_write8(cpu, bus, 0xFFFFFE71, 1);
  peripheral_write32(cpu, bus, 0xFFFFFF80, 0x200);
  peripheral_write32(cpu, bus, 0xFFFFFF84, 0x400);
  peripheral_write32(cpu, bus, 0xFFFFFF88, 2);
  peripheral_write32(cpu, bus, 0xFFFFFFB0, 1);
  peripheral_write32(cpu, bus, 0xFFFFFF8C, 0x5001);
  cpu.set_module_request(0, true);
  peripheral_nops(cpu, bus, 2);
  CHECK(bus.memory[0x400] == 0x11);
  CHECK(bus.memory[0x401] == 0);
  CHECK(cpu.save().dmac.channels[0].tcr == 1);
  CHECK_FALSE(cpu.save().dmac.module_pending[0]);
  peripheral_nops(cpu, bus, 2);
  CHECK(cpu.save().dmac.channels[0].tcr == 1);
  cpu.set_module_request(0, true);
  peripheral_nops(cpu, bus, 2);
  CHECK(bus.memory[0x401] == 0x22);
  CHECK(cpu.save().dmac.channels[0].tcr == 0);
  CHECK((cpu.save().dmac.channels[0].chcr & 2) != 0);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 ICR selects NMI edges and reports the pin level", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x452E);
  put32(bus, 0x102C, 0x500);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  CHECK(cpu.step() == 1);

  SECTION("falling edge")
  {
    peripheral_read16(cpu, bus, 0xFFFFFEE0);
    CHECK((uint16_t)cpu.r(3) == 0x8000);
    cpu.set_nmi_level(false);
    CHECK(cpu.save().pending_level == 16);
    CHECK(cpu.step() == 9);
    CHECK(cpu.pc() == 0x500);
    peripheral_read16(cpu, bus, 0xFFFFFEE0);
    CHECK(cpu.r(3) == 0);
  }
  SECTION("rising edge")
  {
    peripheral_write16(cpu, bus, 0xFFFFFEE0, 0x100);
    cpu.set_nmi_level(false);
    CHECK(cpu.save().pending_level == 0);
    cpu.set_nmi_level(true);
    CHECK(cpu.save().pending_level == 16);
    CHECK(cpu.step() == 9);
    CHECK(cpu.pc() == 0x500);
    peripheral_read16(cpu, bus, 0xFFFFFEE0);
    CHECK((uint16_t)cpu.r(3) == 0x8100);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 IRL pins use auto or external vectors while level asserted",
          "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x452E);
  put32(bus, 0x111C, 0x500);
  put32(bus, 0x1154, 0x600);
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(5, 0x1000);
  CHECK(cpu.step() == 1);

  SECTION("auto vector")
  {
    cpu.set_irl_level(15);
    put16(bus, cpu.pc(), 0x0009);
    CHECK(cpu.step() == 1);
    CHECK(cpu.save().pending_level == 0);
    cpu.set_sr(0);
    put16(bus, cpu.pc(), 0x0009);
    CHECK(cpu.step() == 3);
    CHECK(cpu.step() == 9);
    CHECK(cpu.pc() == 0x500);
    CHECK(cpu.sr() == 0xF0);
  }
  SECTION("external vector")
  {
    peripheral_write16(cpu, bus, 0xFFFFFEE0, 1);
    cpu.set_sr(0);
    cpu.set_irl_level(8, 0x55);
    put16(bus, cpu.pc(), 0x0009);
    CHECK(cpu.step() == 3);
    CHECK(cpu.step() == 9);
    CHECK(cpu.pc() == 0x600);
    CHECK(cpu.sr() == 0x80);
  }
  cpu.set_irl_level(0);
  CHECK(cpu.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 interrupt response reaches the first handler fetch", "[sh2]")
{
  auto bus = make_bus();
  put16(bus, 0x100, 0x0009);
  put16(bus, 0x500, 0x0009);
  put32(bus, 0x102C, 0x500);
  put32(bus, 0x1100, 0x500);
  put32(bus, 0x110C, 0x500);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  configured.vbr = 0x1000;
  configured.sr = 0;
  configured.r[15] = 0x1000;
  cpu.restore(configured);
  uint32_t response = 0;
  uint32_t minimum = 10;

  SECTION("NMI")
  {
    cpu.request_nmi();
  }
  SECTION("peripheral module")
  {
    REQUIRE(cpu.request_interrupt(0x40, 4));
  }
  SECTION("IRL")
  {
    cpu.set_irl_level(8);
    response += cpu.step();
    minimum = 13;
  }

  response += cpu.step();
  CHECK(cpu.pc() == 0x500);
  response += cpu.step();
  CHECK(response == minimum);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 IRL recognition follows synchronization-read latency", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x110C, 0x500);
  Sh2 cpu(bus);
  cpu.reset();
  auto configured = cpu.save();
  configured.vbr = 0x1000;
  configured.sr = 0;

  SECTION("external read delays recognition for four following instructions")
  {
    cpu.restore(configured);
    peripheral_read32(cpu, bus, 0x300);
    cpu.set_irl_level(8);
    for (size_t i = 0; i < 4; i++) {
      put16(bus, cpu.pc(), 0x0009);
      CHECK(cpu.step() == (i == 3 ? 3 : 1));
      CHECK(cpu.pc() != 0x500);
    }
    put16(bus, cpu.pc(), 0x0009);
    CHECK(cpu.step() == 9);
    CHECK(cpu.pc() == 0x500);
    CHECK(cpu.sr() == 0x80);
  }

  SECTION("on-chip read leaves one instruction before recognition")
  {
    cpu.restore(configured);
    peripheral_read32(cpu, bus, 0xFFFFFF80);
    cpu.set_irl_level(8);
    put16(bus, cpu.pc(), 0x0009);
    CHECK(cpu.step() == 3);
    CHECK(cpu.pc() != 0x500);
    put16(bus, cpu.pc(), 0x0009);
    CHECK(cpu.step() == 9);
    CHECK(cpu.pc() == 0x500);
    CHECK(cpu.sr() == 0x80);
  }
  cpu.set_irl_level(0);
}


TEST_CASE("SH-2 cache fills target last and reads and writes through", "[sh2]")
{
  auto bus = make_bus();
  put32(bus, 0x200, 0x11223344);
  put32(bus, 0x204, 0x55667788);
  put32(bus, 0x208, 0x89ABCDEF);
  put32(bus, 0x20C, 0x10203040);
  Sh2 cpu(bus);
  Sh2Cache cache(cpu);
  cache.reset();
  cache.write_ccr(1);
  CHECK(cache.read32(0x204) == 0x55667788);
  REQUIRE(bus.read32_addresses.size() == 4);
  CHECK(bus.read32_addresses[0] == 0x208);
  CHECK(bus.read32_addresses[1] == 0x20C);
  CHECK(bus.read32_addresses[2] == 0x200);
  CHECK(bus.read32_addresses[3] == 0x204);
  CHECK(cache.take_wait_states() == 4);
  const auto filled = cache.save();
  CHECK(filled.entries[3][32].valid);
  CHECK(filled.entries[3][32].data[4] == 0x55);
  bus.write32(0x204, 0xAABBCCDD);
  CHECK(cache.read32(0x204) == 0x55667788);
  CHECK(bus.read32_addresses.size() == 4);
  CHECK(cache.take_wait_states() == 0);
  cache.write32(0x204, 0x11223344);
  CHECK(bus.read32(0x204) == 0x11223344);
  CHECK(cache.read32(0x204) == 0x11223344);
}

TEST_CASE("SH-2 cache replacement follows pseudo-LRU and two-way rules",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  Sh2Cache cache(cpu);
  cache.reset();

  SECTION("four-way order and replacement")
  {
    cache.write_ccr(1);
    cache.read32(0);
    cache.read32(0x400);
    cache.read32(0x800);
    cache.read32(0xC00);
    auto state = cache.save();
    CHECK(state.entries[3][0].tag == 0);
    CHECK(state.entries[2][0].tag == 0x400);
    CHECK(state.entries[1][0].tag == 0x800);
    CHECK(state.entries[0][0].tag == 0xC00);
    cache.read32(0x1000);
    state = cache.save();
    CHECK(state.entries[3][0].tag == 0x1000);
    CHECK(state.entries[2][0].tag == 0x400);
  }
  SECTION("two-way replacement")
  {
    cache.write_ccr(9);
    cache.read32(0);
    cache.read32(0x400);
    cache.read32(0x800);
    const auto state = cache.save();
    CHECK(state.entries[3][0].tag == 0x800);
    CHECK(state.entries[2][0].tag == 0x400);
    CHECK_FALSE(state.entries[0][0].valid);
    CHECK_FALSE(state.entries[1][0].valid);
  }
  SECTION("replacement disable and cache-through access")
  {
    cache.write_ccr(5);
    CHECK(cache.read32(0x200) == 0);
    CHECK(cache.take_wait_states() == 0);
    cache.write_ccr(3);
    CHECK(cache.read32(0x400, true) == 0);
    CHECK(cache.take_wait_states() == 0);
    CHECK(cache.read32(0x20000000) == 0x100);
    CHECK(bus.read32_addresses.size() == 3);
    for (const auto &way : cache.save().entries) {
      for (const auto &entry : way)
        CHECK_FALSE(entry.valid);
    }
  }
}

TEST_CASE("SH-2 cache data and address arrays support direct access", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  Sh2Cache cache(cpu);
  cache.reset();
  cache.write8(0xC0000001, 0xAA);
  cache.write16(0xC0000402, 0xBBCC);
  cache.write32(0xC0000804, 0x11223344);
  CHECK(cache.read8(0xC0000001) == 0xAA);
  CHECK(cache.read16(0xC0000402) == 0xBBCC);
  CHECK(cache.read32(0xC0000804) == 0x11223344);
  CHECK(bus.read32_addresses.empty());
  const auto state = cache.save();
  CHECK(state.entries[0][0].data[1] == 0xAA);
  CHECK(state.entries[1][0].data[2] == 0xBB);
  CHECK(state.entries[1][0].data[3] == 0xCC);
  CHECK(state.entries[2][0].data[4] == 0x11);
  cache.write32(0x60000024, 0xA0);
  CHECK(cache.read32(0x60000024) == 0xA4);
  cache.read32(0x40000024);
  CHECK(cache.read32(0x60000024) == 0xA0);
}

TEST_CASE("SH-2 instruction fetch pays miss cost once per cached line", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_write8(cpu, bus, 0xFFFFFE92, 1);
  put16(bus, cpu.pc(), 0x0009);
  cpu.invalidate_fetch();
  bus.read32_addresses.clear();
  CHECK(cpu.step() == 5);
  REQUIRE(bus.read32_addresses.size() == 4);
  CHECK(bus.read32_addresses[0] == 0x104);
  CHECK(bus.read32_addresses[1] == 0x108);
  CHECK(bus.read32_addresses[2] == 0x10C);
  CHECK(bus.read32_addresses[3] == 0x100);
  CHECK(cpu.step() == 1);
  CHECK(bus.read32_addresses.size() == 4);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 memory accesses split contending instruction fetch slots",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(1, 0x300);
  cpu.set_r(2, 0x400);
  put16(bus, 0x100, 0x2122);
  put16(bus, 0x102, 0x2122);
  put16(bus, 0x104, 0x6312);
  put16(bus, 0x106, 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 2);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 memory instructions order future fetches around MA", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  uint16_t op = 0x6212;
  uint32_t instruction_pc = 0x100;
  bool split = false;

  SECTION("longword load has no split fetch")
  {
  }
  SECTION("word load fetches after its memory read")
  {
    instruction_pc = 0x102;
    split = true;
  }
  SECTION("word store fetches after its memory write")
  {
    op = 0x2122;
    instruction_pc = 0x102;
    split = true;
  }

  put16(bus, 0x100, 0x0009);
  put16(bus, instruction_pc, op);
  for (uint32_t address = 0x104; address <= 0x108; address += 2)
    put16(bus, address, 0x0009);
  put32(bus, 0x300, 0x11223344);
  cpu.set_r(1, 0x300);
  cpu.set_r(2, 0x55667788);
  bus.read_wait = 1;
  if (split)
    REQUIRE(cpu.step() == 2);
  bus.bus_events.clear();

  CHECK(cpu.step() == (split ? (op == 0x2122 ? 4 : 5) : 4));
  REQUIRE(bus.bus_events.size() == 3);
  CHECK(bus.bus_events[0].address == (split ? 0x104 : 0x100));
  CHECK_FALSE(bus.bus_events[0].write);
  CHECK(bus.bus_events[1].address == (split ? 0x300 : 0x104));
  CHECK(bus.bus_events[1].write == (split && op == 0x2122));
  CHECK(bus.bus_events[2].address == (split ? 0x108 : 0x300));
  CHECK(bus.bus_events[split ? 1 : 2].write == (op == 0x2122));
  if (split) {
    CHECK_FALSE(bus.bus_events[2].write);
    CHECK(cpu.step() == 1);
    CHECK(cpu.step() == 1);
    const size_t reads = bus.read32_addresses.size();
    CHECK(cpu.step() == 1);
    CHECK(bus.read32_addresses.size() == reads);
  }
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 post-MA fetch state survives save and restore", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  put16(bus, 0x100, 0x0009);
  put16(bus, 0x102, 0x6212);
  for (uint32_t address = 0x104; address <= 0x108; address += 2)
    put16(bus, address, 0x0009);
  put32(bus, 0x300, 0x11223344);
  cpu.set_r(1, 0x300);
  bus.read_wait = 1;
  REQUIRE(cpu.step() == 2);
  REQUIRE(cpu.step() == 5);

  const auto saved = cpu.save();
  Sh2 restored(bus);
  restored.restore(saved);
  CHECK(cpu.step() == 1);
  CHECK(restored.step() == 1);
  CHECK(cpu.step() == 1);
  CHECK(restored.step() == 1);
  bus.read32_addresses.clear();
  CHECK(cpu.step() == 1);
  CHECK(restored.step() == 1);
  CHECK(restored.pc() == cpu.pc());
  CHECK(bus.read32_addresses.empty());
}

TEST_CASE("SH-2 consecutive memory instructions retain both split fetches",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  put16(bus, 0x100, 0x0009);
  for (uint32_t address = 0x102; address <= 0x10C; address += 2)
    put16(bus, address, 0x6212);
  put16(bus, 0x10E, 0x0009);
  put16(bus, 0x110, 0x0009);
  put32(bus, 0x300, 0x11223344);
  cpu.set_r(1, 0x300);
  bus.read_wait = 1;

  CHECK(cpu.step() == 2);
  CHECK(cpu.step() == 5);
  CHECK(cpu.step() == 2);
  CHECK(cpu.step() == 4);
  CHECK(cpu.step() == 2);
  CHECK(cpu.step() == 4);
  CHECK(cpu.step() == 2);
  CHECK(cpu.step() == 1);
  const size_t reads = bus.read32_addresses.size();
  CHECK(cpu.step() == 1);
  CHECK(bus.read32_addresses.size() == reads);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 cached post-MA fetch fills during the memory instruction",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  REQUIRE(peripheral_write8(cpu, bus, 0xFFFFFE92, 5) == 1);
  for (uint32_t address = 0x102; address <= 0x108; address += 2)
    put16(bus, address, 0x0009);
  put16(bus, 0x10A, 0x6212);
  put16(bus, 0x10C, 0x0009);
  put16(bus, 0x10E, 0x0009);
  put16(bus, 0x110, 0x0009);
  cpu.invalidate_fetch();
  put32(bus, 0x300, 0x11223344);
  cpu.set_r(1, 0x300);
  bus.read_wait = 1;
  CHECK(cpu.step() == 9);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  bus.bus_events.clear();

  CHECK(cpu.step() == 11);
  REQUIRE(bus.bus_events.size() == 5);
  CHECK(bus.bus_events[0].address == 0x300);
  CHECK(bus.bus_events[1].address == 0x114);
  CHECK(bus.bus_events[2].address == 0x118);
  CHECK(bus.bus_events[3].address == 0x11C);
  CHECK(bus.bus_events[4].address == 0x110);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  const size_t reads = bus.read32_addresses.size();
  CHECK(cpu.step() == 1);
  CHECK(bus.read32_addresses.size() == reads);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 cached non-contending IF fills before the memory access",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  REQUIRE(peripheral_write8(cpu, bus, 0xFFFFFE92, 5) == 1);
  for (uint32_t address = 0x102; address <= 0x10A; address += 2)
    put16(bus, address, 0x0009);
  put16(bus, 0x10C, 0x6212);
  put16(bus, 0x10E, 0x0009);
  put16(bus, 0x110, 0x0009);
  cpu.invalidate_fetch();
  put32(bus, 0x300, 0x11223344);
  cpu.set_r(1, 0x300);
  bus.read_wait = 1;
  CHECK(cpu.step() == 9);
  for (int i = 0; i < 4; i++)
    CHECK(cpu.step() == 1);
  bus.bus_events.clear();

  CHECK(cpu.step() == 10);
  REQUIRE(bus.bus_events.size() == 5);
  CHECK(bus.bus_events[0].address == 0x114);
  CHECK(bus.bus_events[1].address == 0x118);
  CHECK(bus.bus_events[2].address == 0x11C);
  CHECK(bus.bus_events[3].address == 0x110);
  CHECK(bus.bus_events[4].address == 0x300);
  CHECK(cpu.step() == 1);
  const size_t reads = bus.read32_addresses.size();
  CHECK(cpu.step() == 1);
  CHECK(bus.read32_addresses.size() == reads);
  CHECK(cpu.r(2) == 0x11223344);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 immediate consumers pay the memory load pipeline penalty",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(1, 0x300);
  cpu.set_r(4, 1);
  cpu.set_r(5, 2);
  put16(bus, 0x100, 0x6212);
  put16(bus, 0x102, 0x6323);
  put16(bus, 0x104, 0x6433);
  put16(bus, 0x106, 0x6212);
  put16(bus, 0x108, 0x6212);
  put16(bus, 0x10A, 0x345C);
  put16(bus, 0x10C, 0x0009);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 2);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 2);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  CHECK(cpu.r(4) == 2);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 multiplier contention resets after an unrelated instruction",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  put16(bus, 0x100, 0x212E);
  put16(bus, 0x102, 0x212F);
  put16(bus, 0x104, 0x0009);
  put16(bus, 0x106, 0x212E);
  put16(bus, 0x108, 0x412F);
  put16(bus, 0x10A, 0x412F);
  put16(bus, 0x10C, 0x212E);
  cpu.set_r(1, 0x300);
  cpu.set_r(2, 0x310);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 4);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 2);
  CHECK(cpu.step() == 4);
  CHECK(cpu.step() == 5);
  CHECK(cpu.save().multiplier != 0);
  CHECK(cpu.pc() == 0x10C);
  CHECK(cpu.step() == 3);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 pipeline dependencies survive save and restore", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(1, 0x300);
  put16(bus, 0x100, 0x6212);
  put16(bus, 0x102, 0x6323);
  CHECK(cpu.step() == 1);
  const auto saved = cpu.save();
  CHECK(saved.load_destination == 1);
  CHECK(saved.load_register == 2);
  Sh2 restored(bus);
  restored.restore(saved);
  CHECK(cpu.step() == 2);
  CHECK(restored.step() == 2);
  CHECK(restored.pc() == cpu.pc());
  CHECK(restored.r(3) == cpu.r(3));
  CHECK(restored.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 control register loads interlock their immediate consumers",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(1, 0x300);
  cpu.set_r(2, 1);
  cpu.set_r(3, 2);
  put32(bus, 0x300, 0);
  put32(bus, 0x304, 0x120);
  put16(bus, 0x100, 0x4107);
  put16(bus, 0x102, 0x332E);
  put16(bus, 0x104, 0x4126);
  put16(bus, 0x106, 0x000B);
  put16(bus, 0x108, 0x0009);
  CHECK(cpu.step() == 3);
  CHECK(cpu.step() == 2);
  CHECK(cpu.r(3) == 3);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 3);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x120);
  CHECK(cpu.fault() == Sh2::Fault::None);
}


TEST_CASE("SH-2 write buffer drains across cached fetches and restore", "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  peripheral_write8(cpu, bus, 0xFFFFFE92, 5);
  put16(bus, 0x102, 0x0009);
  put16(bus, 0x104, 0x2122);
  put16(bus, 0x106, 0x0009);
  put16(bus, 0x108, 0x6312);
  cpu.invalidate_fetch();
  cpu.set_r(1, 0x300);
  cpu.set_r(2, 0x400);
  bus.write_wait = 4;
  CHECK(cpu.step() == 5);
  CHECK(cpu.step() == 1);
  CHECK(cpu.pc() == 0x106);
  CHECK(bus.read32(0x300) == 0x400);
  const auto saved = cpu.save();
  CHECK(saved.write_buffer == 4);
  CHECK(saved.fetch_valid == 1);
  Sh2 restored(bus);
  restored.restore(saved);
  CHECK(cpu.step() == 1);
  CHECK(restored.step() == 1);
  CHECK(cpu.save().write_buffer == 3);
  CHECK(restored.save().write_buffer == 3);
  CHECK(cpu.step() == 4);
  CHECK(restored.step() == 4);
  CHECK(cpu.save().write_buffer == 0);
  CHECK(restored.save().write_buffer == 0);
  CHECK(cpu.r(3) == 0x400);
  CHECK(restored.r(3) == 0x400);
  CHECK(cpu.fault() == Sh2::Fault::None);
  CHECK(restored.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 long multiplier contention decays across unrelated slots",
          "[sh2]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  cpu.set_r(1, 0x300);
  cpu.set_r(2, 0x310);
  put16(bus, 0x100, 0x012F);
  put16(bus, 0x102, 0x0009);
  put16(bus, 0x104, 0x212E);
  put16(bus, 0x106, 0x0009);
  put16(bus, 0x108, 0x212E);
  put16(bus, 0x10A, 0x012F);
  put16(bus, 0x10C, 0x0009);
  put16(bus, 0x10E, 0x0009);
  put16(bus, 0x110, 0x212E);
  CHECK(cpu.step() == 4);
  CHECK(cpu.step() == 1);
  const auto saved = cpu.save();
  CHECK(saved.multiplier_gap == 1);
  Sh2 restored(bus);
  restored.restore(saved);
  CHECK(cpu.step() == 2);
  CHECK(restored.step() == 2);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 5);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  CHECK(cpu.step() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
}

TEST_CASE("SH-2 uncached longword fetches supply both instruction words",
          "[sh2][pipeline]")
{
  auto bus = make_bus();
  Sh2 cpu(bus);
  cpu.reset();
  put16(bus, 0x100, 0x0009);
  put16(bus, 0x102, 0x0009);
  bus.read_wait = 1;
  bus.read32_addresses.clear();

  CHECK(cpu.step() == 2);
  REQUIRE(bus.read32_addresses.size() == 1);
  CHECK(bus.read32_addresses[0] == 0x100);

  const auto saved = cpu.save();
  CHECK(saved.fetch_valid == 1);
  Sh2 restored(bus);
  restored.restore(saved);
  CHECK(cpu.step() == 1);
  CHECK(restored.step() == 1);
  CHECK(restored.pc() == cpu.pc());
  CHECK(cpu.pc() == 0x104);
  CHECK(bus.read32_addresses.size() == 1);
  CHECK(cpu.fault() == Sh2::Fault::None);
  CHECK(restored.fault() == Sh2::Fault::None);
}
