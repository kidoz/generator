/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include <gtkmm.h>
#include <adwaita.h>

#include <functional>
#include <string>

#include "audio_preferences.hpp"
#include "gamepad_preferences.hpp"
#include "input_preferences.hpp"
#include "pad_controls.hpp"

class PreferencesDialog : public sigc::trackable {
public:
  /* Live hooks into the core and input controller. begin_gamepad_capture
   * installs a one-shot callback for the selected player's next button press.
   */
  struct InputCallbacks {
    std::function<void()> changed;
    std::function<generator::SystemKind()> current_system;
    std::function<std::string(int)> gamepad_name;
    std::function<void(int, std::function<void(SDL_GamepadButton)>)>
        begin_gamepad_capture;
    std::function<void()> cancel_gamepad_capture;
  };

  PreferencesDialog(Gtk::Window &parent, std::function<void()> video_changed,
                    std::function<void(int)> resize_video,
                    std::function<void()> audio_changed = {},
                    InputCallbacks input_callbacks = {});
  ~PreferencesDialog();

  void present();

private:
  void setup_ui();
  void populate_video_page(AdwPreferencesPage *page);
  void populate_audio_page(AdwPreferencesPage *page);
  void populate_input_page(AdwPreferencesPage *page);
  void populate_firmware_page(AdwPreferencesPage *page);
  void browse_bios(AdwEntryRow *row, const char *title, bool x32 = false);
  void on_firmware_changed(bool x32 = false);
  void firmware_feedback(const std::string &message, bool error,
                         bool x32 = false);
  void on_video_changed();
  void update_video_descriptions();
  void reset_video();
  void on_audio_driver_changed();
  void on_audio_controls_changed();
  void refresh_audio_status();
  void reset_audio();
  void test_audio();
  void stop_audio_test();
  InputSystemProfile selected_input_profile() const;
  int selected_input_player() const;
  bool selected_input_gamepad() const;
  void on_input_selection_changed();
  void rebuild_input_bindings();
  void refresh_input_device_status();
  void start_key_capture(int player, int button, GtkButton *key_button);
  bool on_input_capture_key(guint keyval, guint keycode,
                            Gdk::ModifierType state);
  void cancel_key_capture();
  void start_gamepad_capture(int player, int button, GtkButton *pad_button);
  void apply_gamepad_binding(int player, int button,
                             SDL_GamepadButton sdl_button);
  void cancel_gamepad_capture(bool notify_controller = true);
  void cancel_captures();
  void update_binding_labels();
  void reset_input();
  void set_input_feedback(const std::string &message, bool error);

  Gtk::Window &m_parent;
  std::function<void()> m_video_changed;
  std::function<void(int)> m_resize_video;
  std::function<void()> m_audio_changed;
  InputCallbacks m_input_callbacks;
  std::string m_startup_audio_driver;
  std::vector<generator::gtkui::AudioDriverOption> m_audio_drivers;
  AdwPreferencesDialog *m_dialog{nullptr};
  AdwComboRow *m_aspect_row{nullptr};
  AdwComboRow *m_scaling_row{nullptr};
  AdwComboRow *m_sampling_row{nullptr};
  AdwComboRow *m_scaler_row{nullptr};
  AdwComboRow *m_audio_driver_row{nullptr};
  GtkWidget *m_reset_button{nullptr};
  bool m_updating_video{false};
  AdwSwitchRow *m_audio_mute_row{nullptr};
  GtkWidget *m_volume_scale{nullptr};
  GtkLabel *m_volume_label{nullptr};
  GtkLabel *m_audio_restart_label{nullptr};
  GtkLabel *m_audio_feedback{nullptr};
  AdwActionRow *m_audio_device_row{nullptr};
  GtkWidget *m_audio_test_button{nullptr};
  GtkWidget *m_audio_reset_button{nullptr};
  sigc::connection m_audio_timer;
  sigc::connection m_audio_test_timer;
  bool m_updating_audio{false};
  bool m_testing_audio{false};
  generator::gtkui::InputSettings m_input_settings;
  generator::gtkui::GamepadSettings m_gamepad_settings;
  Glib::RefPtr<Gtk::EventControllerKey> m_input_key_controller;
  AdwComboRow *m_input_system_row{nullptr};
  AdwComboRow *m_input_configure_row{nullptr};
  AdwPreferencesGroup *m_input_directions_group{nullptr};
  AdwPreferencesGroup *m_input_buttons_group{nullptr};
  AdwPreferencesGroup *m_input_device_group{nullptr};
  GtkLabel *m_input_device_status{nullptr};
  GtkWidget *m_input_rows[PAD_BUTTON_COUNT]{};
  GtkWidget *m_input_binding_buttons[PAD_BUTTON_COUNT]{};
  GtkWidget *m_input_reset_button{nullptr};
  GtkLabel *m_input_feedback{nullptr};
  GtkWidget *m_capture_widget{nullptr};
  int m_capture_player{-1};
  int m_capture_button{-1};
  GtkWidget *m_gamepad_capture_widget{nullptr};
  int m_gamepad_capture_player{-1};
  int m_gamepad_capture_button{-1};
  AdwEntryRow *m_bios_path_row{nullptr};
  AdwComboRow *m_bios_region_row{nullptr};
  GtkWidget *m_bios_browse_button{nullptr};
  GtkLabel *m_bios_feedback{nullptr};
  AdwEntryRow *m_x32_master_row{nullptr};
  AdwEntryRow *m_x32_slave_row{nullptr};
  GtkWidget *m_x32_master_browse_button{nullptr};
  GtkWidget *m_x32_slave_browse_button{nullptr};
  GtkLabel *m_x32_feedback{nullptr};
  Glib::RefPtr<Gio::Cancellable> m_bios_cancellable;
};
