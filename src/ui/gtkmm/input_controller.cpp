#include "input_controller.hpp"

#include <atomic>
#include <iostream>
#include <utility>

#include "gamepad_preferences.hpp"
#include "input_preferences.hpp"
#include "ui_bridge.hpp"

#include "emulator_core.hpp"
#include "generator.h"

/* Pad state the backend accumulates on its way to the core.
 *
 * The machine takes input through EmulatorCore::set_input rather than
 * exposing its controller ports, so the backend holds what is currently
 * pressed and republishes both pads whenever anything changes. All twelve
 * pad lines are tracked; the core answers to the directions, A/B/C and
 * start today and grows into x/y/z/mode through its six-button handshake.
 * Keyboard and gamepad each keep their own state: a key release must not
 * clear a button that is still held on the pad, so publishing combines
 * the two sources. */
namespace {

struct PadState {
  std::atomic<unsigned int> b[PAD_BUTTON_COUNT];
};

PadState g_keyboard_pads[PAD_PLAYER_COUNT];
PadState g_gamepad_pads[PAD_PLAYER_COUNT];
std::atomic<bool> g_netplay_drive{false};

unsigned int pressed(const PadState &pad, int button)
{
  return pad.b[button].load(std::memory_order_relaxed);
}

void publish_pads()
{
  if (!g_emulator_core || g_netplay_drive.load(std::memory_order_relaxed))
    return;

  for (int player = 0; player < PAD_PLAYER_COUNT; player++) {
    const PadState &keys = g_keyboard_pads[player];
    const PadState &pad = g_gamepad_pads[player];
    g_emulator_core->set_input(
        player, pressed(keys, PAD_UP) | pressed(pad, PAD_UP),
        pressed(keys, PAD_DOWN) | pressed(pad, PAD_DOWN),
        pressed(keys, PAD_LEFT) | pressed(pad, PAD_LEFT),
        pressed(keys, PAD_RIGHT) | pressed(pad, PAD_RIGHT),
        pressed(keys, PAD_START) | pressed(pad, PAD_START),
        pressed(keys, PAD_A) | pressed(pad, PAD_A),
        pressed(keys, PAD_B) | pressed(pad, PAD_B),
        pressed(keys, PAD_C) | pressed(pad, PAD_C),
        pressed(keys, PAD_X) | pressed(pad, PAD_X),
        pressed(keys, PAD_Y) | pressed(pad, PAD_Y),
        pressed(keys, PAD_Z) | pressed(pad, PAD_Z),
        pressed(keys, PAD_MODE) | pressed(pad, PAD_MODE));
  }
}

}  // namespace

void input_copy_local_pad(int player, unsigned int *out)
{
  if (out == nullptr)
    return;
  if (player < 0 || player >= PAD_PLAYER_COUNT) {
    for (int i = 0; i < PAD_BUTTON_COUNT; i++)
      out[i] = 0;
    return;
  }
  for (int i = 0; i < PAD_BUTTON_COUNT; i++)
    out[i] = pressed(g_keyboard_pads[player], i) |
             pressed(g_gamepad_pads[player], i);
}

void input_set_netplay_drive(bool on)
{
  if (g_netplay_drive.exchange(on) && !on)
    publish_pads();
}

InputController::InputController()
{
  reload_mappings();

  m_key_controller = Gtk::EventControllerKey::create();
  m_key_controller->signal_key_pressed().connect(
      sigc::mem_fun(*this, &InputController::on_key_pressed), false);
  m_key_controller->signal_key_released().connect(
      sigc::mem_fun(*this, &InputController::on_key_released), false);

  /* No gamepad event ever arrives unless the subsystem is up, and the
     audio backend only brings SDL_INIT_AUDIO, so this is ours to start. */
  m_sdl_gamepad_ready = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
  if (!m_sdl_gamepad_ready) {
    std::cerr << "SDL gamepad support unavailable: " << SDL_GetError()
              << std::endl;
  }
}

InputController::~InputController()
{
  for (int i = 0; i < MAX_GAMEPADS; i++) {
    if (m_gamepads[i].gamepad) {
      SDL_CloseGamepad(m_gamepads[i].gamepad);
      m_gamepads[i].gamepad = nullptr;
    }
  }
  if (m_sdl_gamepad_ready)
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

void InputController::attach_to_widget(Gtk::Widget &widget)
{
  widget.add_controller(m_key_controller);
}

void InputController::release_all()
{
  for (int player = 0; player < PAD_PLAYER_COUNT; player++) {
    for (int button = 0; button < PAD_BUTTON_COUNT; button++) {
      g_keyboard_pads[player].b[button] = 0;
      g_gamepad_pads[player].b[button] = 0;
    }
  }
  publish_pads();
}

void InputController::reload_mappings()
{
  const auto keys = generator::gtkui::InputSettings::load();
  const auto gamepads = generator::gtkui::GamepadSettings::load();
  for (int player = 0; player < PAD_PLAYER_COUNT; player++) {
    for (int button = 0; button < PAD_BUTTON_COUNT; button++) {
      m_keys[player][button] = keys.keys[player][button];
      m_gamepad_buttons[player][button] = gamepads.buttons[player][button];
    }
  }
  /* Input held across the remap no longer matches its old slot. */
  release_all();
}

void InputController::start_gamepad_capture(
    int player, std::function<void(SDL_GamepadButton)> callback)
{
  m_gamepad_capture_player = player;
  m_gamepad_capture = std::move(callback);
}

void InputController::stop_gamepad_capture()
{
  m_gamepad_capture = nullptr;
  m_gamepad_capture_player = -1;
}

std::string InputController::gamepad_name(int player) const
{
  for (const auto &slot : m_gamepads) {
    if (slot.gamepad && slot.player == player) {
      const char *name = SDL_GetGamepadName(slot.gamepad);
      return name ? name : "";
    }
  }
  return {};
}

void InputController::poll_sdl_events()
{
  SDL_Event event;
  while (SDL_PollEvent(&event)) {
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_ADDED:
      open_gamepad(event.gdevice.which);
      break;
    case SDL_EVENT_GAMEPAD_REMOVED:
      close_gamepad(event.gdevice.which);
      break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
      if (m_gamepad_capture) {
        /* Ignore other players' pads while capturing, but swallow their
         * presses too so the preferences dialog never drives the game. */
        if (gamepad_id_to_player(event.gbutton.which) !=
            m_gamepad_capture_player)
          break;
        auto callback = std::move(m_gamepad_capture);
        m_gamepad_capture = nullptr;
        m_gamepad_capture_player = -1;
        callback(static_cast<SDL_GamepadButton>(event.gbutton.button));
        break;
      }
      handle_gamepad_button(event.gbutton);
      break;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
      handle_gamepad_button(event.gbutton);
      break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
      handle_gamepad_axis(event.gaxis);
      break;
    }
  }
}

bool InputController::on_key_pressed(guint keyval, guint /*keycode*/,
                                     Gdk::ModifierType /*state*/)
{
  handle_key(keyval, true);
  return false;  // Let the event propagate
}

void InputController::on_key_released(guint keyval, guint /*keycode*/,
                                      Gdk::ModifierType /*state*/)
{
  handle_key(keyval, false);
}

void InputController::handle_key(guint keyval, bool pressed)
{
  /* A key drives exactly one pad: the first player whose map claims it.
     The default maps are disjoint, so this only arbitrates when a custom
     configuration binds one keysym to both. */
  for (int player = 0; player < PAD_PLAYER_COUNT; player++) {
    for (int button = 0; button < PAD_BUTTON_COUNT; button++) {
      if (m_keys[player][button] == keyval) {
        g_keyboard_pads[player].b[button] = pressed ? 1u : 0u;
        publish_pads();
        return;
      }
    }
  }
}

int InputController::free_gamepad_player() const
{
  for (int player = 0; player < PAD_PLAYER_COUNT; player++) {
    bool used = false;
    for (int i = 0; i < MAX_GAMEPADS; i++) {
      if (m_gamepads[i].gamepad && m_gamepads[i].player == player) {
        used = true;
        break;
      }
    }
    if (!used)
      return player;
  }
  return -1;
}

void InputController::open_gamepad(SDL_JoystickID id)
{
  if (m_num_gamepads >= MAX_GAMEPADS)
    return;

  for (int i = 0; i < MAX_GAMEPADS; i++) {
    if (!m_gamepads[i].gamepad) {
      m_gamepads[i].gamepad = SDL_OpenGamepad(id);
      if (m_gamepads[i].gamepad) {
        /* Extra pads beyond the two controller ports stay open but idle. */
        m_gamepads[i].id = id;
        m_gamepads[i].player = free_gamepad_player();
        m_gamepads[i].axis_x_active = 0;
        m_gamepads[i].axis_y_active = 0;
        m_num_gamepads++;
        std::cout << "Gamepad attached: "
                  << SDL_GetGamepadName(m_gamepads[i].gamepad);
        if (m_gamepads[i].player >= 0)
          std::cout << " (player " << m_gamepads[i].player + 1 << ")";
        std::cout << std::endl;
      }
      break;
    }
  }
}

void InputController::close_gamepad(SDL_JoystickID id)
{
  for (int i = 0; i < MAX_GAMEPADS; i++) {
    if (m_gamepads[i].gamepad && m_gamepads[i].id == id) {
      SDL_CloseGamepad(m_gamepads[i].gamepad);
      m_gamepads[i].gamepad = nullptr;
      m_gamepads[i].id = 0;
      m_gamepads[i].player = -1;
      m_num_gamepads--;
      std::cout << "Gamepad disconnected." << std::endl;
      break;
    }
  }
}

int InputController::gamepad_id_to_player(SDL_JoystickID id)
{
  for (int i = 0; i < MAX_GAMEPADS; i++) {
    if (m_gamepads[i].gamepad && m_gamepads[i].id == id) {
      return m_gamepads[i].player;
    }
  }
  return -1;
}

void InputController::handle_gamepad_button(const SDL_GamepadButtonEvent &event)
{
  const int player = gamepad_id_to_player(event.which);
  if (player < 0 || player >= PAD_PLAYER_COUNT)
    return;

  const auto button = static_cast<SDL_GamepadButton>(event.button);
  for (int slot = 0; slot < PAD_BUTTON_COUNT; slot++) {
    if (m_gamepad_buttons[player][slot] == button) {
      g_gamepad_pads[player].b[slot] = event.down ? 1u : 0u;
      publish_pads();
      return;
    }
  }
}

void InputController::handle_gamepad_axis(const SDL_GamepadAxisEvent &event)
{
  const int player = gamepad_id_to_player(event.which);
  if (player < 0 || player >= PAD_PLAYER_COUNT)
    return;

  const int DEADZONE = 8000;
  PadState &controller = g_gamepad_pads[player];

  if (event.axis == SDL_GAMEPAD_AXIS_LEFTX) {
    if (event.value < -DEADZONE) {
      controller.b[PAD_LEFT] = 1;
      controller.b[PAD_RIGHT] = 0;
    } else if (event.value > DEADZONE) {
      controller.b[PAD_LEFT] = 0;
      controller.b[PAD_RIGHT] = 1;
    } else {
      controller.b[PAD_LEFT] = 0;
      controller.b[PAD_RIGHT] = 0;
    }
  } else if (event.axis == SDL_GAMEPAD_AXIS_LEFTY) {
    if (event.value < -DEADZONE) {
      controller.b[PAD_UP] = 1;
      controller.b[PAD_DOWN] = 0;
    } else if (event.value > DEADZONE) {
      controller.b[PAD_UP] = 0;
      controller.b[PAD_DOWN] = 1;
    } else {
      controller.b[PAD_UP] = 0;
      controller.b[PAD_DOWN] = 0;
    }
  }

  publish_pads();
}
