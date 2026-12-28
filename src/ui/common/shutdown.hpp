/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "emulator_core.hpp"

namespace generator::ui {

// Call only after joining the worker. Keep the machine alive for every retry.
template <typename Retry>
bool unload_for_shutdown(EmulatorCore &core, Retry retry)
{
  while (core.rom_loaded()) {
    auto saved = core.unload_rom();
    if (saved)
      break;
    if (!retry(saved.error()))
      return false;
  }
  return true;
}

bool finish_session(EmulatorCore &core);

}  // namespace generator::ui
