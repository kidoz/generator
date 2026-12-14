/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise the actual frontend workers without opening a window or audio
 * device. */

#include "emulator_thread.hpp"
#include "core_instance.hpp"
#include "../src/ui/nodalkit/emulator_thread.hpp"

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

