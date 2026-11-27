/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "core/machine.hpp"
#include "core/state_files.hpp"
#include "segacd/firmware.hpp"
#include "segacd/state.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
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

Machine make_machine()
{
  return Machine(std::make_unique<NullAudio>(), std::make_unique<NullVideo>(),
                 std::make_shared<NullLogger>());
}

void write16(std::vector<uint8_t> &memory, uint32_t addr, uint16_t value)
{
  memory[addr] = (uint8_t)(value >> 8);
  memory[addr + 1] = (uint8_t)value;
}

void write32(std::vector<uint8_t> &memory, uint32_t addr, uint32_t value)
{
  write16(memory, addr, (uint16_t)(value >> 16));
  write16(memory, addr + 2, (uint16_t)value);
}

std::vector<uint8_t> make_bios()
{
  std::vector<uint8_t> bios(SegaCdFirmwareImage::kSize, 0);
  write32(bios, 0, 0x00FF0000);
  write32(bios, 4, 0x00000100);
  std::copy_n("SEGA", 4, bios.begin() + 0x100);
  write16(bios, 0x100, 0x60FE);
  return bios;
}

SegaCdDisc make_disc(const std::filesystem::path &root, uint8_t value)
{
  std::filesystem::create_directories(root);
  SegaCdSector sector{};
  sector.fill(value);
  std::ofstream bin{root / "disc.bin", std::ios::binary | std::ios::trunc};
  REQUIRE(bin.good());
  bin.write(reinterpret_cast<const char *>(sector.data()),
            (std::streamsize)sector.size());
  bin.close();
  std::ofstream cue{root / "game.cue", std::ios::binary | std::ios::trunc};
  REQUIRE(cue.good());
  cue << "FILE \"disc.bin\" BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n";
  cue.close();
  auto disc = SegaCdDisc::load_cue(root / "game.cue");
  REQUIRE(disc);
  return std::move(*disc);
}

void load_bios(Machine &machine, std::unique_ptr<SegaCd> cd)
{
  machine.attach_sega_cd(std::move(cd));
  REQUIRE(machine.load_rom_mem(make_bios(), "bios.bin"));
  machine.run_frame();
}

class BatteryDirectory {
public:
  BatteryDirectory()
  {
    if (const char *old = std::getenv("XDG_DATA_HOME")) {
      m_had_old = true;
      m_old = old;
    }
    m_path = std::filesystem::absolute("test_segacd_battery_files");
    std::filesystem::create_directories(m_path);
    setenv("XDG_DATA_HOME", m_path.c_str(), 1);
  }
  ~BatteryDirectory()
  {
    if (m_had_old)
      setenv("XDG_DATA_HOME", m_old.c_str(), 1);
    else
      unsetenv("XDG_DATA_HOME");
    std::error_code ec;
    std::filesystem::remove_all(m_path, ec);
  }

private:
  std::filesystem::path m_path;
  std::string m_old;
  bool m_had_old = false;
};

}  // namespace

TEST_CASE("Sega CD aggregate state preserves in-flight devices byte for byte",
          "[sega_cd][state]")
{
  SegaCd cd({}, 12500000);
  cd.power_on();
  cd.word_ram()[0x20] = 0xAB;
  cd.sub_cpu().bus().program_ram()[0x40] = 0xCD;

  SegaCdSector sector{};
  for (size_t i = 0; i < sector.size(); i++)
    sector[i] = (uint8_t)i;
  REQUIRE(cd.cdc().push_sector(sector));
  REQUIRE(cd.cdc().start_dma(SegaCdCdcDmaTarget::ProgramRam, 0x100, 32));

  SegaCdAsicConfig asic;
  asic.source = std::span<const uint8_t>(cd.word_ram()).first(4);
  asic.destination = cd.word_ram();
  asic.source_width = 2;
  asic.source_height = 2;
  asic.destination_width = 2;
  asic.destination_height = 2;
  asic.destination_offset = 0x100;
  REQUIRE(cd.asic().start(asic));

  cd.pcm().wave_ram()[0] = 42;
  SegaCdPcmChannelConfig channel;
  channel.end = 1;
  channel.loop = true;
  REQUIRE(cd.pcm().configure(0, channel));
  cd.sub_bus_port().write(0xFF8002, 5, true, true);

  const auto original = serialize_segacd_state(save_segacd_state(cd));
  auto parsed = parse_segacd_state(original);
  REQUIRE(parsed);

  SegaCd restored({}, 12500000);
  restored.power_on();
  REQUIRE(restore_segacd_state(restored, *parsed));
  const auto round_trip = serialize_segacd_state(save_segacd_state(restored));
  CHECK(round_trip == original);
  CHECK(restored.word_ram()[0x20] == 0xAB);
  CHECK(restored.sub_cpu().bus().program_ram()[0x40] == 0xCD);
  CHECK(restored.cdc().dma_remaining() == 32);
  CHECK(restored.asic().pixels_remaining() == 4);
  CHECK(restored.pcm().wave_ram()[0] == 42);
  CHECK(restored.base_state().word_ram_mode_1m);
}

TEST_CASE("Sega CD boot-control state restores banking and deferred reset",
          "[sega_cd][state]")
{
  // The aggregate includes RAM; keep two machines off the ASan test stack.
  auto original_cd = std::make_unique<SegaCd>();
  auto &cd = *original_cd;
  cd.power_on();
  cd.main_bus().write(0xA12002, 0x0182, true, true);
  cd.main_bus().write(0xA12000, 3, false, true);
  auto ram = cd.sub_cpu().bus().program_ram();
  ram[1] = 7;  // SSP $00070000, PC $00000100
  ram[6] = 1;
  ram[0x100] = 0x60;
  ram[0x101] = 0xFE;
  const auto payload = serialize_segacd_state(save_segacd_state(cd));
  auto parsed = parse_segacd_state(payload);
  REQUIRE(parsed);
  CHECK(parsed->base.program_ram_bank == 2);
  CHECK(parsed->base.write_protect == 1);
  CHECK(parsed->base.word_ram_dmna);
  CHECK(parsed->base.sub_reset_pending);

  auto restored_cd = std::make_unique<SegaCd>();
  auto &restored = *restored_cd;
  restored.power_on();
  REQUIRE(restore_segacd_state(restored, *parsed));
  CHECK(serialize_segacd_state(save_segacd_state(restored)) == payload);
  restored.main_bus().write(0xA12000, 1, false, true);
  CHECK(restored.sub_cpu().cpu().pc() == 0x100);
  CHECK(restored.sub_cpu().cpu().a(7) == 0x70000);
  cd.main_bus().write(0xA12000, 1, false, true);
  cd.advance_mclk(321);
  restored.advance_mclk(321);
  CHECK(serialize_segacd_state(save_segacd_state(restored)) ==
        serialize_segacd_state(save_segacd_state(cd)));
  restored.sub_cpu().bus().write(0x100, 0, true, true);
  CHECK(restored.sub_cpu().bus().program_ram()[0x100] == 0x60);

  // The old SCD0 payload ends before the four-byte boot-control extension.
  auto legacy = parse_segacd_state(
      std::span(payload).first(payload.size() - kSegaCdRegisterStateBytes - 4));
  REQUIRE(legacy);
  CHECK(legacy->base.program_ram_bank == 0);
  CHECK(legacy->base.write_protect == 0);
  CHECK_FALSE(legacy->base.sub_reset_pending);
  for (size_t tail = 1; tail < 4; tail++)
    CHECK_FALSE(parse_segacd_state(std::span(payload).first(
        payload.size() - kSegaCdRegisterStateBytes - 4 + tail)));
  parsed->base.program_ram_bank = 4;
  CHECK_FALSE(restore_segacd_state(restored, *parsed));
}

TEST_CASE("Machine Sega CD state round trip is byte identical",
          "[sega_cd][state]")
{
  const std::filesystem::path path{"test_segcd_roundtrip.gst"};
  auto machine = make_machine();
  load_bios(machine, std::make_unique<SegaCd>());
  machine.sega_cd_debug()->word_ram()[0x55] = 0xFF;
  auto original = machine.capture_state();
  REQUIRE(original);

  REQUIRE(machine.save_state(path.string()));
  machine.sega_cd_debug()->word_ram()[0x55] = 0;
  REQUIRE(machine.load_state(path.string()));
  auto restored = machine.capture_state();
  REQUIRE(restored);
  CHECK(*restored == *original);
  CHECK(machine.sega_cd_debug()->word_ram()[0x55] == 0xFF);
  std::filesystem::remove(path);
}

TEST_CASE("Sega CD state rejects a different disc without applying state",
          "[sega_cd][state]")
{
  BatteryDirectory directory;
  const std::filesystem::path root{"test_segcd_identity_files"};
  const std::filesystem::path path{"test_segcd_identity.gst"};
  auto first = make_machine();
  load_bios(first, std::make_unique<SegaCd>(make_disc(root / "first", 0x11),
                                            12500000));
  first.sega_cd_debug()->word_ram()[0x60] = 0x77;
  REQUIRE(first.save_state(path.string()));

  auto second = make_machine();
  load_bios(second, std::make_unique<SegaCd>(make_disc(root / "second", 0x22),
                                             12500000));
  second.sega_cd_debug()->word_ram()[0x60] = 0x33;
  auto result = second.load_state(path.string());
  REQUIRE_FALSE(result);
  CHECK(result.error() == StateError::WrongRom);
  CHECK(second.sega_cd_debug()->word_ram()[0x60] == 0x33);
  REQUIRE(first.save_state_slot(0));
  REQUIRE(second.save_state_slot(0));
  first.sega_cd_debug()->word_ram()[0x60] = 0;
  REQUIRE(first.load_state_slot(0));
  CHECK(first.sega_cd_debug()->word_ram()[0x60] == 0x77);
  REQUIRE(second.load_state_slot(0));
  CHECK(second.sega_cd_debug()->word_ram()[0x60] == 0x33);

  const auto legacy = state_slot_file(state_fnv1a64(make_bios()), 1);
  REQUIRE(first.save_state(legacy.string()));
  CHECK(first.state_slot_date(1) != 0);
  REQUIRE(first.load_state_slot(1));
  CHECK(second.state_slot_date(1) == 0);
  auto missing = second.load_state_slot(1);
  REQUIRE_FALSE(missing);
  CHECK(missing.error() == StateError::NoSlot);

  std::filesystem::remove(path);
  std::filesystem::remove_all(root);
}

TEST_CASE("Sega CD hardware registers and partial transfers resume identically",
          "[sega_cd][state]")
{
  auto source = std::make_unique<SegaCd>(SegaCdDisc{}, 12500000);
  source->power_on();
  auto &sub = source->sub_bus_port();
  source->main_bus().write(0xA12010, 0x1234, true, true);
  source->main_bus().write(0xA12006, 0x4321, true, true);
  source->main_bus().write(0xA1200E, 0xAB00, true, false);
  sub.write(0xFF800E, 0xCD, false, true);
  sub.write(0xFE3FFE, 0x42, false, true);
  sub.write(0xFF8030, 3, false, true);
  sub.write(0xFF8032, 0x3E, false, true);
  sub.write(0xFF8036, 4, false, true);
  sub.write(0xFF8034, 0, true, true);
  sub.write(0xFF000E, 0xC0, false, true);
  sub.write(0xFF0000, 0xFF, false, true);
  sub.write(0xFF0002, 0x11, false, true);
  sub.write(0xFF0006, 8, false, true);
  sub.write(0xFF2000, 0x81, false, true);
  sub.write(0xFF0010, 0xFE, false, true);

  auto &cdc = source->cdc();
  cdc.write_mode(0x0500, true, true);
  auto reg = [&](uint8_t index, uint8_t value) {
    cdc.write_mode(index, false, true);
    cdc.write_register(value);
  };
  reg(1, 0x62);
  reg(10, 0x84);
  SegaCdSector sector{};
  sector[16] = 0xA5;
  cdc.decode_sector(sector, 0);
  reg(2, 31);
  reg(3, 0);
  reg(4, (2352 + 4) & 255);
  reg(5, (2352 + 4) >> 8);
  cdc.set_dma_address(0x100);
  reg(6, 0);

  sub.write(0xFF8062, 8, true, true);
  sub.write(0xFF8064, 2, true, true);
  sub.write(0xFF8066, 0x4000, true, true);
  source->advance_mclk(16);
  REQUIRE(source->asic().stamp_busy());
  REQUIRE(source->cdc().save().registers.transferring);
  const auto payload = serialize_segacd_state(save_segacd_state(*source));
  const auto parsed = parse_segacd_state(payload);
  REQUIRE(parsed);
  auto restored = std::make_unique<SegaCd>(SegaCdDisc{}, 12500000);
  restored->power_on();
  REQUIRE(restore_segacd_state(*restored, *parsed));
  CHECK(serialize_segacd_state(save_segacd_state(*restored)) == payload);
  source->advance_mclk(2000);
  restored->advance_mclk(2000);
  CHECK(serialize_segacd_state(save_segacd_state(*restored)) ==
        serialize_segacd_state(save_segacd_state(*source)));
  CHECK(restored->sub_cpu().bus().program_ram()[0x800] == 0xA5);
  uint16_t value = 0;
  restored->sub_bus_port().read(0xFE3FFE, true, true, &value);
  CHECK(value == 0xFF42);
  REQUIRE(restored->main_bus().read_vector_override(0x72, &value));
  CHECK(value == 0x4321);

  for (size_t missing : {size_t{1}, size_t{8}, kSegaCdRegisterStateBytes - 1})
    CHECK_FALSE(
        parse_segacd_state(std::span(payload).first(payload.size() - missing)));
}

TEST_CASE("Sega CD battery RAM survives a machine replacement and cold boot",
          "[sega_cd][backup][state]")
{
  BatteryDirectory directory;
  {
    auto machine = make_machine();
    load_bios(machine, std::make_unique<SegaCd>());
    auto &sub = machine.sega_cd_debug()->sub_bus_port();
    sub.write(0xFE0000, 0xAB, false, true);
    sub.write(0xFE3FFE, 0xCD, false, true);
    REQUIRE(machine.save_sram());
    CHECK_FALSE(machine.sega_cd_debug()->backup_ram_dirty());
  }
  auto restored = make_machine();
  load_bios(restored, std::make_unique<SegaCd>());
  uint16_t value = 0;
  auto &sub = restored.sega_cd_debug()->sub_bus_port();
  sub.read(0xFE0000, true, true, &value);
  CHECK(value == 0xFFAB);
  sub.read(0xFE3FFE, true, true, &value);
  CHECK(value == 0xFFCD);
}
