/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "shutdown.hpp"

#include <SDL3/SDL.h>
#include <iostream>

namespace generator::ui {

bool finish_session(EmulatorCore &core)
{
  core.audio_stop();
  return unload_for_shutdown(core, [](StateError error) {
    const std::string message = "Could not save battery RAM. " +
                                std::string(state_error_message(error)) +
                                "\nCheck storage space and permissions, then "
                                "retry. Quitting may lose progress.";
    std::cerr << message << '\n';
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Retry"},
        {0, 0, "Quit without saving"}};
    const SDL_MessageBoxData dialog{SDL_MESSAGEBOX_ERROR,
                                    nullptr,
                                    "Generator — Save failed",
                                    message.c_str(),
                                    2,
                                    buttons,
                                    nullptr};
    int choice = -1;
    return SDL_ShowMessageBox(&dialog, &choice) && choice != 0;
  });
}

}  // namespace generator::ui
