/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise the actual frontend workers without opening a window or audio
 * device. */

#include "emulator_thread.hpp"
#include "core_instance.hpp"
#include "../src/ui/nodalkit/emulator_thread.hpp"
#include "ui/common/null_audio_backend.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <semaphore>
#include <stdexcept>

#include <catch2/catch_test_macros.hpp>

std::unique_ptr<generator::EmulatorCore> g_emulator_core;

TEST_CASE("GTK worker stops and restarts around exclusive calls",
          "[emulator_thread]")
{
  EmulatorThread worker;
  worker.set_emulation_running(true);
  unsigned int calls = 0;
  for (unsigned int i = 0; i < 100; i++) {
    worker.start();
    worker.request_frame();
    worker.run_exclusive([&] { ++calls; });
    worker.request_frame();
    worker.stop();
    worker.stop();
  }
  CHECK(calls == 100);
  worker.run_exclusive([&] { ++calls; });
  CHECK(calls == 101);
}

TEST_CASE("GTK worker acknowledges consecutive exclusive handoffs",
          "[emulator_thread]")
{
  EmulatorThread worker;
  worker.start();
  unsigned int calls = 0;
  for (unsigned int i = 0; i < 1000; ++i)
    worker.run_exclusive([&] { ++calls; });
  worker.stop();
  CHECK(calls == 1000);
}

namespace generator::nkui {
std::unique_ptr<EmulatorCore> g_emulator_core;
}

TEST_CASE("Both workers resume after exceptions and repeated exclusive calls",
          "[emulator_thread]")
{
  auto exercise = [](auto &worker) {
    worker.start();
    REQUIRE_THROWS_AS(
        worker.run_exclusive([] { throw std::runtime_error("test"); }),
        std::runtime_error);
    unsigned calls = 0;
    for (unsigned i = 0; i < 1000; ++i)
      worker.run_exclusive([&] { ++calls; });
    worker.stop();
    CHECK(calls == 1000);
  };
  EmulatorThread gtk;
  generator::nkui::EmulatorThread nodal;
  exercise(gtk);
  exercise(nodal);
}

namespace {
class TestVideo final : public generator::IVideoBackend {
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

class TestLogger final : public generator::ILogger {
public:
  void log(generator::LogLevel, std::string_view) override
  {
  }
};

std::counting_semaphore<> attempts{0};
std::atomic<bool> synchronized_frame{false};
}  // namespace

// Replace the weak session hook so no socket is needed.
bool netplay_on_frame(generator::EmulatorCore &)
{
  const bool ready = synchronized_frame.load();
  attempts.release();
  return ready;
}

TEST_CASE("Only synchronized frames advance across a live state restore",
          "[emulator_thread]")
{
  using namespace std::chrono_literals;
  g_emulator_core = std::make_unique<generator::EmulatorCore>(
      std::make_unique<generator::ui::NullAudioBackend>(),
      std::make_unique<TestVideo>(), std::make_shared<TestLogger>());
  std::vector<uint8_t> rom(0x4000);
  rom[1] = 0xff;
  rom[6] = 2;
  std::copy_n("SEGA", 4, rom.begin() + 0x100);
  rom[0x200] = 0x60;
  rom[0x201] = 0xfe;
  REQUIRE(g_emulator_core->load_rom_mem(rom));
  EmulatorThread worker;
  worker.set_emulation_running(true);
  worker.start();
  worker.request_frame();
  REQUIRE(attempts.try_acquire_for(2s));
  worker.run_exclusive([&] {
    CHECK(g_emulator_core->frame_count() == 0);
    synchronized_frame = true;
    while (attempts.try_acquire()) {
    }
  });
  worker.request_frame();
  REQUIRE(attempts.try_acquire_for(2s));
  constexpr auto path = "test_worker_restore.gst";
  unsigned saved = 0;
  worker.run_exclusive([&] {
    saved = g_emulator_core->frame_count();
    REQUIRE(saved > 0);
    REQUIRE(g_emulator_core->save_state(path));
    while (attempts.try_acquire()) {
    }
  });
  worker.request_frame();
  REQUIRE(attempts.try_acquire_for(2s));
  worker.run_exclusive([&] {
    CHECK(g_emulator_core->frame_count() > saved);
    REQUIRE(g_emulator_core->load_state(path));
    synchronized_frame = false;
    while (attempts.try_acquire()) {
    }
  });
  worker.request_frame();
  REQUIRE(attempts.try_acquire_for(2s));
  worker.stop();
  CHECK(g_emulator_core->frame_count() == saved);
  g_emulator_core.reset();
  std::remove(path);
}
