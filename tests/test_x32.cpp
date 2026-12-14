/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "emulator_core.hpp"
#include "core/machine.hpp"
#include "core/state_v3.hpp"
#include "x32/state.hpp"
#include "x32/x32.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <memory>
#include <vector>

using namespace generator;

namespace {

class NullAudio final : public IAudioBackend {
public:
  void output_samples(std::span<const uint16_t>,
                      std::span<const uint16_t>) override
  {
  }
};

class NullVideo final : public IVideoBackend {
public:
  void render_line(int, std::span<const uint8_t>) override
  {
  }
  void render_line_rgba(int, std::span<const uint32_t>) override
  {
  }
  void present_field() override
  {
  }
};

class NullLogger final : public ILogger {
public:
  void log(LogLevel, std::string_view) override
  {
  }
};

void put16(std::vector<uint8_t> &bytes, uint32_t address, uint16_t value)
{
  bytes[address] = value >> 8;
  bytes[address + 1] = value;
}

void put32(std::vector<uint8_t> &bytes, uint32_t address, uint32_t value)
{
  bytes[address] = value >> 24;
  bytes[address + 1] = value >> 16;
  bytes[address + 2] = value >> 8;
  bytes[address + 3] = value;
}

void cpu_write32(X32 &device, std::vector<uint8_t> &boot, uint32_t address,
                 uint32_t value)
{
  device.master().set_r(1, address);
  device.master().set_r(2, value);
  device.master().step();
}

template <typename Predicate>
bool advance_until(X32 &device, Predicate predicate, uint64_t limit = 5000)
{
  for (uint64_t ticks = 0; ticks < limit; ticks++) {
    device.advance_mclk(1);
    if (predicate())
      return true;
  }
  return false;
}

void release_bus_lease(X32 &device)
{
  REQUIRE(advance_until(device, [&] {
    const auto &base = device.base_state();
    return base.bus_lease_cycles == 0 && base.bus_handoff_cycles == 0 &&
           base.bus_lease_owner == 2;
  }));
}

[[gnu::noinline]] uint32_t bus_lease_cycles(const X32 &device)
{
  return device.base_state().bus_lease_cycles;
}

[[gnu::noinline]] uint8_t bus_owner(const X32 &device)
{
  return device.base_state().bus_lease_owner;
}

[[gnu::noinline]] uint8_t bus_requester(const X32 &device)
{
  return device.base_state().bus_requester;
}

[[gnu::noinline]] uint8_t bus_handoff(const X32 &device)
{
  return device.base_state().bus_handoff_cycles;
}

void write_file(const char *path, const std::vector<uint8_t> &bytes)
{
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  REQUIRE(out.good());
  out.write((const char *)bytes.data(), (std::streamsize)bytes.size());
}

}  // namespace

TEST_CASE("X32 decodes adapter buses and boots one SH-2", "[x32]")
{
  std::vector<uint8_t> cartridge(0x1000, 0);
  put32(cartridge, 0, 0x11223344);
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put16(master, 0x100, 0xE101);
  put16(master, 0x102, 0xE202);
  put16(master, 0x104, 0x312C);
  put16(master, 0x106, 0x0009);
  put32(master, 0x108, 0x200);
  X32 device(cartridge, master, slave);
  device.power_on();
  device.advance_mclk(4);
  CHECK(device.master().pc() == 0x100);
  uint16_t control = 0;
  REQUIRE(device.main_bus().write(0xA15100, 0x83, true, true) == 0);
  REQUIRE(device.main_bus().read(0xA15100, true, true, &control) == 0);
  CHECK(control == 0x83);
  device.master().set_sr(0);
  device.master_bus().write16(0x20004000, 2);
  REQUIRE(advance_until(device, [&] { return device.master().r(1) == 3; }));
  INFO((int)device.master().fault());
  INFO(device.master().pc());
  CHECK(device.master().r(1) == 3);
  CHECK(device.master().r(2) == 2);

  device.master_bus().write32(0x06000000, 0x89ABCDEF);
  CHECK(device.master_bus().read32(0x26000000) == 0x89ABCDEF);
  CHECK(device.master_bus().read32(0x02000000) == 0x11223344);
  REQUIRE(device.main_bus().read(0x200000, true, true, &control) == 0);
  CHECK(control == 0x1122);

  device.main_bus().write(0xA15102, 1, true, true);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x200; }));
  CHECK(device.master().pc() == 0x200);
  device.master_bus().write16(0x2000401A, 0);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x202; }));
  CHECK(device.master().pc() == 0x202);

  device.main_bus().write(0xA15120, 0x4D4F, true, true);
  CHECK(device.communication()[0] == 0x4D4F);
  device.main_bus().write(0xA15104, 2, true, true);
  REQUIRE(device.main_bus().read(0xA15104, true, true, &control) == 0);
  CHECK(control == 2);
  REQUIRE(device.main_bus().read(0xA130EC, true, true, &control) == 0);
  CHECK(control == 0x4D41);
  REQUIRE(device.main_bus().read(0xA130EE, true, true, &control) == 0);
  CHECK(control == 0x5253);
}

TEST_CASE("EmulatorCore loads X32 media with synthetic boot ROMs", "[x32]")
{
  const char *game = "test_x32_game.32x";
  const char *master_path = "test_x32_master.boot";
  const char *slave_path = "test_x32_slave.boot";
  std::vector<uint8_t> cartridge(0x1000, 0);
  std::copy_n("SEGA 32X", 8, cartridge.begin() + 0x100);
  cartridge[0x200] = 0x60;
  cartridge[0x201] = 0xFE;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put16(master, 0x100, 0x0009);
  write_file(game, cartridge);
  write_file(master_path, master);
  write_file(slave_path, slave);

  EmulatorCore core(std::make_unique<NullAudio>(),
                    std::make_unique<NullVideo>(),
                    std::make_shared<NullLogger>());
  const auto missing = core.load_media(game);
  REQUIRE_FALSE(missing);
  CHECK(missing.error().find("32X") != std::string::npos);
  CHECK_FALSE(core.rom_loaded());

  MediaLoadOptions options;
  options.x32_firmware = X32Firmware{master_path, slave_path};
  const auto loaded = core.load_media(game, options);
  if (!loaded) {
    INFO(loaded.error());
  }
  REQUIRE(loaded);
  CHECK(core.rom_loaded());
  CHECK(core.media_info().system == SystemKind::X32);
  const auto state = core.capture_state();
  REQUIRE(state);
  CHECK_FALSE(state->empty());
  REQUIRE(core.unload_rom());
  CHECK_FALSE(core.rom_loaded());

  std::remove(game);
  std::remove(master_path);
  std::remove(slave_path);
}


TEST_CASE("32X processors read the normalized cartridge after a copier header",
          "[x32]")
{
  Machine machine(std::make_unique<NullAudio>(), std::make_unique<NullVideo>(),
                  std::make_shared<NullLogger>());
  std::vector<uint8_t> image(512 + 0x1000, 0);
  std::copy_n("SEGA 32X", 8, image.begin() + 512 + 0x100);
  put32(image, 512, 0x00FF0000);
  put32(image, 512 + 4, 0x200);
  put16(image, 512 + 0x200, 0x60FE);
  REQUIRE(machine.load_rom_mem(image, "headered.32x"));
  machine.attach_x32_cartridge({}, {});
  machine.run_frame();
  auto &bus = const_cast<Z80Bus &>(machine.z80_bus_debug());
  bus.set_bank(0);
  CHECK(bus.read_word_68k(0x8100) == 0x5345);
  CHECK(machine.x32_debug()->master_bus().read16(0x02000100) == 0x5345);
}

TEST_CASE("X32 interleaves master and slave and dispatches INTS", "[x32]")
{
  std::vector<uint8_t> cartridge(0x1000, 0);
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x8000);
  put16(master, 0x100, 0xE101);
  put16(master, 0x102, 0x0009);
  put16(master, 0x104, 0x0009);
  put16(slave, 0x100, 0xE505);
  put16(slave, 0x102, 0x0009);
  put16(slave, 0x104, 0x0009);
  put32(master, 0x108, 0x200);
  put32(slave, 0x108, 0x200);
  X32 device(cartridge, master, slave);
  device.power_on();
  device.main_bus().write(0xA15100, 0x83, true, true);
  device.master().set_sr(0);
  device.slave().set_sr(0);
  device.master_bus().write16(0x20004000, 2);
  release_bus_lease(device);
  device.slave_bus().write16(0x20004000, 2);
  release_bus_lease(device);
  REQUIRE(advance_until(device, [&] {
    return device.master().pc() == 0x106 && device.slave().pc() == 0x106;
  }));
  CHECK(device.master().r(1) == 1);
  CHECK(device.slave().r(5) == 5);
  CHECK(device.master().pc() == 0x106);
  CHECK(device.slave().pc() == 0x106);

  device.main_bus().write(0xA15102, 2, true, true);
  REQUIRE(advance_until(device, [&] { return device.slave().pc() == 0x200; }));
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x108; }));
  CHECK(device.slave().pc() == 0x200);
  CHECK(device.master().pc() == 0x108);
  device.slave_bus().write16(0x2000401A, 0);
  REQUIRE(advance_until(device, [&] { return device.slave().pc() == 0x202; }));
  CHECK(device.slave().pc() == 0x202);
}


TEST_CASE("X32 DREQ bridge drains FIFO through the master DMAC", "[x32]")
{
  std::vector<uint8_t> cartridge(0x1000, 0);
  std::vector<uint8_t> master(0x2000, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  for (uint32_t address = 0x100; address <= 0x10A; address += 2)
    put16(master, address, 0x2122);
  X32 device(cartridge, master, slave);
  device.power_on();
  device.main_bus().write(0xA15100, 0x83, true, true);
  device.master().set_sr(0);
  cpu_write32(device, master, 0xFFFFFF88, 8);
  cpu_write32(device, master, 0xFFFFFF80, 0xA15112);
  cpu_write32(device, master, 0xFFFFFF84, 0x06000000);
  cpu_write32(device, master, 0xFFFFFFA0, 0x40);
  cpu_write32(device, master, 0xFFFFFFB0, 1);
  device.main_bus().write(0xA15108, 0x3344, true, true);
  device.main_bus().write(0xA1510A, 0x1122, true, true);
  device.main_bus().write(0xA1510C, 0, true, true);
  device.main_bus().write(0xA1510E, 0x0600, true, true);
  device.main_bus().write(0xA15110, 8, true, true);
  device.main_bus().write(0xA15106, 4, true, true);
  device.main_bus().write(0xA15112, 0x1122, true, true);
  device.main_bus().write(0xA15112, 0x3344, true, true);
  device.main_bus().write(0xA15112, 0x5566, true, true);
  device.main_bus().write(0xA15112, 0x7788, true, true);
  uint16_t control = 0;
  REQUIRE(device.main_bus().read(0xA15106, true, true, &control) == 0);
  CHECK(control == 0x84);
  REQUIRE(device.main_bus().read(0xA15108, true, true, &control) == 0);
  CHECK(control == 0x3344);
  REQUIRE(device.main_bus().read(0xA1510A, true, true, &control) == 0);
  CHECK(control == 0x1122);
  REQUIRE(device.main_bus().read(0xA1510C, true, true, &control) == 0);
  CHECK(control == 0);
  REQUIRE(device.main_bus().read(0xA1510E, true, true, &control) == 0);
  CHECK(control == 0x0600);

  cpu_write32(device, master, 0xFFFFFF8C, 0x4625);
  const bool drained = advance_until(device, [&] {
    return device.master_bus().read32(0x06000000) == 0x11223344;
  });
  REQUIRE(drained);
  CHECK(device.master_bus().read32(0x06000000) == 0x11223344);
  REQUIRE(device.main_bus().read(0xA15106, true, true, &control) == 0);
  CHECK(control == 0x04);
  REQUIRE(device.main_bus().read(0xA15110, true, true, &control) == 0);
  CHECK(control == 4);
  device.main_bus().write(0xA15112, 0x999A, true, true);
  device.main_bus().write(0xA15112, 0xBBCC, true, true);
  REQUIRE(advance_until(device, [&] {
    return device.master_bus().read32(0x06000004) == 0x55667788;
  }));
  CHECK(device.master_bus().read32(0x06000004) == 0x55667788);
  device.main_bus().write(0xA15112, 0xDDEE, true, true);
  device.main_bus().write(0xA15112, 0x0011, true, true);
  REQUIRE(advance_until(device, [&] {
    return device.master_bus().read32(0x06000008) == 0x999ABBCC;
  }));
  CHECK(device.master_bus().read32(0x06000008) == 0x999ABBCC);
  REQUIRE(advance_until(device, [&] {
    return device.master_bus().read32(0x0600000C) == 0xDDEE0011;
  }));
  CHECK(device.master_bus().read32(0x0600000C) == 0xDDEE0011);
  REQUIRE(device.main_bus().read(0xA15106, true, true, &control) == 0);
  CHECK(control == 0);
  REQUIRE(device.main_bus().read(0xA15110, true, true, &control) == 0);
  CHECK(control == 0);
}


namespace {

void write_main(X32 &device, uint32_t address, uint16_t value)
{
  REQUIRE(device.main_bus().write(address, value, true, true) == 0);
}

uint16_t read_main(X32 &device, uint32_t address)
{
  uint16_t value = 0;
  REQUIRE(device.main_bus().read(address, true, true, &value) == 0);
  return value;
}

void prepare_display_zero(X32 &device)
{
  device.master_bus().write16(0x20004000, 0);
  write_main(device, 0xA15100, 1);
  write_main(device, 0xA15180, 0);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.set_blanking(false, false);
  write_main(device, 0xA1518A, 1);
  device.master_bus().write16(0x20004000, 0x8000);
}

void show_display_zero(X32 &device)
{
  device.master_bus().write16(0x20004000, 0);
  write_main(device, 0xA1518A, 0);
}

class CaptureVideo final : public IVideoBackend {
public:
  void render_line(int, std::span<const uint8_t>) override
  {
    paletted_lines++;
  }
  void render_line_rgba(int line, std::span<const uint32_t> pixels) override
  {
    rgba_lines++;
    if (line >= 0 && line < 240)
      std::copy_n(pixels.begin(), std::min(pixels.size(), lines[line].size()),
                  lines[line].begin());
  }
  void present_field() override
  {
    presents++;
  }
  void reset_counts()
  {
    paletted_lines = 0;
    rgba_lines = 0;
    presents = 0;
  }

  std::array<std::array<uint32_t, 320>, 240> lines{};
  int paletted_lines = 0;
  int rgba_lines = 0;
  int presents = 0;
};

std::vector<uint8_t> make_x32_video_rom()
{
  std::vector<uint8_t> rom(0x8000, 0);
  put32(rom, 0, 0x00FF0000);
  put32(rom, 4, 0x200);
  std::copy_n("SEGA", 4, rom.begin() + 0x100);
  size_t at = 0x200;
  auto emit_control = [&](uint16_t word) {
    put16(rom, at, 0x33FC);
    put16(rom, at + 2, word);
    put16(rom, at + 4, 0x00C0);
    put16(rom, at + 6, 0x0004);
    at += 8;
  };
  emit_control(0x8154);
  emit_control(0x8C81);
  put16(rom, at, 0x60FE);
  return rom;
}

}  // namespace

TEST_CASE("X32 adapter reset-enable survives byte and word writes",
          "[x32][startup]")
{
  X32 device({}, {}, {});
  device.power_on();
  CHECK(read_main(device, 0xA15100) == 0x0080);

  write_main(device, 0xA15100, 0);
  CHECK(read_main(device, 0xA15100) == 0x0080);
  write_main(device, 0xA15100, 0xFFFF);
  CHECK(read_main(device, 0xA15100) == 0x8083);

  // A low-byte write must preserve FM; an upper-byte write preserves RES/ADEN.
  REQUIRE(device.main_bus().write(0xA15100, 0x0303, false, true) == 0);
  CHECK(read_main(device, 0xA15100) == 0x8083);
  REQUIRE(device.main_bus().write(0xA15100, 0, true, false) == 0);
  CHECK(read_main(device, 0xA15100) == 0x0083);
  REQUIRE(device.main_bus().write(0xA15100, 0, false, true) == 0);
  CHECK(read_main(device, 0xA15100) == 0x0080);
}

TEST_CASE("Machine 68000 startup polling releases both SH-2s", "[x32][startup]")
{
  auto rom = make_x32_video_rom();
  // LEA $A10000,A5; BTST.B #7,$5101(A5); BEQ back to the test;
  // MOVE.B #3,$5101(A5); MOVEQ #42,D0; BRA to itself.
  const std::array<uint16_t, 11> program{0x4BF9, 0x00A1, 0x0000, 0x082D,
                                         0x0007, 0x5101, 0x67F8, 0x1B7C,
                                         0x0003, 0x5101, 0x702A};
  for (size_t i = 0; i < program.size(); i++)
    put16(rom, 0x200 + i * 2, program[i]);
  put16(rom, 0x200 + program.size() * 2, 0x60FE);

  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  for (auto *boot : {&master, &slave}) {
    put32(*boot, 0, 0x100);
    put32(*boot, 4, 0x0603F000);
    put16(*boot, 0x102, 0xAFFE);
    put16(*boot, 0x104, 0x0009);
  }
  put16(master, 0x100, 0xE12A);  // MOV #42,R1
  put16(slave, 0x100, 0xE52B);   // MOV #43,R5
  Machine machine(std::make_unique<NullAudio>(), std::make_unique<NullVideo>(),
                  std::make_shared<NullLogger>());
  machine.attach_x32(std::make_unique<X32>(rom, master, slave));
  REQUIRE(machine.load_rom_mem(rom, "x32_startup.bin"));
  machine.run_frame();

  CHECK_FALSE(machine.halted());
  CHECK(machine.cpu().d(0) == 42);
  CHECK(read_main(*machine.x32_debug(), 0xA15100) == 0x0083);
  CHECK(machine.x32_debug()->master().r(1) == 42);
  CHECK(machine.x32_debug()->slave().r(5) == 43);
}

TEST_CASE("X32 shares video registers palette and framebuffers", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  X32 device(cartridge, master, slave);
  device.power_on();
  CHECK(read_main(device, 0xA15180) == 0);
  write_main(device, 0xA15100, 1);
  CHECK(read_main(device, 0xA15180) == 0x8000);
  write_main(device, 0xA15180, 0x2083);
  CHECK(read_main(device, 0xA15180) == 0xA083);
  write_main(device, 0xA15182, 1);
  write_main(device, 0xA15202, 0xABCD);
  device.master_bus().write16(0x20004000, 0x8000);
  CHECK(device.master_bus().read16(0x20004102) == 1);
  CHECK(device.master_bus().read32(0x20004202) == 0xABCD0000);

  prepare_display_zero(device);
  device.master_bus().write16(0x20004000, 0);
  CHECK((read_main(device, 0xA1518A) & 1) == 1);
  write_main(device, 0x840000, 0x1200);
  CHECK(read_main(device, 0x840000) == 0x1200);
  write_main(device, 0x840000, 0);
  CHECK(read_main(device, 0x840000) == 0);
  write_main(device, 0x840002, 0xABCD);
  write_main(device, 0x860002, 0x0034);
  CHECK(read_main(device, 0x840002) == 0xAB34);
  write_main(device, 0x840002, 0x0034);
  CHECK(read_main(device, 0x840002) == 0x0034);
  device.master_bus().write16(0x20004000, 0x8000);
  device.master_bus().write16(0x24000004, 0x5678);
  device.master_bus().write8(0x24000004, 0);
  CHECK(device.master_bus().read16(0x24000004) == 0x5678);
  device.master_bus().write32(0x24000008, 0xAABBCCDD);
  device.master_bus().write32(0x24020008, 0x11000022);
  CHECK(device.master_bus().read32(0x24000008) == 0x11BBCC22);
  device.master_bus().write32(0x24000008, 0x00334400);
  CHECK(device.master_bus().read32(0x24000008) == 0x00334400);
  device.master_bus().write16(0x20004000, 0);
  CHECK(read_main(device, 0x840004) == 0x5678);
  write_main(device, 0xA15180, 2);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.set_blanking(false, false);
  write_main(device, 0xA1518A, 0);
  CHECK((read_main(device, 0xA1518A) & 1) == 1);
  device.set_blanking(true, false);
  CHECK((read_main(device, 0xA1518A) & 1) == 0);
  CHECK((read_main(device, 0xA1518A) & 0xE000) == 0xA000);
}

TEST_CASE("68000 framebuffer writes honor the image window and byte strobes",
          "[x32]")
{
  auto rom = make_x32_video_rom();
  constexpr uint16_t program[] = {
      0x33FC, 0x0001, 0x00A1, 0x5100, /* MOVE.W #1,$A15100: enable 32X */
      0x41F9, 0x0084, 0x0000,         /* LEA $840000,A0: direct image */
      0x30BC, 0xABCD,                 /* MOVE.W #$ABCD,(A0) */
      0x10BC, 0x0012,                 /* MOVE.B #$12,(A0) */
      0x117C, 0x0000, 0x0001,         /* MOVE.B #0,1(A0) */
      0x3010,                         /* MOVE.W (A0),D0 */
      0x33FC, 0x0034, 0x0086, 0x0000, /* MOVE.W #$0034,$860000: overwrite */
      0x3210,                         /* MOVE.W (A0),D1 */
      0x30BC, 0x0034,                 /* MOVE.W #$0034,(A0) */
      0x3410,                         /* MOVE.W (A0),D2 */
      0x60FE,                         /* BRA.S -2 */
  };
  size_t at = 0x200;
  for (const auto word : program) {
    put16(rom, at, word);
    at += 2;
  }
  Machine machine(std::make_unique<NullAudio>(), std::make_unique<NullVideo>(),
                  std::make_shared<NullLogger>());
  REQUIRE(machine.load_rom_mem(rom));
  machine.attach_x32_cartridge({}, {});
  machine.run_frame();
  REQUIRE_FALSE(machine.halted());
  CHECK(machine.cpu().d(0) == 0x12CD);
  CHECK(machine.cpu().d(1) == 0x1234);
  CHECK(machine.cpu().d(2) == 0x0034);
}

TEST_CASE("X32 direct color composition honors priority and through", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  X32 device(cartridge, master, slave);
  device.power_on();
  prepare_display_zero(device);
  device.master_bus().write16(0x24000000, 0x0200);
  device.master_bus().write16(0x24000400, 0x7C00);
  device.master_bus().write16(0x24000402, 0x03E0);
  device.master_bus().write16(0x24000404, 0x001F);
  device.master_bus().write16(0x24000406, 0xFC00);
  show_display_zero(device);
  write_main(device, 0xA15180, 2);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.set_blanking(false, false);

  std::array<uint8_t, 4> md{1, 1, 0, 1};
  std::array<uint16_t, 64> cram{};
  cram[1] = 0x000E;
  std::array<uint32_t, 4> output{};
  device.composite_line(0, md, cram.data(), output);
  CHECK(output[0] == 0xFFFF0000);
  CHECK(output[1] == 0xFFFF0000);
  CHECK(output[2] == 0xFFFF0000);
  CHECK(output[3] == 0xFF0000FF);

  write_main(device, 0xA15180, 0x2002);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.set_blanking(false, false);
  device.composite_line(0, md, cram.data(), output);
  CHECK(output[0] == 0xFF0000FF);
  CHECK(output[1] == 0xFF00FF00);
  CHECK(output[2] == 0xFFFF0000);
  CHECK(output[3] == 0xFFFF0000);
}

TEST_CASE("X32 packed and run-length modes use palette pixels", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  X32 device(cartridge, master, slave);
  device.power_on();
  prepare_display_zero(device);
  device.master_bus().write16(0x20004000, 0);
  write_main(device, 0xA15202, 0x7C00);
  write_main(device, 0xA15204, 0x03E0);
  device.master_bus().write16(0x20004000, 0x8000);
  device.master_bus().write16(0x24000000, 0x0200);
  device.master_bus().write8(0x24000400, 1);
  device.master_bus().write8(0x24000401, 2);
  device.master_bus().write8(0x24000402, 1);
  device.master_bus().write8(0x24000403, 2);
  show_display_zero(device);
  write_main(device, 0xA15180, 1);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.set_blanking(false, false);

  std::array<uint8_t, 6> md{};
  std::array<uint16_t, 64> cram{};
  std::array<uint32_t, 6> output{};
  device.composite_line(0, md, cram.data(), output);
  CHECK(output[0] == 0xFF0000FF);
  CHECK(output[1] == 0xFF00FF00);
  write_main(device, 0xA15182, 1);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.set_blanking(false, false);
  device.composite_line(0, md, cram.data(), output);
  CHECK(output[0] == 0xFF00FF00);
  CHECK(output[1] == 0xFF0000FF);

  prepare_display_zero(device);
  device.master_bus().write16(0x24000400, 0x0201);
  device.master_bus().write16(0x24000402, 0x0302);
  show_display_zero(device);
  write_main(device, 0xA15182, 0);
  write_main(device, 0xA15180, 3);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.set_blanking(false, false);
  device.composite_line(0, md, cram.data(), output);
  CHECK(output[0] == 0xFF0000FF);
  CHECK(output[1] == 0xFF0000FF);
  CHECK(output[2] == 0xFF00FF00);
  CHECK(output[3] == 0xFF00FF00);
  CHECK(output[4] == 0xFF00FF00);
  CHECK(output[5] == 0xFF000000);
}

TEST_CASE("Machine delivers active X32 video as RGBA scanlines", "[x32]")
{
  auto video = std::make_unique<CaptureVideo>();
  CaptureVideo *capture = video.get();
  Machine machine(std::make_unique<NullAudio>(), std::move(video),
                  std::make_shared<NullLogger>());
  REQUIRE(machine.load_rom_mem(make_x32_video_rom()));
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  machine.attach_x32(std::make_unique<X32>(cartridge, master, slave));
  X32 *device = machine.x32_debug();
  device->power_on();
  machine.run_frame();
  CHECK(capture->paletted_lines == 224);
  CHECK(capture->rgba_lines == 0);
  CHECK(capture->presents == 1);

  capture->reset_counts();
  prepare_display_zero(*device);
  device->master_bus().write16(0x24000000, 0x0200);
  device->master_bus().write16(0x24000400, 0x7C00);
  show_display_zero(*device);
  write_main(*device, 0xA15180, 0x2002);
  machine.run_frame();
  CHECK(capture->paletted_lines == 0);
  CHECK(capture->rgba_lines == 224);
  CHECK(capture->presents == 1);
  CHECK(capture->lines[0][0] == 0xFF0000FF);
  CHECK(capture->lines[0][1] == 0xFF000000);
}


TEST_CASE("X32 autofill times writes blocks access and wraps pages", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  X32 device(cartridge, master, slave);
  device.power_on();
  prepare_display_zero(device);
  device.master_bus().write16(0x20004000, 0);
  write_main(device, 0xA15184, 2);
  write_main(device, 0xA15186, 0x01FE);
  device.master_bus().write16(0x20004000, 0x8000);
  device.master_bus().write16(0x20004108, 0xBEEF);
  device.master_bus().write16(0x20004000, 0);
  CHECK((read_main(device, 0xA1518A) & 2) == 2);
  device.advance_mclk(7);
  CHECK((read_main(device, 0xA1518A) & 2) == 2);
  device.advance_mclk(3);
  CHECK(read_main(device, 0xA15186) == 0x01FF);
  CHECK((read_main(device, 0xA1518A) & 2) == 2);
  write_main(device, 0x840020, 0x1234);
  device.advance_mclk(6);
  CHECK((read_main(device, 0xA1518A) & 2) == 0);
  CHECK(read_main(device, 0xA15186) == 1);
  CHECK(read_main(device, 0x8403FC) == 0xBEEF);
  CHECK(read_main(device, 0x8403FE) == 0xBEEF);
  CHECK(read_main(device, 0x840000) == 0xBEEF);
  CHECK(read_main(device, 0x840020) == 0);
}

TEST_CASE("X32 VINT uses its vector mask and clear register", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x06008000);
  put32(master, 0x118, 0x200);
  put16(master, 0x100, 0x0009);
  put16(master, 0x200, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  device.master_bus().write16(0x20004000, 0x8088);
  CHECK(device.master_bus().read16(0x20004000) == 0x8288);
  release_bus_lease(device);
  device.slave_bus().write16(0x20004000, 0x8082);
  release_bus_lease(device);
  CHECK(device.master_bus().read16(0x20004000) == 0x8288);
  release_bus_lease(device);
  CHECK(device.slave_bus().read16(0x20004000) == 0x8282);
  release_bus_lease(device);
  device.master_bus().write16(0x20004000, 8);

  device.set_blanking(false, false);
  device.set_blanking(true, false);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x200; }));
  CHECK(device.master().pc() == 0x200);
  CHECK(device.master().sr() == 0xC0);
  device.master_bus().write16(0x20004016, 0);
  device.set_blanking(false, false);
  device.master().set_sr(0);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x202; }));
  CHECK(device.master().pc() == 0x202);
}

TEST_CASE("X32 HINT honors the H-count interval", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(master, 0x110, 0x300);
  put16(master, 0x100, 0x0009);
  put16(master, 0x300, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  device.master_bus().write16(0x20004000, 4);

  device.set_blanking(false, false);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.master_bus().write16(0x20004004, 1);
  device.advance_mclk(5);
  CHECK(device.master().pc() == 0x300);
  CHECK(device.master().sr() == 0xA0);
  device.master_bus().write16(0x20004018, 0);
  device.set_blanking(false, false);
  device.master().set_sr(0);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x302; }));
  CHECK(device.master().pc() == 0x302);
  device.set_blanking(false, false);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x300; }));
  CHECK(device.master().pc() == 0x300);
}

TEST_CASE("X32 HEN permits HINT during VBlank", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(master, 0x110, 0x300);
  put16(master, 0x100, 0x0009);
  put16(master, 0x300, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  device.master_bus().write16(0x20004000, 4);
  device.set_blanking(true, false);
  device.set_blanking(true, true);
  device.advance_mclk(5);
  CHECK(device.master().pc() == 0x102);

  device.master_bus().write16(0x20004000, 0x84);
  device.set_blanking(true, false);
  device.set_blanking(true, true);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x300; }));
  CHECK(device.master().pc() == 0x300);
}


namespace {

class CaptureAudio final : public IAudioBackend {
public:
  void output_samples(std::span<const uint16_t> left,
                      std::span<const uint16_t> right) override
  {
    left_samples.insert(left_samples.end(), left.begin(), left.end());
    right_samples.insert(right_samples.end(), right.begin(), right.end());
  }

  std::vector<uint16_t> left_samples;
  std::vector<uint16_t> right_samples;
};

}  // namespace

TEST_CASE("X32 PWM registers FIFOs and stereo routing", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 1);
  write_main(device, 0xA15132, 4);
  CHECK((read_main(device, 0xA15134) & 0x4000) == 0x4000);
  write_main(device, 0xA15134, 100);
  write_main(device, 0xA15134, 200);
  write_main(device, 0xA15134, 300);
  CHECK((read_main(device, 0xA15134) & 0x8000) == 0x8000);
  write_main(device, 0xA15134, 400);
  CHECK((read_main(device, 0xA15134) & 0x8000) == 0x8000);

  write_main(device, 0xA15130, 1);
  device.advance_mclk(10);
  CHECK(device.audio_left() == 8192);
  CHECK(device.audio_right() == 0);
  CHECK((read_main(device, 0xA15134) & 0xC000) == 0);
  write_main(device, 0xA15130, 9);
  CHECK(device.audio_left() == 8192);
  CHECK(device.audio_right() == 8192);
  device.master_bus().write16(0x20004030, 0x0385);
  CHECK(read_main(device, 0xA15130) == 0x0385);
  write_main(device, 0xA15130, 0);
  CHECK(device.audio_left() == 0);
  CHECK(device.audio_right() == 0);
}

TEST_CASE("X32 PWM timer interrupts use vector mask and clear", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x180);
  put32(master, 4, 0x8000);
  put32(master, 0x100, 0x200);
  put16(master, 0x180, 0x0009);
  put16(master, 0x200, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0x60);
  device.master_bus().write16(0x20004000, 1);
  write_main(device, 0xA15132, 4);
  write_main(device, 0xA15134, 3);
  device.master_bus().write16(0x20004030, 0x0181);
  device.advance_mclk(20);
  CHECK(device.audio_left() == 4096);
  device.master().set_sr(0);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x200; }));
  CHECK(device.master().pc() == 0x200);
  CHECK(device.master().sr() == 0x60);
  device.master_bus().write16(0x20004030, 0);
  device.master_bus().write16(0x2000401C, 0);
  device.master().set_sr(0);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x202; }));
  CHECK(device.master().pc() == 0x202);
  device.master().set_sr(0xF0);
  device.master_bus().write16(0x20004030, 0x0181);
  device.advance_mclk(20);
  device.master().set_sr(0);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x200; }));
  CHECK(device.master().pc() == 0x200);
}

TEST_CASE("X32 PWM DREQ1 fills the FIFO through channel one", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x2000, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  for (uint32_t address = 0x100; address <= 0x10A; address += 2)
    put16(master, address, 0x2122);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  cpu_write32(device, master, 0xFFFFFF98, 1);
  cpu_write32(device, master, 0xFFFFFF90, 0x06000000);
  cpu_write32(device, master, 0xFFFFFF94, 0x20004034);
  cpu_write32(device, master, 0xFFFFFFA8, 0x40);
  cpu_write32(device, master, 0xFFFFFFB0, 1);
  cpu_write32(device, master, 0xFFFFFF9C, 0x1425);
  device.master_bus().write16(0x06000000, 3);
  write_main(device, 0xA15132, 0x1000);
  device.master_bus().write16(0x20004030, 0x0081);
  REQUIRE(advance_until(device, [&] {
    return device.master().save().dmac.channels[1].tcr == 0;
  }));
  CHECK(read_main(device, 0xA15134) == 0);

  device.master_bus().write16(0x20004030, 0);
  write_main(device, 0xA15132, 4);
  device.master_bus().write16(0x20004030, 0x0081);
  REQUIRE(advance_until(device, [&] { return device.audio_left() == 4096; }));
  CHECK(device.audio_left() == 4096);
}

TEST_CASE("Machine mixes X32 PWM into backend audio", "[x32]")
{
  auto audio = std::make_unique<CaptureAudio>();
  CaptureAudio *capture = audio.get();
  Machine machine(std::move(audio), std::make_unique<NullVideo>(),
                  std::make_shared<NullLogger>());
  REQUIRE(machine.load_rom_mem(make_x32_video_rom()));
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  machine.attach_x32(std::make_unique<X32>(cartridge, master, slave));
  X32 *device = machine.x32_debug();
  device->power_on();
  machine.run_frame();
  write_main(*device, 0xA15100, 1);
  write_main(*device, 0xA15132, 4);
  write_main(*device, 0xA15134, 3);
  write_main(*device, 0xA15130, 1);
  machine.run_frame();
  CHECK(device->audio_left() == 4096);
  REQUIRE_FALSE(capture->left_samples.empty());
  CHECK(std::any_of(capture->left_samples.begin(), capture->left_samples.end(),
                    [](uint16_t sample) { return (int16_t)sample != 0; }));
  CHECK(std::all_of(capture->right_samples.begin(),
                    capture->right_samples.end(),
                    [](uint16_t sample) { return (int16_t)sample == 0; }));
}


namespace {

void attach_stateful_x32(Machine &machine)
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x8000);
  put16(master, 0x100, 0x0009);
  put16(slave, 0x100, 0x0009);
  machine.attach_x32(std::make_unique<X32>(cartridge, master, slave));
}

void configure_stateful_x32(Machine &machine)
{
  REQUIRE(machine.load_rom_mem(make_x32_video_rom()));
  attach_stateful_x32(machine);
  machine.run_frame();
  X32 *device = machine.x32_debug();
  write_main(*device, 0xA15100, 0x83);
  device->master().set_sr(0);
  device->slave().set_sr(0);
  write_main(*device, 0xA15132, 4);
  write_main(*device, 0xA15134, 3);
  device->master_bus().write16(0x20004030, 0x0181);
  write_main(*device, 0xA15110, 4);
  write_main(*device, 0xA15106, 4);
  write_main(*device, 0xA15112, 0x1122);
  write_main(*device, 0xA15112, 0x3344);
  write_main(*device, 0xA15184, 3);
  write_main(*device, 0xA15186, 0x0040);
  device->master_bus().write16(0x20004108, 0xBEEF);
  machine.debug_advance_mclk(7);
}

}  // namespace

TEST_CASE("X32 state round-trips and continues the saved timeline", "[x32]")
{
  const char *path = "test_x32_timeline.gst";
  auto audio = std::make_unique<NullAudio>();
  auto video = std::make_unique<NullVideo>();
  Machine first(std::move(audio), std::move(video),
                std::make_shared<NullLogger>());
  configure_stateful_x32(first);
  const auto saved = first.capture_state();
  REQUIRE(saved);
  write_file(path, *saved);
  first.run_frame();
  REQUIRE(first.load_state(path));
  const auto restored = first.capture_state();
  REQUIRE(restored);
  CHECK(*restored == *saved);

  Machine second(std::make_unique<NullAudio>(), std::make_unique<NullVideo>(),
                 std::make_shared<NullLogger>());
  configure_stateful_x32(second);
  first.run_frame();
  second.run_frame();
  const auto continued = first.capture_state();
  const auto uninterrupted = second.capture_state();
  REQUIRE(continued);
  REQUIRE(uninterrupted);
  CHECK(*continued == *uninterrupted);
  std::remove(path);
}

TEST_CASE("X32 state rejects different boot firmware without applying", "[x32]")
{
  const char *path = "test_x32_wrong_firmware.gst";
  Machine machine(std::make_unique<NullAudio>(), std::make_unique<NullVideo>(),
                  std::make_shared<NullLogger>());
  configure_stateful_x32(machine);
  const auto saved = machine.capture_state();
  REQUIRE(saved);
  auto chunks = StateV3::deserialize(*saved);
  REQUIRE(chunks);
  bool changed = false;
  for (StateChunk &chunk : *chunks) {
    if (chunk.id == fourcc("X320")) {
      REQUIRE(chunk.data.size() > 8);
      chunk.data[0] ^= 0xFF;
      changed = true;
    }
  }
  REQUIRE(changed);
  std::erase_if(*chunks, [](const StateChunk &chunk) {
    return chunk.id == fourcc("CHKS");
  });
  write_file(path, StateV3::serialize(*chunks));
  const auto before = machine.capture_state();
  REQUIRE(before);
  const auto loaded = machine.load_state(path);
  REQUIRE_FALSE(loaded);
  CHECK(loaded.error() == StateError::WrongRom);
  const auto after = machine.capture_state();
  REQUIRE(after);
  CHECK(*after == *before);
  std::remove(path);
}


TEST_CASE("X32 FM arbitrates VDP access between 68000 and SH-2", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 1);
  CHECK(device.master_bus().read16(0x20004100) == 0);
  device.master_bus().write16(0x20004000, 0x8000);
  CHECK(read_main(device, 0xA15180) == 0);
  CHECK(device.master_bus().read16(0x20004100) == 0x8000);
  write_main(device, 0xA15200, 0x1234);
  CHECK(device.master_bus().read16(0x20004200) == 0);
  device.master_bus().write16(0x20004200, 0xABCD);
  CHECK(device.master_bus().read16(0x20004200) == 0xABCD);
  device.master_bus().write16(0x20004000, 0);
  write_main(device, 0xA15200, 0x1234);
  CHECK(read_main(device, 0xA15200) == 0x1234);
  CHECK(device.master_bus().read16(0x20004200) == 0);
}

TEST_CASE("Machine soft reset delivers VRES to both SH-2s", "[x32]")
{
  Machine machine(std::make_unique<NullAudio>(), std::make_unique<NullVideo>(),
                  std::make_shared<NullLogger>());
  REQUIRE(machine.load_rom_mem(make_x32_video_rom()));
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x600, 0);
  std::vector<uint8_t> slave(0x600, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(master, 0x120, 0x400);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x8000);
  put32(slave, 0x120, 0x500);
  put16(master, 0x100, 0x0009);
  put16(master, 0x400, 0x0009);
  put16(slave, 0x100, 0x0009);
  put16(slave, 0x500, 0x0009);
  machine.attach_x32(std::make_unique<X32>(cartridge, master, slave));
  machine.run_frame();
  machine.soft_reset();
  X32 *device = machine.x32_debug();
  write_main(*device, 0xA15100, 0x83);
  device->master().set_sr(0);
  device->slave().set_sr(0);
  machine.debug_advance_mclk(5);
  CHECK(device->master().pc() == 0x400);
  CHECK(device->slave().pc() == 0x500);
  CHECK(device->master().sr() == 0xE0);
  CHECK(device->slave().sr() == 0xE0);

  device->master_bus().write16(0x20004014, 0);
  device->master().set_sr(0);
  device->slave().set_sr(0);
  const auto advance_machine = [&](auto predicate) {
    for (int ticks = 0; ticks < 1000 && !predicate(); ticks++)
      machine.debug_advance_mclk(1);
    REQUIRE(predicate());
  };
  advance_machine([&] {
    return device->master().pc() == 0x402 && device->slave().pc() == 0x500;
  });
  CHECK(device->master().pc() == 0x402);
  CHECK(device->slave().pc() == 0x500);
  device->slave_bus().write16(0x20004014, 0);
  device->slave().set_sr(0);
  advance_machine([&] { return device->slave().pc() == 0x502; });
  CHECK(device->slave().pc() == 0x502);
}


TEST_CASE("X32 bitmap mode takes effect on the next line", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  X32 device(cartridge, master, slave);
  device.power_on();
  prepare_display_zero(device);
  device.master_bus().write16(0x24000000, 0x0200);
  device.master_bus().write16(0x24000400, 0x03E0);
  show_display_zero(device);
  write_main(device, 0xA15180, 2);
  CHECK(read_main(device, 0xA15180) == 0x8002);

  std::array<uint8_t, 1> md{};
  std::array<uint16_t, 64> cram{};
  std::array<uint32_t, 1> output{};
  device.composite_line(0, md, cram.data(), output);
  CHECK(output[0] == 0xFF000000);
  device.set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  device.set_blanking(false, false);
  device.composite_line(0, md, cram.data(), output);
  CHECK(output[0] == 0xFF00FF00);
}


TEST_CASE("X32 bitmap registers latch once at HBlank clock 668", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  auto device = std::make_unique<X32>(cartridge, master, slave);
  device->power_on();
  write_main(*device, 0xA15100, 1);
  write_main(*device, 0xA15180, 2);
  write_main(*device, 0xA15182, 1);
  device->set_blanking(false, true, X32Video::kBitmapLatchHblankMclk - 1);
  auto state = std::make_unique<X32::BaseState>(device->base_state());
  CHECK(state->video.bitmap_mode == 0x8000);
  CHECK(state->video.shift == 0);

  device->set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
  *state = device->base_state();
  CHECK(state->video.bitmap_mode == 0x8002);
  CHECK(state->video.shift == 1);
  write_main(*device, 0xA15180, 3);
  write_main(*device, 0xA15182, 0);
  device->set_blanking(false, true, X32Video::kBitmapLatchHblankMclk + 10);
  *state = device->base_state();
  CHECK(state->video.bitmap_mode == 0x8002);
  CHECK(state->video.shift == 1);

  const auto saved = serialize_x32_state(save_x32_state(*device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  auto restored = std::make_unique<X32>(cartridge, master, slave);
  restored->power_on();
  REQUIRE(restore_x32_state(*restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(*restored)) == saved);
  restored->set_blanking(false, true, X32Video::kBitmapLatchHblankMclk + 20);
  *state = restored->base_state();
  CHECK(state->video.bitmap_mode == 0x8002);
  CHECK(state->video.shift == 1);

  std::vector<uint8_t> legacy(saved.begin(), saved.end() - 8330);
  const auto legacy_parsed = parse_x32_state(legacy);
  REQUIRE(legacy_parsed);
  CHECK_FALSE(legacy_parsed->base.video.bitmap_latched);
  auto legacy_device = std::make_unique<X32>(cartridge, master, slave);
  legacy_device->power_on();
  REQUIRE(restore_x32_state(*legacy_device, *legacy_parsed));
  legacy_device->set_blanking(false, true,
                              X32Video::kBitmapLatchHblankMclk + 20);
  *state = legacy_device->base_state();
  CHECK(state->video.bitmap_mode == 0x8003);
  CHECK(state->video.shift == 0);

  for (X32 *current : {device.get(), restored.get()}) {
    current->set_blanking(false, false);
    current->set_blanking(false, true, X32Video::kBitmapLatchHblankMclk - 1);
    *state = current->base_state();
    CHECK(state->video.bitmap_mode == 0x8002);
    CHECK(state->video.shift == 1);
    current->set_blanking(false, true, X32Video::kBitmapLatchHblankMclk);
    *state = current->base_state();
    CHECK(state->video.bitmap_mode == 0x8003);
    CHECK(state->video.shift == 0);
  }
  CHECK(serialize_x32_state(save_x32_state(*device)) ==
        serialize_x32_state(save_x32_state(*restored)));
}

TEST_CASE("Machine chunks cannot skip or repeat the X32 bitmap latch", "[x32]")
{
  Machine machine(std::make_unique<NullAudio>(), std::make_unique<NullVideo>(),
                  std::make_shared<NullLogger>());
  REQUIRE(machine.load_rom_mem(make_x32_video_rom()));
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
  machine.attach_x32(std::make_unique<X32>(cartridge, master, slave));
  machine.run_frame();
  X32 *device = machine.x32_debug();
  write_main(*device, 0xA15100, 1);
  while (machine.vdp().dot() != 0)
    machine.debug_advance_mclk(1);
  write_main(*device, 0xA15180, 2);
  write_main(*device, 0xA15182, 1);
  const uint64_t latch_mclk =
      X32Video::kHblankStartLineMclk + X32Video::kBitmapLatchHblankMclk;
  while (machine.vdp().line_mclk() < latch_mclk - 1)
    machine.debug_advance_mclk(1);
  REQUIRE(machine.vdp().line_mclk() == latch_mclk - 1);
  auto state = device->base_state();
  CHECK(state.video.bitmap_mode == 0x8000);
  CHECK(state.video.shift == 0);

  machine.debug_advance_mclk(1000);
  state = device->base_state();
  CHECK(state.video.bitmap_mode == 0x8002);
  CHECK(state.video.shift == 1);
  write_main(*device, 0xA15180, 3);
  write_main(*device, 0xA15182, 0);
  machine.debug_advance_mclk(20);
  state = device->base_state();
  CHECK(state.video.bitmap_mode == 0x8002);
  CHECK(state.video.shift == 1);

  while (machine.vdp().dot() != 0)
    machine.debug_advance_mclk(1);
  while (machine.vdp().line_mclk() < latch_mclk)
    machine.debug_advance_mclk(1);
  CHECK(machine.vdp().line_mclk() == latch_mclk);
  state = device->base_state();
  CHECK(state.video.bitmap_mode == 0x8003);
  CHECK(state.video.shift == 0);
}


TEST_CASE("X32 clocks each SH-2 three times per seven master ticks", "[x32]")
{
  std::vector<uint8_t> boot(0x200, 0);
  put32(boot, 0, 0x100);
  put32(boot, 4, 0x8000);
  put16(boot, 0x100, 0xAFFE);  // BRA to self, NOP in the delay slot.
  put16(boot, 0x102, 0x0009);
  X32 device({}, boot, boot);
  device.power_on();

  const auto elapsed_cycles = [](const Sh2 &cpu, uint32_t remaining) {
    // The free-running timer counts every eight SH-2 clocks. step() charges
    // the whole instruction up front, including cycles still to be scheduled.
    const auto timer = cpu.save().frt;
    return 8u * timer.frc + timer.clock_accumulator - remaining;
  };
  for (int run = 0; run < 2; ++run) {
    write_main(device, 0xA15100, 0x81);  // Assert reset, then release both CPUs.
    write_main(device, 0xA15100, 0x83);
    device.advance_mclk(2);
    device.advance_mclk(69'998);
    const auto base = device.base_state();
    CHECK(elapsed_cycles(device.master(), base.master_cycles) == 30'000);
    CHECK(elapsed_cycles(device.slave(), base.slave_cycles) == 30'000);
  }
}

TEST_CASE("X32 scheduler credits interrupt entry cycles", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(master, 0x108, 0x200);
  put16(master, 0x100, 0x0009);
  put16(master, 0x200, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  device.master_bus().write16(0x20004000, 2);
  write_main(device, 0xA15102, 1);
  device.advance_mclk(3);
  CHECK(device.master().pc() == 0x200);
  device.advance_mclk(3);
  CHECK(device.master().pc() == 0x200);
  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x202; }));
}

TEST_CASE("X32 SH-2 bus accesses include per-region wait states", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put16(master, 0x100, 0x2122);
  put16(master, 0x102, 0x2122);
  put16(master, 0x104, 0x2122);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master_bus().write16(0x20004000, 0x8000);
  device.master().set_sr(0);
  device.master().set_r(1, 0x20004100);
  device.master().set_r(2, 2);
  CHECK(device.master().step() == 3);
  device.master().set_r(1, 0x06000000);
  CHECK(device.master().step() == 8);
  device.master().set_r(1, 0x24000000);
  CHECK(device.master().step() == 1);
}

TEST_CASE("X32 WCR adjusts fetch cycles and shared bus leases", "[x32]")
{
  std::vector<uint8_t> cartridge(0x1000, 0);
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put16(master, 0x100, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  CHECK(device.master().step() == 2);

  auto configured = device.master().save();
  configured.pc = 0x100;
  configured.bsc.wcr = 0xAAFC;
  configured.bsc.last_area = 4;
  configured.bsc.last_read = 0;
  configured.bsc.access_gap = 2;
  device.master().restore(configured);
  CHECK(device.master().step() == 1);

  const auto clear_lease = [&] {
    auto base = device.base_state();
    base.bus_lease_cycles = 0;
    base.bus_lease_owner = 2;
    base.bus_requester = 2;
    base.bus_handoff_cycles = 0;
    device.restore_base_state(base);
  };
  clear_lease();
  configured = device.master().save();
  configured.bsc.wcr = 0xAAF3;
  configured.bsc.last_area = 4;
  configured.bsc.last_read = 0;
  configured.bsc.access_gap = 2;
  device.master().restore(configured);
  CHECK(device.master_bus().read32(0x02000000) == 0);
  CHECK(device.base_state().bus_lease_cycles == 1);

  clear_lease();
  configured.bsc.wcr = 0x00FF;
  configured.bsc.last_area = 0;
  configured.bsc.last_read = 1;
  configured.bsc.access_gap = 0;
  device.master().restore(configured);
  CHECK(device.master_bus().read32(0x02000000) == 0);
  CHECK(device.base_state().bus_lease_cycles == 5);

  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  CHECK(parsed->master.bsc.last_area == 0);
  CHECK(parsed->master.bsc.last_read == 1);
  CHECK(parsed->master.bsc.access_gap == 0);
  X32 restored(cartridge, master, slave);
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);
}

TEST_CASE("X32 DMAC transfers account for source and destination waits",
          "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x2000, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  for (uint32_t address = 0x100; address <= 0x10A; address += 2)
    put16(master, address, 0x2122);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  cpu_write32(device, master, 0xFFFFFF88, 2);
  cpu_write32(device, master, 0xFFFFFF80, 0xA15112);
  cpu_write32(device, master, 0xFFFFFF84, 0x06000000);
  cpu_write32(device, master, 0xFFFFFFA0, 0x40);
  cpu_write32(device, master, 0xFFFFFFB0, 1);
  write_main(device, 0xA15110, 4);
  write_main(device, 0xA15106, 4);
  write_main(device, 0xA15112, 0x1122);
  write_main(device, 0xA15112, 0x3344);
  cpu_write32(device, master, 0xFFFFFF8C, 0x4625);
  put16(master, 0x10C, 0x0009);
  put16(master, 0x10E, 0x0009);
  device.master().invalidate_fetch();
  device.master().set_dreq(0, true);
  CHECK(device.master().step() == 2);
  CHECK(device.master().step() == 4);
  CHECK(device.master_bus().read32(0x06000000) == 0x11223344);
}

TEST_CASE("X32 RV wait retries cartridge fetch and survives state restore",
          "[x32]")
{
  std::vector<uint8_t> cartridge(0x1000, 0);
  put16(cartridge, 0, 0xE101);
  put16(cartridge, 2, 0x0009);
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x02000000);
  put32(master, 4, 0x06008000);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x8000);
  put16(slave, 0x100, 0x0009);
  put16(slave, 0x102, 0x0009);
  put16(slave, 0x104, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  write_main(device, 0xA15106, 1);
  device.master().set_sr(0);
  device.slave().set_sr(0);
  device.advance_mclk(21);
  CHECK(device.master().pc() == 0x02000000);
  CHECK(device.master().r(1) == 0);
  CHECK(device.slave().pc() > 0x100);

  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  X32 restored(cartridge, master, slave);
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);

  write_main(device, 0xA15106, 0);
  write_main(restored, 0xA15106, 0);
  REQUIRE(advance_until(device, [&] { return device.master().r(1) == 1; }));
  REQUIRE(advance_until(restored, [&] { return restored.master().r(1) == 1; }));
  CHECK(serialize_x32_state(save_x32_state(device)) ==
        serialize_x32_state(save_x32_state(restored)));
}

TEST_CASE("X32 FM wait lets the other SH-2 release VDP ownership", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x8000);
  for (uint32_t address = 0x100; address <= 0x104; address += 2) {
    put16(master, address, address == 0x100 ? 0x2121 : 0x0009);
    put16(slave, address, address == 0x100 ? 0x2121 : 0x0009);
  }
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  write_main(device, 0xA15200, 0x1234);
  device.master().set_sr(0);
  device.slave().set_sr(0);
  device.master().set_r(1, 0x20004200);
  device.master().set_r(2, 0xABCD);
  device.slave().set_r(1, 0x20004000);
  device.slave().set_r(2, 0x8000);

  device.advance_mclk(3);
  CHECK(device.master().pc() == 0x100);
  CHECK(device.slave().pc() == 0x100);
  CHECK(read_main(device, 0xA15200) == 0x1234);
  REQUIRE(advance_until(device, [&] { return device.slave().pc() == 0x102; }));
  CHECK(device.master().pc() == 0x100);
  CHECK(read_main(device, 0xA15200) == 0);

  REQUIRE(advance_until(device, [&] { return device.master().pc() == 0x102; }));
  CHECK(device.master_bus().read16(0x20004200) == 0xABCD);
}

TEST_CASE("X32 DMAC waits for RV without changing its destination", "[x32]")
{
  std::vector<uint8_t> cartridge(0x1000, 0);
  put32(cartridge, 0, 0x11223344);
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  for (uint32_t address = 0x100; address <= 0x110; address += 2)
    put16(master, address, address <= 0x10A ? 0x2122 : 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  cpu_write32(device, master, 0xFFFFFF88, 1);
  cpu_write32(device, master, 0xFFFFFF80, 0x02000000);
  cpu_write32(device, master, 0xFFFFFF84, 0x06000000);
  cpu_write32(device, master, 0xFFFFFFA0, 0x40);
  cpu_write32(device, master, 0xFFFFFFB0, 1);
  device.master_bus().write32(0x06000000, 0x89ABCDEF);
  write_main(device, 0xA15106, 1);
  cpu_write32(device, master, 0xFFFFFF8C, 0x5E01);

  device.master().step();
  CHECK(device.master().save().dmac.channels[0].tcr == 1);
  CHECK(device.master_bus().read32(0x06000000) == 0x89ABCDEF);
  write_main(device, 0xA15106, 0);
  REQUIRE(advance_until(device, [&] {
    return device.master().save().dmac.channels[0].tcr == 0;
  }));
  CHECK(device.master().save().dmac.channels[0].tcr == 0);
  CHECK(device.master_bus().read32(0x06000000) == 0x11223344);
}


TEST_CASE("X32 shared memory leases delay the peer and restore continuation",
          "[x32]")
{
  for (const bool sdram : {false, true}) {
    INFO((sdram ? "SDRAM" : "cartridge"));
    const uint32_t master_pc = sdram ? 0x06000000 : 0x02000000;
    const uint32_t slave_pc = master_pc + 0x100;
    std::vector<uint8_t> cartridge(0x400, 0);
    put16(cartridge, 0, 0xE101);
    put16(cartridge, 2, 0x0009);
    put16(cartridge, 0x100, 0xE505);
    put16(cartridge, 0x102, 0x0009);
    std::vector<uint8_t> master(0x400, 0);
    std::vector<uint8_t> slave(0x400, 0);
    put32(master, 0, master_pc);
    put32(master, 4, 0x06008000);
    put32(slave, 0, slave_pc);
    put32(slave, 4, 0x06008000);
    X32 device(cartridge, master, slave);
    device.power_on();
    if (sdram) {
      auto base = device.base_state();
      base.sdram[0] = 0xE1;
      base.sdram[1] = 0x01;
      base.sdram[2] = 0;
      base.sdram[3] = 0x09;
      base.sdram[0x100] = 0xE5;
      base.sdram[0x101] = 0x05;
      base.sdram[0x102] = 0;
      base.sdram[0x103] = 0x09;
      device.restore_base_state(base);
    }
    write_main(device, 0xA15100, 0x83);
    device.master().set_sr(0);
    device.slave().set_sr(0);
    REQUIRE(advance_until(device, [&] { return device.master().r(1) == 1; }));
    CHECK(device.slave().r(5) == 0);
    REQUIRE(advance_until(device, [&] { return bus_requester(device) == 1; }));
    CHECK(device.slave().pc() == slave_pc);
    CHECK(device.slave().r(5) == 0);

    const auto saved = serialize_x32_state(save_x32_state(device));
    const auto parsed = parse_x32_state(saved);
    REQUIRE(parsed);
    CHECK(parsed->base.bus_lease_owner == 0);
    CHECK(parsed->base.bus_lease_cycles != 0);
    X32 restored(cartridge, master, slave);
    restored.power_on();
    REQUIRE(restore_x32_state(restored, *parsed));
    CHECK(serialize_x32_state(save_x32_state(restored)) == saved);
    REQUIRE(advance_until(device, [&] { return device.slave().r(5) == 5; }));
    REQUIRE(
        advance_until(restored, [&] { return restored.slave().r(5) == 5; }));
    device.advance_mclk(3);
    restored.advance_mclk(3);
    // The master can execute the NOP in its fetched longword while the slave
    // owns the bus. Fetching the next longword must wait.
    CHECK(bus_owner(device) == 1);
    CHECK(device.master().pc() == master_pc + 4);
    CHECK(restored.master().pc() == master_pc + 4);
    CHECK(serialize_x32_state(save_x32_state(device)) ==
          serialize_x32_state(save_x32_state(restored)));
  }
}

TEST_CASE("X32 shared peripheral leases delay peers and restore continuation",
          "[x32]")
{
  constexpr std::array<uint32_t, 6> addresses{
      0x20004020, 0x20004030, 0x20004100, 0x20004200, 0x24000000, 0x20A15114,
  };
  for (const uint32_t address : addresses) {
    INFO(address);
    std::vector<uint8_t> cartridge;
    std::vector<uint8_t> master(0x400, 0);
    std::vector<uint8_t> slave(0x400, 0);
    put32(master, 0, 0x100);
    put32(master, 4, 0x06008000);
    put32(slave, 0, 0x100);
    put32(slave, 4, 0x06008000);
    for (uint32_t pc = 0x100; pc <= 0x108; pc += 2) {
      const uint16_t op = pc == 0x100 ? 0x2122 : 0x0009;
      put16(master, pc, op);
      put16(slave, pc, op);
    }
    X32 device(cartridge, master, slave);
    device.power_on();
    write_main(device, 0xA15100, 0x83);
    device.master().set_sr(0);
    device.slave().set_sr(0);
    device.master_bus().write16(0x20004000, 0x8000);
    device.master().set_r(1, address);
    device.master().set_r(2, address == 0x20004030 ? 0 : 0x12345678);
    device.slave().set_r(1, address + 4);
    device.slave().set_r(2, 0x23456789);
    device.master().step();
    device.slave().step();
    CHECK(device.master().pc() == 0x102);
    CHECK(device.slave().pc() == 0x100);

    const auto saved = serialize_x32_state(save_x32_state(device));
    const auto parsed = parse_x32_state(saved);
    REQUIRE(parsed);
    CHECK(parsed->base.bus_lease_owner == 0);
    CHECK(parsed->base.bus_lease_cycles != 0);
    X32 restored(cartridge, master, slave);
    restored.power_on();
    REQUIRE(restore_x32_state(restored, *parsed));
    CHECK(serialize_x32_state(save_x32_state(restored)) == saved);
    REQUIRE(
        advance_until(device, [&] { return device.slave().pc() >= 0x102; }));
    REQUIRE(advance_until(restored,
                          [&] { return restored.slave().pc() >= 0x102; }));
    CHECK(serialize_x32_state(save_x32_state(device)) ==
          serialize_x32_state(save_x32_state(restored)));
  }
}

TEST_CASE("X32 cache fills complete before releasing shared memory bus",
          "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x06000004);
  put32(master, 4, 0x06008000);
  put32(slave, 0, 0x06000100);
  put32(slave, 4, 0x06008000);
  X32 device(cartridge, master, slave);
  device.power_on();

  auto base_storage = std::make_unique<X32::BaseState>(device.base_state());
  auto &base = *base_storage;
  for (uint32_t address = 0; address < 16; address += 2) {
    base.sdram[address] = 0;
    base.sdram[address + 1] = 9;
  }
  base.sdram[0x100] = 0xE5;
  base.sdram[0x101] = 5;
  base.sdram[0x102] = 0;
  base.sdram[0x103] = 9;
  device.restore_base_state(base);
  write_main(device, 0xA15100, 0x83);
  auto configured = device.master().save();
  configured.cache.ccr = 1;
  device.master().restore(configured);
  device.master().set_sr(0);
  device.slave().set_sr(0);

  device.master().step();
  CHECK(device.master().pc() == 0x06000006);
  const auto filled = device.master().save().cache;
  REQUIRE(filled.entries[3][0].valid);
  for (size_t index = 0; index < 16; index++) {
    INFO(index);
    CHECK(filled.entries[3][0].data[index] == (index % 2 == 0 ? 0 : 9));
  }
  CHECK(bus_owner(device) == 0);
  CHECK(bus_lease_cycles(device) != 0);
  CHECK(device.slave().pc() == 0x06000100);
  CHECK(device.slave().r(5) == 0);
  CHECK_FALSE(device.slave_bus().can_access(0x06000100, false));

  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  CHECK(parsed->base.bus_lease_owner == 0);
  CHECK(parsed->base.bus_requester == 1);
  CHECK(parsed->master.cache.entries[3][0].valid);
  X32 restored(cartridge, master, slave);
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);

  CHECK(device.master().step() == 1);
  CHECK(restored.master().step() == 1);
  CHECK(device.master().pc() == 0x06000008);
  CHECK(restored.master().pc() == 0x06000008);
  REQUIRE(advance_until(device, [&] { return device.slave().r(5) == 5; }));
  REQUIRE(advance_until(restored, [&] { return restored.slave().r(5) == 5; }));
  device.advance_mclk(3);
  restored.advance_mclk(3);
  CHECK(serialize_x32_state(save_x32_state(device)) ==
        serialize_x32_state(save_x32_state(restored)));
}

TEST_CASE("X32 dynamic-memory leases include programmed precharge delays",
          "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  auto configured = device.master().save();
  configured.bsc.bcr1 = 1;
  configured.bsc.mcr = 0xA000;
  device.master().restore(configured);

  device.master_bus().write32(0x06000000, 0x11223344);
  CHECK(bus_lease_cycles(device) == 7);
  release_bus_lease(device);
  CHECK(device.master_bus().read32(0x06000000) == 0x11223344);
  CHECK(bus_lease_cycles(device) == 15);
}


TEST_CASE("X32 refresh waits for the bus cycle and restores recovery timing",
          "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  auto configured = device.master().save();
  configured.bsc.bcr1 = 1;
  configured.bsc.mcr = 0x0808;
  configured.bsc.refresh_pending = true;
  device.master().restore(configured);
  device.master_bus().read32(0x06000000);
  CHECK(bus_lease_cycles(device) != 0);
  CHECK_FALSE(device.slave_bus().can_access(0x06000000, false));

  REQUIRE(advance_until(
      device, [&] { return device.base_state().bus_refresh_cycles != 0; }));
  CHECK(device.base_state().bus_refresh_cycles == 5);
  CHECK(device.base_state().bus_refresh_owner == 0);
  CHECK(bus_owner(device) == 2);
  CHECK_FALSE(device.master_bus().can_access(0x06000000, false));
  CHECK_FALSE(device.slave_bus().can_access(0x06000000, false));

  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  X32 restored(cartridge, master, slave);
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);
  REQUIRE(advance_until(device, [&] {
    return device.slave_bus().can_access(0x06000000, false);
  }));
  REQUIRE(advance_until(restored, [&] {
    return restored.slave_bus().can_access(0x06000000, false);
  }));
  CHECK(device.base_state().bus_refresh_cycles == 0);
  CHECK(restored.base_state().bus_refresh_cycles == 0);
  CHECK(bus_owner(device) == 1);
  CHECK(bus_owner(restored) == 1);
  CHECK_FALSE(device.master().save().bsc.refresh_pending);
  CHECK(serialize_x32_state(save_x32_state(device)) ==
        serialize_x32_state(save_x32_state(restored)));
}


TEST_CASE("X32 self-refresh excludes SDRAM and retains the bus", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x8000);
  put16(master, 0x100, 0x0009);
  put16(slave, 0x100, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);

  CHECK(device.slave_bus().read32(0x06000000) == 0);
  REQUIRE(bus_lease_cycles(device) != 0);
  auto configured = device.master().save();
  configured.bsc.bcr1 = 1;
  configured.bsc.mcr = 0x0C;
  configured.bsc.refresh_pending = true;
  device.master().restore(configured);
  CHECK(device.master().self_refresh_active());
  CHECK(device.master().refresh_pending());
  CHECK(bus_owner(device) == 1);
  CHECK_FALSE(device.master_bus().can_access(0x06000000, false));
  CHECK_FALSE(device.slave_bus().can_access(0x26000000, false));
  CHECK_FALSE(device.master_bus().can_access(0x02000000, false));
  CHECK(device.base_state().bus_refresh_cycles == 0);

  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  X32 restored(cartridge, master, slave);
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);
  REQUIRE(advance_until(device, [&] {
    const auto &base = device.base_state();
    return base.bus_lease_cycles == 0 && base.bus_handoff_cycles == 0;
  }));
  REQUIRE(advance_until(restored, [&] {
    const auto &base = restored.base_state();
    return base.bus_lease_cycles == 0 && base.bus_handoff_cycles == 0;
  }));
  CHECK(bus_owner(device) == 0);
  CHECK(bus_owner(restored) == 0);
  CHECK(device.base_state().bus_refresh_cycles == 0);
  CHECK(restored.base_state().bus_refresh_cycles == 0);

  CHECK(device.master_bus().can_access(0x02000000, false));
  CHECK(restored.master_bus().can_access(0x02000000, false));
  CHECK_FALSE(device.slave_bus().can_access(0x02000000, false));
  CHECK_FALSE(restored.slave_bus().can_access(0x02000000, false));
  CHECK_FALSE(device.master_bus().can_access(0x06000000, false));
  CHECK_FALSE(restored.slave_bus().can_access(0x06000000, false));
  CHECK(serialize_x32_state(save_x32_state(device)) ==
        serialize_x32_state(save_x32_state(restored)));

  configured = device.master().save();
  configured.bsc.mcr = 0x08;
  configured.bsc.refresh_pending = false;
  device.master().restore(configured);
  configured = restored.master().save();
  configured.bsc.mcr = 0x08;
  configured.bsc.refresh_pending = false;
  restored.master().restore(configured);
  CHECK(device.master_bus().read32(0x06000000) == 0);
  CHECK(restored.master_bus().read32(0x06000000) == 0);
  REQUIRE(advance_until(device, [&] {
    return device.slave_bus().can_access(0x06000000, false);
  }));
  REQUIRE(advance_until(restored, [&] {
    return restored.slave_bus().can_access(0x06000000, false);
  }));
  CHECK(serialize_x32_state(save_x32_state(device)) ==
        serialize_x32_state(save_x32_state(restored)));
}


TEST_CASE("X32 self-refresh release delays commands and auto-refresh", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x8000);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x8000);
  put16(master, 0x100, 0x2122);
  put16(master, 0x102, 0x0009);
  put16(slave, 0x100, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  auto configured = device.master().save();
  configured.bsc.bcr1 = 1;
  configured.bsc.mcr = 0x0C;
  configured.bsc.refresh_pending = true;
  device.master().restore(configured);

  cpu_write32(device, master, 0xFFFFFFEC, 0xA55A0008);
  CHECK((device.master().save().bsc.mcr & 0x0C) == 0x08);
  CHECK(device.master().self_refresh_release_cycles() > 0);
  CHECK(device.master().self_refresh_release_cycles() < 3);
  CHECK_FALSE(device.master_bus().can_access(0x06000000, false));
  CHECK(device.base_state().bus_refresh_cycles == 0);

  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  CHECK(parsed->master.bsc.self_refresh_release ==
        device.master().self_refresh_release_cycles());
  X32 restored(cartridge, master, slave);
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);
  CHECK_FALSE(restored.master_bus().can_access(0x26000000, false));

  REQUIRE(advance_until(device, [&] {
    return device.master().self_refresh_release_cycles() == 0;
  }));
  REQUIRE(advance_until(restored, [&] {
    return restored.master().self_refresh_release_cycles() == 0;
  }));
  CHECK(device.master().refresh_pending());
  CHECK(restored.master().refresh_pending());
  CHECK(device.base_state().bus_refresh_cycles == 0);
  CHECK(restored.base_state().bus_refresh_cycles == 0);
  REQUIRE(advance_until(
      device, [&] { return device.base_state().bus_refresh_cycles != 0; }));
  REQUIRE(advance_until(
      restored, [&] { return restored.base_state().bus_refresh_cycles != 0; }));
  CHECK(device.base_state().bus_refresh_owner == 0);
  CHECK(restored.base_state().bus_refresh_owner == 0);
  CHECK(serialize_x32_state(save_x32_state(device)) ==
        serialize_x32_state(save_x32_state(restored)));
}


TEST_CASE("X32 idle shared-bus requests wait for BACK and drive phases",
          "[x32]")
{
  for (const bool master : {true, false}) {
    std::vector<uint8_t> cartridge;
    std::vector<uint8_t> master_boot(0x400, 0);
    std::vector<uint8_t> slave_boot(0x400, 0);
    put32(master_boot, 4, 0x06008000);
    put32(slave_boot, 4, 0x06008000);
    put32(master_boot, 0, master ? 0x06000000 : 0x100);
    put32(slave_boot, 0, master ? 0x100 : 0x06000000);
    put16(master_boot, 0x100, 0x0009);
    put16(slave_boot, 0x100, 0x0009);
    X32 device(cartridge, master_boot, slave_boot);
    device.power_on();
    auto base = device.base_state();
    base.sdram[0] = master ? 0xE1 : 0xE5;
    base.sdram[1] = master ? 1 : 5;
    base.sdram[2] = 0;
    base.sdram[3] = 0x09;
    device.restore_base_state(base);
    write_main(device, 0xA15100, 0x83);
    auto &cpu = master ? device.master() : device.slave();
    auto &bus = master ? device.master_bus() : device.slave_bus();
    auto &peer = master ? device.slave_bus() : device.master_bus();

    REQUIRE(advance_until(device, [&] { return bus_handoff(device) == 1; }));
    CHECK(cpu.pc() == 0x06000000);
    CHECK(bus_owner(device) == 2);
    CHECK(bus_requester(device) == (master ? 0 : 1));
    CHECK(bus_lease_cycles(device) == 0);
    CHECK_FALSE(bus.can_access(0x06000000, false));
    CHECK_FALSE(peer.can_access(0x06000000, false));

    REQUIRE(advance_until(device, [&] { return bus_handoff(device) == 2; }));
    CHECK(bus_owner(device) == (master ? 0 : 1));
    CHECK(bus.can_access(0x06000000, false));
    CHECK_FALSE(peer.can_access(0x06000000, false));
    REQUIRE(advance_until(device, [&] { return bus_handoff(device) == 0; }));
    REQUIRE(advance_until(device, [&] { return cpu.pc() != 0x06000000; }));
    CHECK(cpu.pc() == 0x06000002);
    CHECK(cpu.r(master ? 1 : 5) == (master ? 1u : 5u));
    CHECK(bus_owner(device) == (master ? 0 : 1));
    CHECK(bus_lease_cycles(device) != 0);
  }
}


TEST_CASE("X32 BREQ BACK handoff exposes half-clock grant phases", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x06008000);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x06008000);
  for (uint32_t pc = 0x100; pc <= 0x108; pc += 2) {
    put16(master, pc, 0x0009);
    put16(slave, pc, 0x0009);
  }
  auto device = std::make_unique<X32>(cartridge, master, slave);
  device->power_on();
  write_main(*device, 0xA15100, 0x83);
  device->master().set_sr(0);
  device->slave().set_sr(0);
  CHECK(device->master_bus().read32(0x06000000) == 0);
  CHECK_FALSE(device->slave_bus().can_access(0x06000000, false));
  const uint32_t lease = bus_lease_cycles(*device);
  REQUIRE(lease > 3);
  device->advance_mclk(7);
  CHECK(bus_lease_cycles(*device) == lease - 3);
  REQUIRE(advance_until(*device, [&] { return bus_handoff(*device) == 1; }));
  CHECK(bus_lease_cycles(*device) == 0);
  CHECK(bus_owner(*device) == 2);
  CHECK(bus_requester(*device) == 1);
  CHECK(bus_handoff(*device) == 1);
  CHECK_FALSE(device->master_bus().can_access(0x06000000, false));
  CHECK_FALSE(device->slave_bus().can_access(0x06000000, false));

  const auto saved = serialize_x32_state(save_x32_state(*device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  CHECK(parsed->base.bus_requester == 1);
  CHECK(parsed->base.bus_handoff_cycles == 1);
  auto restored = std::make_unique<X32>(cartridge, master, slave);
  restored->power_on();
  REQUIRE(restore_x32_state(*restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(*restored)) == saved);
  REQUIRE(advance_until(*device, [&] { return bus_handoff(*device) == 2; }));
  REQUIRE(
      advance_until(*restored, [&] { return bus_handoff(*restored) == 2; }));
  CHECK(bus_owner(*device) == 1);
  CHECK(device->slave_bus().can_access(0x06000000, false));
  CHECK(restored->slave_bus().can_access(0x06000000, false));
  CHECK_FALSE(device->master_bus().can_access(0x06000000, false));
  CHECK_FALSE(restored->master_bus().can_access(0x06000000, false));
  CHECK(serialize_x32_state(save_x32_state(*device)) ==
        serialize_x32_state(save_x32_state(*restored)));
  const auto driving_saved = serialize_x32_state(save_x32_state(*device));
  const auto driving_parsed = parse_x32_state(driving_saved);
  REQUIRE(driving_parsed);
  auto driving = std::make_unique<X32>(cartridge, master, slave);
  driving->power_on();
  REQUIRE(restore_x32_state(*driving, *driving_parsed));
  CHECK(bus_handoff(*driving) == 2);
  CHECK(bus_owner(*driving) == 1);
  CHECK(driving->slave_bus().can_access(0x06000000, false));
  CHECK(serialize_x32_state(save_x32_state(*driving)) == driving_saved);
  REQUIRE(advance_until(*device, [&] { return bus_handoff(*device) == 0; }));
  REQUIRE(
      advance_until(*restored, [&] { return bus_handoff(*restored) == 0; }));
  CHECK(device->slave_bus().read32(0x06000000) == 0);
  CHECK(restored->slave_bus().read32(0x06000000) == 0);
  REQUIRE(advance_until(*device, [&] { return bus_handoff(*device) == 1; }));
  REQUIRE(
      advance_until(*restored, [&] { return bus_handoff(*restored) == 1; }));
  CHECK(bus_requester(*device) == 0);
  CHECK(bus_requester(*restored) == 0);
  REQUIRE(advance_until(*device, [&] { return bus_handoff(*device) == 2; }));
  REQUIRE(
      advance_until(*restored, [&] { return bus_handoff(*restored) == 2; }));
  CHECK(bus_owner(*device) == 0);
  CHECK(bus_owner(*restored) == 0);
  CHECK(device->master_bus().can_access(0x06000000, false));
  CHECK(restored->master_bus().can_access(0x06000000, false));
  CHECK(serialize_x32_state(save_x32_state(*device)) ==
        serialize_x32_state(save_x32_state(*restored)));
}


TEST_CASE("X32 peer bus lease blocks DMAC without changing its transfer",
          "[x32]")
{
  std::vector<uint8_t> cartridge(0x400, 0);
  put32(cartridge, 0, 0x11223344);
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x06008000);
  put32(slave, 0, 0x100);
  put32(slave, 4, 0x06008000);
  for (uint32_t address = 0x100; address <= 0x110; address += 2) {
    put16(master, address, 0x0009);
    put16(slave, address, address <= 0x10A ? 0x2122 : 0x0009);
  }
  X32 device(cartridge, master, slave);
  device.power_on();
  write_main(device, 0xA15100, 0x83);
  device.master().set_sr(0);
  device.slave().set_sr(0);
  const auto write_slave_register = [&](uint32_t address, uint32_t value) {
    device.slave().set_r(1, address);
    device.slave().set_r(2, value);
    device.slave().step();
  };
  write_slave_register(0xFFFFFF88, 1);
  write_slave_register(0xFFFFFF80, 0x02000000);
  write_slave_register(0xFFFFFF84, 0x06000000);
  write_slave_register(0xFFFFFFA0, 0x40);
  write_slave_register(0xFFFFFFB0, 1);
  device.master_bus().write32(0x06000000, 0x89ABCDEF);
  write_slave_register(0xFFFFFF8C, 0x5E01);

  CHECK(device.master_bus().read32(0x06000000) == 0x89ABCDEF);
  CHECK(device.slave().step() == 1);
  CHECK(device.slave().step() == 1);
  CHECK(device.slave().save().dmac.channels[0].tcr == 1);
  CHECK(device.master_bus().read32(0x06000000) == 0x89ABCDEF);
  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  CHECK(parsed->slave.dmac.channels[0].tcr == 1);
  CHECK(parsed->base.bus_lease_owner == 0);
  X32 restored(cartridge, master, slave);
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);

  REQUIRE(advance_until(
      device, [&] { return device.slave().save().dmac.channels[0].tcr == 0; }));
  REQUIRE(advance_until(restored, [&] {
    return restored.slave().save().dmac.channels[0].tcr == 0;
  }));
  CHECK(device.slave_bus().read32(0x06000000) == 0x11223344);
  CHECK(restored.slave_bus().read32(0x06000000) == 0x11223344);
  device.advance_mclk(3);
  restored.advance_mclk(3);
  CHECK(serialize_x32_state(save_x32_state(device)) ==
        serialize_x32_state(save_x32_state(restored)));
}


TEST_CASE("X32 state preserves pending NMI and the DMA halt flag", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x06008000);
  put32(master, 0x2C, 0x300);
  put16(master, 0x100, 0x0009);
  X32 device(cartridge, master, slave);
  device.power_on();
  device.master().set_sr(0x30);
  device.master().request_nmi();

  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  CHECK(parsed->master.pending_vector == 11);
  CHECK(parsed->master.pending_level == 16);
  X32 restored(cartridge, master, slave);
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);
  CHECK(restored.master().step() == 15);
  CHECK(restored.master().pc() == 0x300);
  CHECK(restored.master().sr() == 0xF0);
  CHECK(restored.master().r(15) == 0x06007FF8);
  CHECK(restored.master_bus().read32(0x06007FF8) == 0x100);
  CHECK(restored.master_bus().read32(0x06007FFC) == 0x30);
  CHECK((restored.master().save().dmac.dmaor & 2) != 0);
}


TEST_CASE("X32 interrupt and SCI state tails load legacy payloads", "[x32]")
{
  std::vector<uint8_t> cartridge;
  std::vector<uint8_t> master(0x400, 0);
  std::vector<uint8_t> slave(0x400, 0);
  put32(master, 0, 0x100);
  put32(master, 4, 0x06008000);
  auto device_storage = std::make_unique<X32>(cartridge, master, slave);
  X32 &device = *device_storage;
  device.power_on();
  auto configured_storage =
      std::make_unique<Sh2::SavedState>(device.master().save());
  auto &configured = *configured_storage;
  configured.intc.icr = 0x0101;
  configured.intc.irl_level = 8;
  configured.intc.irl_vector = 0x55;
  configured.dmac.module_pending[0] = true;
  configured.cache.ccr = 1;
  configured.cache.entries[0][0].data[0] = 0x5A;
  configured.load_destination = 1;
  configured.load_register = 3;
  configured.multiplier = 2;
  configured.multiplier_gap = 1;
  configured.fetch_valid = 1;
  configured.fetch_address = 0x100;
  configured.fetch_data = 0x00090009;
  configured.write_buffer = 4;
  configured.interrupt_block = 1;
  configured.irl_delay = 4;
  configured.fetch_ahead[0] = {1, 0x108, 0x00090009};
  configured.fetch_ahead[1] = {1, 0x10C, 0x00090009};
  configured.bsc.bcr1 = 0x0123;
  configured.bsc.bcr2 = 0x00A8;
  configured.bsc.wcr = 0x1234;
  configured.bsc.mcr = 0x8008;
  configured.bsc.rtcsr = 0x48;
  configured.bsc.rtcnt = 3;
  configured.bsc.rtcor = 4;
  configured.bsc.read_cmf = 1;
  configured.bsc.clock_accumulator = 15;
  configured.bsc.refresh_pending = true;
  configured.bsc.last_area = 2;
  configured.bsc.last_read = 1;
  configured.bsc.access_gap = 1;
  device.master().restore(configured);
  auto base_storage = std::make_unique<X32::BaseState>();
  auto &base = *base_storage;
  base.clock_accumulator = 5;
  device.restore_base_state(base);
  CHECK(device.master_bus().read32(0x06000000) == 0);

  const auto saved = serialize_x32_state(save_x32_state(device));
  const auto parsed = parse_x32_state(saved);
  REQUIRE(parsed);
  CHECK(parsed->master.intc.icr == 0x0101);
  CHECK(parsed->master.intc.irl_level == 8);
  CHECK(parsed->master.intc.irl_vector == 0x55);
  CHECK(parsed->master.dmac.module_pending[0]);
  CHECK(parsed->master.cache.entries[0][0].data[0] == 0x5A);
  CHECK(parsed->master.fetch_ahead[0].valid == 1);
  CHECK(parsed->master.fetch_ahead[0].address == 0x108);
  CHECK(parsed->master.fetch_ahead[1].data == 0x00090009);
  CHECK(parsed->master.interrupt_block == 1);
  CHECK(parsed->slave.interrupt_block == 0);
  CHECK(parsed->master.irl_delay == 4);
  CHECK(parsed->slave.irl_delay == 0);
  CHECK(parsed->base.clock_accumulator == 5);
  CHECK(parsed->base.sh2_half == 0);
  CHECK(parsed->master.bsc.bcr1 == 0x0123);
  CHECK(parsed->master.bsc.wcr == 0x1234);
  CHECK(parsed->master.bsc.rtcsr == 0x48);
  CHECK(parsed->master.bsc.refresh_pending);
  auto restored_storage = std::make_unique<X32>(cartridge, master, slave);
  X32 &restored = *restored_storage;
  restored.power_on();
  REQUIRE(restore_x32_state(restored, *parsed));
  CHECK(serialize_x32_state(save_x32_state(restored)) == saved);

  auto without_irl_delay = saved;
  without_irl_delay.resize(without_irl_delay.size() - 2);
  const auto irl_delay_legacy = parse_x32_state(without_irl_delay);
  REQUIRE(irl_delay_legacy);
  CHECK(irl_delay_legacy->master.irl_delay == 0);
  CHECK(irl_delay_legacy->slave.irl_delay == 0);

  auto without_interrupt_block = saved;
  without_interrupt_block.resize(without_interrupt_block.size() - 4);
  const auto interrupt_block_legacy = parse_x32_state(without_interrupt_block);
  REQUIRE(interrupt_block_legacy);
  CHECK(interrupt_block_legacy->master.interrupt_block == 0);
  CHECK(interrupt_block_legacy->slave.interrupt_block == 0);

  auto without_release = saved;
  without_release.resize(without_release.size() - 6);
  const auto release_legacy = parse_x32_state(without_release);
  REQUIRE(release_legacy);
  CHECK(release_legacy->master.bsc.self_refresh_release == 0);
  CHECK(release_legacy->master.bsc.last_area == 2);

  auto without_idle = saved;
  without_idle.resize(without_idle.size() - 12);
  const auto idle_legacy = parse_x32_state(without_idle);
  REQUIRE(idle_legacy);
  CHECK(idle_legacy->master.bsc.wcr == 0x1234);
  CHECK(idle_legacy->master.bsc.last_area == 4);
  CHECK(idle_legacy->master.bsc.last_read == 0);
  CHECK(idle_legacy->master.bsc.access_gap == 2);

  auto legacy = saved;
  legacy.resize(legacy.size() - 8330);
  const auto legacy_parsed = parse_x32_state(legacy);
  REQUIRE(legacy_parsed);
  CHECK(legacy_parsed->master.intc.icr == 0x8000);
  CHECK(legacy_parsed->master.intc.irl_level == 0);
  CHECK(legacy_parsed->master.intc.irl_vector == 0);
  CHECK_FALSE(legacy_parsed->master.dmac.module_pending[0]);
  CHECK_FALSE(legacy_parsed->master.dmac.module_pending[1]);
  CHECK(legacy_parsed->master.cache.entries[0][0].data[0] == 0);
  CHECK(legacy_parsed->master.load_destination == 0);
  CHECK(legacy_parsed->master.multiplier == 0);
  CHECK(legacy_parsed->master.multiplier_gap == 0);
  CHECK(legacy_parsed->master.fetch_valid == 0);
  CHECK(legacy_parsed->master.write_buffer == 0);
  CHECK(legacy_parsed->master.interrupt_block == 0);
  CHECK(legacy_parsed->master.irl_delay == 0);
  CHECK_FALSE(legacy_parsed->master.fetch_ahead[0].valid);
  CHECK_FALSE(legacy_parsed->master.fetch_ahead[1].valid);
  CHECK(legacy_parsed->master.bsc.bcr1 == 0x03F0);
  CHECK(legacy_parsed->master.bsc.bcr2 == 0x00FC);
  CHECK(legacy_parsed->master.bsc.wcr == 0xAAFF);
  CHECK_FALSE(legacy_parsed->master.bsc.refresh_pending);
  CHECK(legacy_parsed->master.bsc.last_area == 4);
  CHECK(legacy_parsed->master.bsc.last_read == 0);
  CHECK(legacy_parsed->master.bsc.access_gap == 2);
  CHECK(legacy_parsed->master.bsc.self_refresh_release == 0);
  CHECK(legacy_parsed->base.bus_lease_cycles == 0);
  CHECK(legacy_parsed->base.bus_lease_owner == 2);
  CHECK(legacy_parsed->base.bus_requester == 2);
  CHECK(legacy_parsed->base.bus_handoff_cycles == 0);
  auto legacy_device = std::make_unique<X32>(cartridge, master, slave);
  legacy_device->power_on();
  REQUIRE(restore_x32_state(*legacy_device, *legacy_parsed));
  CHECK(legacy_device->master().save().intc.icr == 0x8000);
  CHECK_FALSE(legacy_device->master().save().dmac.module_pending[0]);

  auto without_cache_data = saved;
  without_cache_data.resize(without_cache_data.size() - 8317);
  const auto cache_legacy = parse_x32_state(without_cache_data);
  REQUIRE(cache_legacy);
  CHECK(cache_legacy->master.intc.irl_vector == 0x55);
  CHECK(cache_legacy->master.cache.entries[0][0].data[0] == 0);
  CHECK(cache_legacy->master.load_destination == 0);
  CHECK(cache_legacy->master.multiplier == 0);
  CHECK(cache_legacy->master.multiplier_gap == 0);
  CHECK(cache_legacy->master.fetch_valid == 0);
  CHECK(cache_legacy->master.write_buffer == 0);

  auto without_refresh = saved;
  without_refresh.resize(without_refresh.size() - 17);
  const auto refresh_legacy = parse_x32_state(without_refresh);
  REQUIRE(refresh_legacy);
  CHECK(refresh_legacy->base.bus_refresh_cycles == 0);
  CHECK(refresh_legacy->base.bus_refresh_owner == 2);
  CHECK(refresh_legacy->master.bsc.refresh_pending);

  auto without_bsc = saved;
  without_bsc.resize(without_bsc.size() - 47);
  const auto bsc_legacy = parse_x32_state(without_bsc);
  REQUIRE(bsc_legacy);
  CHECK(bsc_legacy->master.bsc.bcr1 == 0x03F0);
  CHECK(bsc_legacy->master.bsc.wcr == 0xAAFF);
  CHECK_FALSE(bsc_legacy->master.bsc.refresh_pending);
  CHECK(bsc_legacy->base.clock_accumulator == 5);

  auto without_subclock = saved;
  without_subclock.resize(without_subclock.size() - 48);
  const auto subclock_legacy = parse_x32_state(without_subclock);
  REQUIRE(subclock_legacy);
  CHECK(subclock_legacy->base.clock_accumulator == 3);
  CHECK(subclock_legacy->base.sh2_half == 1);
  CHECK(subclock_legacy->master.fetch_ahead[0].valid == 1);

  auto without_split_fetches = saved;
  without_split_fetches.resize(without_split_fetches.size() - 84);
  const auto split_fetch_legacy = parse_x32_state(without_split_fetches);
  REQUIRE(split_fetch_legacy);
  CHECK_FALSE(split_fetch_legacy->master.fetch_ahead[0].valid);
  CHECK_FALSE(split_fetch_legacy->master.fetch_ahead[1].valid);
  CHECK(split_fetch_legacy->base.bus_handoff_cycles == 0);

  auto without_handshake = saved;
  without_handshake.resize(without_handshake.size() - 86);
  const auto handshake_legacy = parse_x32_state(without_handshake);
  REQUIRE(handshake_legacy);
  CHECK(handshake_legacy->base.bus_lease_cycles == 12);
  CHECK(handshake_legacy->base.bus_lease_owner == 0);
  CHECK(handshake_legacy->base.bus_requester == 2);
  CHECK(handshake_legacy->base.bus_handoff_cycles == 0);
}
