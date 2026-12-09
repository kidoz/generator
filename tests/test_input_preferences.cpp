/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Keyboard-binding settings: gtkopts defaults, persistence and conflicts.
 * No display is needed. */

#include "input_preferences.hpp"
#include "gamepad_preferences.hpp"
#include "gtkopts.h"

#include <catch2/catch_test_macros.hpp>

#include <gdk/gdk.h>
#include <gdk/gdkkeysyms.h>

#include <cstdlib>

namespace {

/* gtkopts has no reset entry point; tests own the list outright. */
void clear_options()
{
  while (gtkopts_conf) {
    t_conf *next = gtkopts_conf->next;
    std::free(gtkopts_conf->key);
    std::free(gtkopts_conf->value);
    std::free(gtkopts_conf);
    gtkopts_conf = next;
  }
}

struct OptionsScope {
  OptionsScope()
  {
    clear_options();
  }
  ~OptionsScope()
  {
    clear_options();
  }
};

}  // namespace

TEST_CASE("input defaults mirror the gtkopts table", "[input][preferences]")
{
  using namespace generator::gtkui;
  OptionsScope options;
  CHECK(InputSettings::load() == InputSettings::defaults());
}

TEST_CASE("input profiles classify every supported system",
          "[input][preferences]")
{
  CHECK(input_system_profile(generator::SystemKind::MasterSystem) ==
        InputSystemProfile::MasterSystem);
  CHECK(input_system_profile(generator::SystemKind::MegaDrive) ==
        InputSystemProfile::MegaDrive);
  CHECK(input_system_profile(generator::SystemKind::X32) ==
        InputSystemProfile::MegaDrive);
  CHECK(input_system_profile(generator::SystemKind::SegaCd) ==
        InputSystemProfile::MegaDrive);
  CHECK(input_system_profile(generator::SystemKind::SegaCdX32) ==
        InputSystemProfile::MegaDrive);
}

TEST_CASE("SMS input rows use Master System controls", "[input][preferences]")
{
  constexpr auto sms = InputSystemProfile::MasterSystem;
  CHECK(input_control_visible(sms, 0, PAD_UP));
  CHECK(input_control_visible(sms, 0, PAD_A));
  CHECK(input_control_visible(sms, 0, PAD_B));
  CHECK(input_control_visible(sms, 0, PAD_START));
  CHECK_FALSE(input_control_visible(sms, 1, PAD_START));
  CHECK_FALSE(input_control_visible(sms, 0, PAD_C));
  CHECK_FALSE(input_control_visible(sms, 0, PAD_MODE));
  CHECK(std::string(input_control_label(sms, PAD_A)) == "Button 1");
  CHECK(std::string(input_control_label(sms, PAD_B)) == "Button 2");
  CHECK(std::string(input_control_label(sms, PAD_START)) == "Pause");
  CHECK(input_control_visible(InputSystemProfile::MegaDrive, 1, PAD_MODE));
}

TEST_CASE("input bindings round-trip through gtkopts", "[input][preferences]")
{
  using namespace generator::gtkui;
  OptionsScope options;
  const InputSettings defaults = InputSettings::defaults();
  InputSettings settings = defaults;
  settings.keys[0][PAD_UP] = GDK_KEY_q;
  settings.keys[1][PAD_MODE] = GDK_KEY_F12;
  REQUIRE(settings.save());

  const InputSettings loaded = InputSettings::load();
  CHECK(loaded.keys[0][PAD_UP] == GDK_KEY_q);
  CHECK(loaded.keys[1][PAD_MODE] == GDK_KEY_F12);
  CHECK(loaded == settings);
}

TEST_CASE("an unknown saved keysym falls back to its default",
          "[input][preferences]")
{
  using namespace generator::gtkui;
  OptionsScope options;
  REQUIRE(gtkopts_setvalue("key1_up", "not-a-keysym") == 0);
  const InputSettings loaded = InputSettings::load();
  CHECK(loaded.keys[0][PAD_UP] == InputSettings::defaults().keys[0][PAD_UP]);
}

TEST_CASE("input conflicts name the slot that already owns the key",
          "[input][preferences]")
{
  using namespace generator::gtkui;
  const InputSettings settings = InputSettings::defaults();
  const auto clash = settings.conflict(settings.keys[0][PAD_DOWN], 0, PAD_UP);
  REQUIRE(clash.has_value());
  CHECK(clash->first == 0);
  CHECK(clash->second == PAD_DOWN);
  CHECK_FALSE(settings.conflict(settings.keys[0][PAD_UP], 0, PAD_UP));
}

TEST_CASE("key labels read naturally", "[input][preferences]")
{
  using generator::gtkui::key_label;
  CHECK(key_label(GDK_KEY_a) == "A");
  CHECK(key_label(GDK_KEY_space) == "Space");
  CHECK(key_label(GDK_KEY_Return) == "Return");
  CHECK(key_label(GDK_KEY_KP_8) == "KP 8");
  CHECK(key_label(GDK_KEY_Shift_R) == "Shift R");
}

TEST_CASE("gamepad defaults mirror the gtkopts table", "[input][preferences]")
{
  using namespace generator::gtkui;
  OptionsScope options;
  CHECK(GamepadSettings::load() == GamepadSettings::defaults());
}

TEST_CASE("gamepad bindings round-trip through gtkopts", "[input][preferences]")
{
  using namespace generator::gtkui;
  OptionsScope options;
  GamepadSettings settings = GamepadSettings::defaults();
  settings.buttons[0][PAD_MODE] = SDL_GAMEPAD_BUTTON_NORTH;
  settings.buttons[1][PAD_A] = SDL_GAMEPAD_BUTTON_TOUCHPAD;
  REQUIRE(settings.save());
  CHECK(GamepadSettings::load() == settings);
}

TEST_CASE("an unknown saved gamepad button falls back to its default",
          "[input][preferences]")
{
  using namespace generator::gtkui;
  OptionsScope options;
  REQUIRE(gtkopts_setvalue("gp1_up", "not-a-button") == 0);
  CHECK(GamepadSettings::load().buttons[0][PAD_UP] ==
        GamepadSettings::defaults().buttons[0][PAD_UP]);
}

TEST_CASE("gamepad conflicts stay within one player", "[input][preferences]")
{
  using namespace generator::gtkui;
  GamepadSettings settings = GamepadSettings::defaults();
  const auto clash = settings.conflict(SDL_GAMEPAD_BUTTON_SOUTH, 0, PAD_UP);
  REQUIRE(clash.has_value());
  CHECK(*clash == PAD_A);

  /* Player 1 still maps South, but Player 2 is a different gamepad. */
  settings.buttons[1][PAD_A] = SDL_GAMEPAD_BUTTON_NORTH;
  CHECK_FALSE(settings.conflict(SDL_GAMEPAD_BUTTON_SOUTH, 1, PAD_UP));
}

TEST_CASE("gamepad labels read naturally", "[input][preferences]")
{
  using generator::gtkui::gamepad_button_label;
  CHECK(gamepad_button_label(SDL_GAMEPAD_BUTTON_SOUTH) == "South (A)");
  CHECK(gamepad_button_label(SDL_GAMEPAD_BUTTON_DPAD_UP) == "D-pad Up");
  CHECK(gamepad_button_label(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ==
        "Left Shoulder");
  CHECK(gamepad_button_label(SDL_GAMEPAD_BUTTON_INVALID) == "Unassigned");
}
