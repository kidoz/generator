/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Gamepad button bindings for the two local pads, persisted in the
 * gtkopts table (gp1_up, gp2_a, ...). */

#pragma once

#include <array>
#include <optional>
#include <string>

#include <SDL3/SDL.h>

#include "pad_controls.hpp"

namespace generator::gtkui {

/* Every slot always holds a real SDL_GamepadButton; the configuration
 * file stores SDL_GetGamepadStringForButton() for it. */
struct GamepadSettings {
  std::array<std::array<SDL_GamepadButton, PAD_BUTTON_COUNT>, PAD_PLAYER_COUNT>
      buttons{};

  static GamepadSettings load();
  static GamepadSettings defaults();

  /* Writes all bindings back to the gtkopts table. */
  bool save() const;

  /* The other slot of the same player bound to button. Different players
   * may reuse a button; they are different physical gamepads. */
  std::optional<int> conflict(SDL_GamepadButton button, int player,
                              int slot) const;

  bool operator==(const GamepadSettings &) const = default;
};

/* Human-readable button name for the settings rows ("South (A)",
 * "D-pad Up", "Left Shoulder"). */
std::string gamepad_button_label(SDL_GamepadButton button);

}  // namespace generator::gtkui
