/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Keyboard bindings for the two local pads, persisted in the gtkopts
 * table (key1_up, key2_a, ...). */

#pragma once

#include <array>
#include <optional>
#include <string>
#include <utility>

#include <glib.h>

#include "pad_controls.hpp"

namespace generator::gtkui {

/* Every slot always holds a real GDK keysym; the configuration file
 * stores gdk_keyval_name() for it. */
struct InputSettings {
  std::array<std::array<guint, PAD_BUTTON_COUNT>, PAD_PLAYER_COUNT> keys{};

  static InputSettings load();
  static InputSettings defaults();

  /* Writes all bindings back to the gtkopts table. */
  bool save() const;

  /* The first other slot bound to keyval, as (player, button). */
  std::optional<std::pair<int, int>> conflict(guint keyval, int player,
                                              int button) const;

  bool operator==(const InputSettings &) const = default;
};

/* Human-readable key name for the settings rows ("A", "Up", "KP 8"). */
std::string key_label(guint keyval);

}  // namespace generator::gtkui
