/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "firmware_preferences.hpp"
#include "emulator_core.hpp"
#include "gtkopts.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

using namespace generator;
using generator::gtkui::FirmwareSettings;

namespace {

class FirmwareFixture {
public:
  FirmwareFixture() : previous(gtkopts_conf)
  {
    gtkopts_conf = nullptr;
    root = std::filesystem::current_path() /
           ("firmware-options-" +
            std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
  }
  ~FirmwareFixture()
  {
    clear();
    gtkopts_conf = previous;
    std::filesystem::remove_all(root);
  }
  void clear()
  {
    while (gtkopts_conf) {
      auto *next = gtkopts_conf->next;
      std::free(gtkopts_conf->key);
      std::free(gtkopts_conf->value);
      std::free(gtkopts_conf);
      gtkopts_conf = next;
    }
  }
  void binary(const std::filesystem::path &path, size_t size)
  {
    std::vector<char> bytes(size);
    std::ofstream out{path, std::ios::binary};
    out.write(bytes.data(), (std::streamsize)bytes.size());
    REQUIRE(out.good());
  }
  std::filesystem::path root;

private:
  t_conf *previous;
};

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

}  // namespace

TEST_CASE("firmware paths and regions persist and supply Sega CD load options",
          "[firmware][preferences][sega_cd]")
{
  FirmwareFixture fixture;
  CHECK(FirmwareSettings::load() == FirmwareSettings{});
  CHECK_FALSE(FirmwareSettings::load().media_options().sega_cd_firmware);
  const auto bios = fixture.root / "Sega CD BIOS (Europe) [!].bin";
  fixture.binary(bios, 128 * 1024);
  const FirmwareSettings saved{bios.string(), SegaCdRegion::Europe};
  REQUIRE(saved.validate());
  REQUIRE(saved.save());
  const auto config = fixture.root / "generator.conf";
  REQUIRE(gtkopts_save(config.c_str()) == 0);
  fixture.clear();
  REQUIRE(gtkopts_load(config.c_str()) == 0);
  CHECK(FirmwareSettings::load() == saved);
  auto options = FirmwareSettings::load().media_options();
  REQUIRE(options.sega_cd_firmware);
  CHECK(options.sega_cd_firmware->path == bios);
  CHECK(options.sega_cd_firmware->region == SegaCdRegion::Europe);

  // Use the options read from disk to load a disc through the real public API.
  fixture.binary(fixture.root / "game.bin", 2352);
  {
    std::ofstream cue{fixture.root / "game.cue"};
    cue << "FILE \"game.bin\" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n";
  }
  EmulatorCore core{std::make_unique<NullAudio>(),
                    std::make_unique<NullVideo>(),
                    std::make_shared<NullLogger>()};
  REQUIRE(core.load_media((fixture.root / "game.cue").string(), options));
  CHECK(core.media_info().system == SystemKind::SegaCd);
  CHECK(core.video_mode() == 1);
  REQUIRE(FirmwareSettings{}.save());
  CHECK_FALSE(FirmwareSettings::load().media_options().sega_cd_firmware);
}

TEST_CASE(
    "firmware validation reports missing and incorrectly sized BIOS files",
    "[firmware][preferences]")
{
  FirmwareFixture fixture;
  CHECK(FirmwareSettings{}.validate());
  FirmwareSettings settings{(fixture.root / "bios.bin").string()};
  auto missing = settings.validate();
  REQUIRE_FALSE(missing);
  CHECK(missing.error().find("Cannot open") != std::string::npos);
  fixture.binary(settings.sega_cd_bios, 1024);
  auto small = settings.validate();
  REQUIRE_FALSE(small);
  CHECK(small.error().find("128 KiB") != std::string::npos);
  fixture.binary(settings.sega_cd_bios, 256 * 1024);
  CHECK_FALSE(settings.validate());
  fixture.binary(settings.sega_cd_bios, 128 * 1024);
  CHECK(settings.validate());
}

TEST_CASE("32X BIOS paths persist and load a cartridge through the public API",
          "[firmware][preferences][x32]")
{
  FirmwareFixture fixture;
  CHECK_FALSE(FirmwareSettings::load().media_options().x32_firmware);
  const auto master = fixture.root / "32X master BIOS.bin";
  const auto slave = fixture.root / "32X slave BIOS.bin";
  fixture.binary(master, 2048);
  fixture.binary(slave, 1024);
  FirmwareSettings saved;
  saved.x32_master_boot = master.string();
  saved.x32_slave_boot = slave.string();
  REQUIRE(saved.validate());
  REQUIRE(saved.save());
  const auto config = fixture.root / "generator.conf";
  REQUIRE(gtkopts_save(config.c_str()) == 0);
  fixture.clear();
  REQUIRE(gtkopts_load(config.c_str()) == 0);
  REQUIRE(FirmwareSettings::load() == saved);
  const auto options = FirmwareSettings::load().media_options();
  REQUIRE(options.x32_firmware);
  CHECK(options.x32_firmware->master_boot == master);
  CHECK(options.x32_firmware->slave_boot == slave);
  CHECK_FALSE(options.attach_32x);

  const auto game = fixture.root / "game.32x";
  fixture.binary(game, 4096);
  EmulatorCore core{std::make_unique<NullAudio>(),
                    std::make_unique<NullVideo>(),
                    std::make_shared<NullLogger>()};
  REQUIRE(core.load_media(game.string(), options));
  CHECK(core.media_info().system == SystemKind::X32);
  REQUIRE(FirmwareSettings{}.save());
  CHECK_FALSE(FirmwareSettings::load().media_options().x32_firmware);
}

TEST_CASE("32X BIOS selection can be saved one file at a time",
          "[firmware][preferences][x32]")
{
  FirmwareFixture fixture;
  for (const bool master : {true, false}) {
    FirmwareSettings settings;
    auto &path = master ? settings.x32_master_boot : settings.x32_slave_boot;
    path = (fixture.root / "boot.bin").string();
    fixture.binary(path, 1024);
    REQUIRE(settings.validate());
    REQUIRE(settings.save());
    CHECK(FirmwareSettings::load() == settings);
    CHECK_FALSE(settings.media_options().x32_firmware);
  }
}

TEST_CASE("32X BIOS validation checks both files and preserves other settings",
          "[firmware][preferences][x32]")
{
  FirmwareFixture fixture;
  for (const bool master : {true, false}) {
    FirmwareSettings settings;
    auto &path = master ? settings.x32_master_boot : settings.x32_slave_boot;
    const std::string role = master ? "master" : "slave";
    path = (fixture.root / (role + ".bin")).string();
    auto missing = settings.validate();
    REQUIRE_FALSE(missing);
    CHECK(missing.error().find(role) != std::string::npos);
    for (const auto size : {0u, 65537u}) {
      fixture.binary(path, size);
      CHECK_FALSE(settings.validate_x32());
    }
    for (const auto size : {1u, 65536u}) {
      fixture.binary(path, size);
      CHECK(settings.validate_x32());
    }
    REQUIRE(settings.save());
    for (const auto &unsafe :
         {std::string("bios.bin\nx32_master_boot = other"),
          std::string("bios\0.bin", 9), std::string(1024, 'a'),
          std::string("bios.bin ")}) {
      auto invalid = settings;
      (master ? invalid.x32_master_boot : invalid.x32_slave_boot) = unsafe;
      CHECK_FALSE(invalid.save());
      CHECK(FirmwareSettings::load() == settings);
    }
    settings.sega_cd_bios = (fixture.root / "missing-cd.bin").string();
    CHECK(settings.validate_x32());
    CHECK_FALSE(settings.validate_sega_cd());
    CHECK_FALSE(settings.validate());
  }
}

TEST_CASE("firmware settings handle invalid regions and unsafe config values",
          "[firmware][preferences]")
{
  FirmwareFixture fixture;
  for (const auto region : {SegaCdRegion::Japan, SegaCdRegion::NorthAmerica,
                            SegaCdRegion::Europe}) {
    FirmwareSettings settings{"", region};
    REQUIRE(settings.save());
    CHECK(FirmwareSettings::load().sega_cd_region == region);
  }
  REQUIRE(gtkopts_setvalue("sega_cd_region", "unknown") == 0);
  CHECK(FirmwareSettings::load().sega_cd_region == SegaCdRegion::Japan);
  for (const auto &path : {std::string("bios.bin\nsega_cd_region = europe"),
                           std::string(1024, 'a'), std::string("bios.bin ")}) {
    FirmwareSettings settings{path};
    CHECK_FALSE(settings.save());
    CHECK(FirmwareSettings::load().sega_cd_bios.empty());
  }
}
