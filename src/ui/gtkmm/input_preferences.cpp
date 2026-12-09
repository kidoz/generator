/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "input_preferences.hpp"

#include "gtkopts.h"

#include <gdk/gdk.h>
#include <gdk/gdkkeysyms.h>

#include <algorithm>

namespace generator::gtkui {
namespace {

/* Mirrors the defaults in the gtkopts table. That table supplies the
 * values when the config file omits a key; this copy only matters when a
 * saved value is not a known keysym name. */
constexpr guint kDefaultKeys[PAD_PLAYER_COUNT][PAD_BUTTON_COUNT] = {
    {GDK_KEY_Up, GDK_KEY_Down, GDK_KEY_Left, GDK_KEY_Right, GDK_KEY_a,
     GDK_KEY_s, GDK_KEY_d, GDK_KEY_Return, GDK_KEY_z, GDK_KEY_x, GDK_KEY_c,
     GDK_KEY_Tab},
    {GDK_KEY_KP_8, GDK_KEY_KP_5, GDK_KEY_KP_4, GDK_KEY_KP_6, GDK_KEY_KP_Divide,
     GDK_KEY_KP_Multiply, GDK_KEY_KP_Subtract, GDK_KEY_KP_Enter, GDK_KEY_u,
     GDK_KEY_i, GDK_KEY_o, GDK_KEY_Shift_R},
};

std::string conf_key(int player, int button)
{
  return "key" + std::to_string(player + 1) + "_" +
         kPadControls[button].conf_name;
}

}  // namespace

InputSettings InputSettings::defaults()
{
  InputSettings settings;
  for (int player = 0; player < PAD_PLAYER_COUNT; ++player)
    for (int button = 0; button < PAD_BUTTON_COUNT; ++button)
      settings.keys[player][button] = kDefaultKeys[player][button];
  return settings;
}

InputSettings InputSettings::load()
{
  InputSettings settings = defaults();
  for (int player = 0; player < PAD_PLAYER_COUNT; ++player) {
    for (int button = 0; button < PAD_BUTTON_COUNT; ++button) {
      const char *value = gtkopts_getvalue(conf_key(player, button).c_str());
      const guint keyval =
          value && *value ? gdk_keyval_from_name(value) : GDK_KEY_VoidSymbol;
      if (keyval != GDK_KEY_VoidSymbol)
        settings.keys[player][button] = keyval;
    }
  }
  return settings;
}

bool InputSettings::save() const
{
  bool ok = true;
  for (int player = 0; player < PAD_PLAYER_COUNT; ++player) {
    for (int button = 0; button < PAD_BUTTON_COUNT; ++button) {
      const char *name = gdk_keyval_name(keys[player][button]);
      if (!name)
        return false;
      ok = gtkopts_setvalue(conf_key(player, button).c_str(), name) == 0 && ok;
    }
  }
  return ok;
}

std::optional<std::pair<int, int>>
InputSettings::conflict(guint keyval, int player, int button) const
{
  for (int other_player = 0; other_player < PAD_PLAYER_COUNT; ++other_player) {
    for (int other_button = 0; other_button < PAD_BUTTON_COUNT;
         ++other_button) {
      if ((other_player != player || other_button != button) &&
          keys[other_player][other_button] == keyval)
        return std::pair{other_player, other_button};
    }
  }
  return std::nullopt;
}

std::string key_label(guint keyval)
{
  if (keyval == GDK_KEY_VoidSymbol)
    return "Unassigned";

  /* Keypad keysyms have printable Unicode digits too; name them "KP 8"
   * so they do not read as the main-row keys. */
  const bool keypad = keyval >= GDK_KEY_KP_Space && keyval <= GDK_KEY_KP_Equal;
  if (!keypad) {
    const guint32 unicode = gdk_keyval_to_unicode(keyval);
    if (unicode == ' ')
      return "Space";
    if (unicode >= 0x21 && g_unichar_isprint(unicode)) {
      char utf8[8] = {};
      g_unichar_to_utf8(g_unichar_toupper(unicode), utf8);
      return utf8;
    }
  }

  const char *name = gdk_keyval_name(keyval);
  if (!name)
    return "Unknown";
  std::string label{name};
  std::replace(label.begin(), label.end(), '_', ' ');
  return label;
}

}  // namespace generator::gtkui
