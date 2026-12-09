/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gamepad_preferences.hpp"

#include "gtkopts.h"

#include <cctype>

namespace generator::gtkui {
namespace {

/* Both players use SDL's standard layout. This mirrors the defaults in
 * the gtkopts table; it is only consulted for unknown saved names. */
constexpr SDL_GamepadButton
    kDefaultButtons[PAD_PLAYER_COUNT][PAD_BUTTON_COUNT] = {
        {SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
         SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
         SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST,
         SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_START,
         SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
         SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
         SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
         SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST,
         SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_START,
         SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
         SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK},
};

std::string conf_key(int player, int slot)
{
  return "gp" + std::to_string(player + 1) + "_" + kPadControls[slot].conf_name;
}

}  // namespace

GamepadSettings GamepadSettings::defaults()
{
  GamepadSettings settings;
  for (int player = 0; player < PAD_PLAYER_COUNT; ++player)
    for (int slot = 0; slot < PAD_BUTTON_COUNT; ++slot)
      settings.buttons[player][slot] = kDefaultButtons[player][slot];
  return settings;
}

GamepadSettings GamepadSettings::load()
{
  GamepadSettings settings = defaults();
  for (int player = 0; player < PAD_PLAYER_COUNT; ++player) {
    for (int slot = 0; slot < PAD_BUTTON_COUNT; ++slot) {
      const char *value = gtkopts_getvalue(conf_key(player, slot).c_str());
      if (!value || !*value)
        continue;
      const SDL_GamepadButton button = SDL_GetGamepadButtonFromString(value);
      if (button != SDL_GAMEPAD_BUTTON_INVALID)
        settings.buttons[player][slot] = button;
    }
  }
  return settings;
}

bool GamepadSettings::save() const
{
  bool ok = true;
  for (int player = 0; player < PAD_PLAYER_COUNT; ++player) {
    for (int slot = 0; slot < PAD_BUTTON_COUNT; ++slot) {
      const char *name = SDL_GetGamepadStringForButton(buttons[player][slot]);
      if (!name)
        return false;
      ok = gtkopts_setvalue(conf_key(player, slot).c_str(), name) == 0 && ok;
    }
  }
  return ok;
}

std::optional<int> GamepadSettings::conflict(SDL_GamepadButton button,
                                             int player, int slot) const
{
  for (int other = 0; other < PAD_BUTTON_COUNT; ++other)
    if (other != slot && buttons[player][other] == button)
      return other;
  return std::nullopt;
}

std::string gamepad_button_label(SDL_GamepadButton button)
{
  switch (button) {
  case SDL_GAMEPAD_BUTTON_SOUTH:
    return "South (A)";
  case SDL_GAMEPAD_BUTTON_EAST:
    return "East (B)";
  case SDL_GAMEPAD_BUTTON_WEST:
    return "West (X)";
  case SDL_GAMEPAD_BUTTON_NORTH:
    return "North (Y)";
  case SDL_GAMEPAD_BUTTON_BACK:
    return "Back";
  case SDL_GAMEPAD_BUTTON_GUIDE:
    return "Guide";
  case SDL_GAMEPAD_BUTTON_START:
    return "Start";
  case SDL_GAMEPAD_BUTTON_LEFT_STICK:
    return "Left Stick";
  case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
    return "Right Stick";
  case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
    return "Left Shoulder";
  case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
    return "Right Shoulder";
  case SDL_GAMEPAD_BUTTON_DPAD_UP:
    return "D-pad Up";
  case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
    return "D-pad Down";
  case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
    return "D-pad Left";
  case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
    return "D-pad Right";
  case SDL_GAMEPAD_BUTTON_INVALID:
    return "Unassigned";
  default:
    break;
  }

  const char *name = SDL_GetGamepadStringForButton(button);
  if (!name || !*name)
    return "Unknown";
  std::string label{name};
  label[0] =
      static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
  return label;
}

}  // namespace generator::gtkui
