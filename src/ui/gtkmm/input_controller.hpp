#pragma once

#include <functional>
#include <string>

#include <gtkmm.h>
#include <SDL3/SDL.h>

#include "pad_controls.hpp"

#define MAX_GAMEPADS 4

/* Snapshot of one local pad. out must hold PAD_BUTTON_COUNT values.
 * While netplay drives the frame, publish_pads leaves set_input to the
 * emulation thread. */
void input_copy_local_pad(int player, unsigned int *out);
void input_set_netplay_drive(bool on);

struct GamepadSlot {
  SDL_Gamepad *gamepad{nullptr};
  SDL_JoystickID id{0};
  int player{-1};
  int axis_x_active{0};
  int axis_y_active{0};
};

class InputController {
public:
  InputController();
  ~InputController();

  // Map the keyboard event controller to a widget (usually the main window)
  void attach_to_widget(Gtk::Widget &widget);

  // Call periodically (e.g. from the tick callback) to poll SDL3 events
  void poll_sdl_events();

  // Release every pad line (after a save-state load or focus loss).
  void release_all();

  // Re-read the keyboard and gamepad bindings from the gtkopts table and
  // drop any pressed state that belonged to the previous map.
  void reload_mappings();

  /* Route the selected player's next gamepad button press to callback instead
   * of the pad. Used by the preferences dialog to capture a new binding. */
  void start_gamepad_capture(int player,
                             std::function<void(SDL_GamepadButton)> callback);
  void stop_gamepad_capture();
  std::string gamepad_name(int player) const;

private:
  // GTKmm Keyboard signals
  bool on_key_pressed(guint keyval, guint keycode, Gdk::ModifierType state);
  void on_key_released(guint keyval, guint keycode, Gdk::ModifierType state);

  // A keysym drives exactly one pad: the first player whose map claims it
  void handle_key(guint keyval, bool pressed);

  // SDL3 Gamepad handling
  void open_gamepad(SDL_JoystickID id);
  void close_gamepad(SDL_JoystickID id);
  int free_gamepad_player() const;
  int gamepad_id_to_player(SDL_JoystickID id);
  void handle_gamepad_button(const SDL_GamepadButtonEvent &event);
  void handle_gamepad_axis(const SDL_GamepadAxisEvent &event);

  Glib::RefPtr<Gtk::EventControllerKey> m_key_controller;

  GamepadSlot m_gamepads[MAX_GAMEPADS];
  int m_num_gamepads{0};
  bool m_sdl_gamepad_ready{false};
  std::function<void(SDL_GamepadButton)> m_gamepad_capture;
  int m_gamepad_capture_player{-1};

  /* Resolved bindings per pad line. Refreshed from the key1_* / key2_*
   * and gp1_* / gp2_* gtkopts entries by reload_mappings(). */
  guint m_keys[PAD_PLAYER_COUNT][PAD_BUTTON_COUNT]{};
  SDL_GamepadButton m_gamepad_buttons[PAD_PLAYER_COUNT][PAD_BUTTON_COUNT]{};
};
