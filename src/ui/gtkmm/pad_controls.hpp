/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Pad lines shared by the input controller and the key-binding settings. */

#pragma once

#include <array>

#include "media.hpp"

/* The twelve pad lines EmulatorCore::set_input consumes. */
enum PadButton {
  PAD_UP,
  PAD_DOWN,
  PAD_LEFT,
  PAD_RIGHT,
  PAD_A,
  PAD_B,
  PAD_C,
  PAD_START,
  PAD_X,
  PAD_Y,
  PAD_Z,
  PAD_MODE,
  PAD_BUTTON_COUNT
};

inline constexpr int PAD_PLAYER_COUNT = 2;

struct PadControlInfo {
  const char *conf_name;
  const char *label;
};

/* Order matches PadButton. conf_name is the suffix of the gtkopts keys
 * key1_<name> / key2_<name> that an InputSettings slot persists to. */
inline constexpr std::array<PadControlInfo, PAD_BUTTON_COUNT> kPadControls{{
    {"up", "Up"},
    {"down", "Down"},
    {"left", "Left"},
    {"right", "Right"},
    {"a", "A"},
    {"b", "B"},
    {"c", "C"},
    {"start", "Start"},
    {"x", "X"},
    {"y", "Y"},
    {"z", "Z"},
    {"mode", "Mode"},
}};

enum class InputSystemProfile {
  MasterSystem,
  MegaDrive,
};

inline InputSystemProfile input_system_profile(generator::SystemKind system)
{
  return system == generator::SystemKind::MasterSystem
             ? InputSystemProfile::MasterSystem
             : InputSystemProfile::MegaDrive;
}

inline bool input_control_visible(InputSystemProfile profile, int player,
                                  int button)
{
  if (button < 0 || button >= PAD_BUTTON_COUNT)
    return false;
  if (profile == InputSystemProfile::MegaDrive)
    return true;
  if (button == PAD_START)
    return player == 0;
  return button <= PAD_RIGHT || button == PAD_A || button == PAD_B;
}

inline const char *input_control_label(InputSystemProfile profile, int button)
{
  if (profile == InputSystemProfile::MasterSystem) {
    if (button == PAD_A)
      return "Button 1";
    if (button == PAD_B)
      return "Button 2";
    if (button == PAD_START)
      return "Pause";
  }
  return kPadControls[(size_t)button].label;
}
