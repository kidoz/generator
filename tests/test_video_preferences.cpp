/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Real GTK controls and render nodes, with a fixed source field and no
 * audio device or emulation required. */

#include "preferences_dialog.hpp"
#include "firmware_preferences.hpp"
#include "gamepad_preferences.hpp"
#include "input_preferences.hpp"
#include "emulator_view.hpp"
#include "emulator_thread.hpp"
#include "generator_app.hpp"
#include "input_controller.hpp"
#include "ui_bridge.hpp"
#include "screen_geometry.hpp"
#include "platform/sdl3/audio_output.hpp"
#include "gensoundp.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <gdk/gdkkeysyms.h>

#include <chrono>
#include <cstring>
#include <functional>
#include <filesystem>
#include <fstream>
#include <thread>

std::unique_ptr<generator::EmulatorCore> g_emulator_core;
Glib::RefPtr<GeneratorApp> g_app;
volatile sig_atomic_t gen_quit = 0;

void InputController::poll_sdl_events()
{
}

Glib::RefPtr<Glib::Bytes> ui_take_frame(int *width, int *height)
{
  *width = 320;
  *height = 224;
  std::vector<uint32_t> pixels(static_cast<size_t>(HMAXSIZE) * *height,
                               0xff3966cc);
  return Glib::Bytes::create(pixels.data(), pixels.size() * 4);
}

namespace {

bool init_gtk()
{
  if (!gtk_init_check())
    return false;
  static auto app = Gtk::Application::create(
      "org.generator.VideoTest", Gio::Application::Flags::NON_UNIQUE);
  app->register_application();
  adw_init();
  return true;
}

void spin_for(std::chrono::milliseconds duration)
{
  auto until = std::chrono::steady_clock::now() + duration;
  auto context = Glib::MainContext::get_default();
  do {
    while (context->pending())
      context->iteration(false);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while (std::chrono::steady_clock::now() < until);
}

GtkWidget *find(GtkWidget *root,
                const std::function<bool(GtkWidget *)> &predicate)
{
  if (predicate(root))
    return root;
  for (auto *child = gtk_widget_get_first_child(root); child;
       child = gtk_widget_get_next_sibling(child))
    if (auto *match = find(child, predicate))
      return match;
  return nullptr;
}

GtkWidget *find_in_windows(Gtk::Window &parent,
                           const std::function<bool(GtkWidget *)> &predicate)
{
  if (auto *match = find(GTK_WIDGET(parent.gobj()), predicate))
    return match;
  // AdwDialog uses a separate transient window on a plain GtkWindow.
  auto *windows = gtk_window_get_toplevels();
  for (guint i = 0; i < g_list_model_get_n_items(windows); ++i) {
    auto *window = GTK_WIDGET(g_list_model_get_item(windows, i));
    auto *match =
        gtk_widget_get_visible(window) ? find(window, predicate) : nullptr;
    g_object_unref(window);
    if (match)
      return match;
  }
  return nullptr;
}

AdwComboRow *row(Gtk::Window &parent, const char *title)
{
  return ADW_COMBO_ROW(find_in_windows(parent, [title](auto *widget) {
    return ADW_IS_COMBO_ROW(widget) &&
           std::strcmp(
               adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)),
               title) == 0;
  }));
}

GtkWidget *button(Gtk::Window &parent, const char *label)
{
  return find_in_windows(parent, [label](auto *widget) {
    const char *text = GTK_IS_BUTTON(widget)
                           ? gtk_button_get_label(GTK_BUTTON(widget))
                           : nullptr;
    return text && std::strcmp(text, label) == 0;
  });
}

struct SettingsScope {
  generator::gtkui::VideoSettings previous =
      generator::gtkui::VideoSettings::load();
  SettingsScope()
  {
    generator::gtkui::VideoSettings{}.save();
  }
  ~SettingsScope()
  {
    previous.save();
  }
};

GskRenderNode *snapshot(EmulatorView &view)
{
  auto *snapshot = gtk_snapshot_new();
  GTK_WIDGET_GET_CLASS(view.gobj())
      ->snapshot(GTK_WIDGET(view.gobj()), snapshot);
  return gtk_snapshot_free_to_node(snapshot);
}

}  // namespace

TEST_CASE("video preferences apply immediately, restore selections, and reset "
          "together",
          "[video][gtk]")
{
  using namespace std::chrono_literals;
  using namespace generator::gtkui;
  if (!init_gtk())
    SKIP("GTK display unavailable");
  SettingsScope settings;
  Gtk::Window parent;
  parent.set_default_size(900, 850);
  parent.present();
  int changes = 0;
  int resized = 0;
  PreferencesDialog preferences(
      parent, [&] { ++changes; }, [&](int factor) { resized = factor; });
  preferences.present();
  spin_for(100ms);
  auto *aspect = row(parent, "Aspect ratio");
  auto *scaling = row(parent, "Scaling");
  auto *filter = row(parent, "Upscaling filter");
  REQUIRE(aspect != nullptr);
  REQUIRE(scaling != nullptr);
  REQUIRE(filter != nullptr);
  CHECK(g_list_model_get_n_items(adw_combo_row_get_model(filter)) == 9);
  adw_combo_row_set_selected(aspect, 2);
  CHECK_FALSE(gtk_widget_get_sensitive(GTK_WIDGET(scaling)));
  adw_combo_row_set_selected(aspect, 1);
  CHECK(gtk_widget_get_sensitive(GTK_WIDGET(scaling)));
  adw_combo_row_set_selected(scaling, 1);
  adw_combo_row_set_selected(filter, 8);
  CHECK(VideoSettings::load().aspect == AspectRatio::PIXELS);
  CHECK(VideoSettings::load().scaling == ScalingMode::INTEGER);
  CHECK(VideoSettings::load().scaler == Scaler::XBRZ6X);
  CHECK(changes == 4);
  auto *three = button(parent, "3×");
  REQUIRE(three != nullptr);
  g_signal_emit_by_name(three, "clicked");
  CHECK(resized == 3);
  auto *dialog = find_in_windows(
      parent, [](auto *widget) { return ADW_IS_PREFERENCES_DIALOG(widget); });
  REQUIRE(dialog != nullptr);
  adw_dialog_force_close(ADW_DIALOG(dialog));
  spin_for(100ms);
  preferences.present();
  spin_for(100ms);
  REQUIRE(row(parent, "Upscaling filter") != nullptr);
  CHECK(adw_combo_row_get_selected(row(parent, "Upscaling filter")) == 8);
  auto *reset = button(parent, "Reset video settings");
  REQUIRE(reset != nullptr);
  int before_reset = changes;
  g_signal_emit_by_name(reset, "clicked");
  CHECK(VideoSettings::load() == VideoSettings{});
  CHECK(changes == before_reset + 1);
}

TEST_CASE(
    "paused video rebuilds its texture when the filter or sampling changes",
    "[video][gtk]")
{
  using namespace std::chrono_literals;
  using namespace generator::gtkui;
  if (!init_gtk())
    SKIP("GTK display unavailable");
  SettingsScope settings;
  EmulatorThread worker;
  EmulatorView view(worker);
  Gtk::Window window;
  window.set_default_size(800, 600);
  window.set_child(view);
  window.present();
  worker.render_complete.store(1);
  spin_for(100ms);
  CHECK(view.sample_frames() == 1);
  auto *node = snapshot(view);
  REQUIRE(node != nullptr);
  REQUIRE(gsk_render_node_get_node_type(node) == GSK_TEXTURE_SCALE_NODE);
  CHECK(gdk_texture_get_width(gsk_texture_scale_node_get_texture(node)) == 320);
  CHECK(gsk_texture_scale_node_get_filter(node) == GSK_SCALING_FILTER_NEAREST);
  gsk_render_node_unref(node);
  VideoSettings custom;
  custom.scaler = Scaler::XBRZ6X;
  custom.sampling = Sampling::LINEAR;
  view.set_video_settings(custom);
  node = snapshot(view);
  REQUIRE(node != nullptr);
  CHECK(gdk_texture_get_width(gsk_texture_scale_node_get_texture(node)) ==
        1920);
  CHECK(gdk_texture_get_height(gsk_texture_scale_node_get_texture(node)) ==
        1344);
  CHECK(gsk_texture_scale_node_get_filter(node) == GSK_SCALING_FILTER_LINEAR);
  CHECK(view.source_width() == 320);
  CHECK(view.source_height() == 224);
  CHECK(view.sample_frames() == 0);
  gsk_render_node_unref(node);
}

namespace {

struct AudioSettingsScope {
  generator::gtkui::AudioSettings previous =
      generator::gtkui::AudioSettings::load();
  AudioSettingsScope()
  {
    generator::gtkui::AudioSettings{}.save();
    generator::audio::SdlAudioOutput::set_controls(100, false);
  }
  ~AudioSettingsScope()
  {
    soundp_stop();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    previous.save();
    generator::audio::SdlAudioOutput::set_controls(previous.volume,
                                                   previous.muted);
  }
};

AdwSwitchRow *mute_row(Gtk::Window &parent)
{
  return ADW_SWITCH_ROW(find_in_windows(parent, [](auto *widget) {
    return ADW_IS_SWITCH_ROW(widget) &&
           std::strcmp(
               adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)),
               "Mute") == 0;
  }));
}

GtkWidget *restart_notice(Gtk::Window &parent)
{
  return find_in_windows(parent, [](auto *widget) {
    return GTK_IS_LABEL(widget) &&
           std::strcmp(gtk_label_get_text(GTK_LABEL(widget)),
                       "Restart Generator to use the selected backend.") == 0;
  });
}

}  // namespace

TEST_CASE("audio controls apply gain and reset independently of video",
          "[audio][gtk]")
{
  using namespace std::chrono_literals;
  using namespace generator::gtkui;
  using generator::audio::SdlAudioOutput;
  if (!init_gtk())
    SKIP("GTK display unavailable");
  AudioSettingsScope audio;
  SettingsScope video;
  VideoSettings custom;
  custom.aspect = AspectRatio::PIXELS;
  REQUIRE(custom.save());
  SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
  REQUIRE(soundp_start() == 0);
  Gtk::Window parent;
  parent.set_default_size(900, 850);
  parent.present();
  int audio_changes = 0;
  PreferencesDialog preferences(
      parent, [] {}, [](int) {}, [&] { ++audio_changes; });
  preferences.present();
  spin_for(100ms);
  auto *slider = find_in_windows(
      parent, [](auto *widget) { return GTK_IS_SCALE(widget); });
  auto *mute = mute_row(parent);
  REQUIRE(slider != nullptr);
  REQUIRE(mute != nullptr);
  gtk_range_set_value(GTK_RANGE(slider), 37);
  CHECK(AudioSettings::load().volume == 37);
  CHECK(SdlAudioOutput::status().gain == Catch::Approx(0.37));
  adw_switch_row_set_active(mute, true);
  CHECK(AudioSettings::load().volume == 37);
  CHECK(AudioSettings::load().muted);
  CHECK(SdlAudioOutput::status().gain == 0);
  gtk_range_set_value(GTK_RANGE(slider), 60);
  CHECK(SdlAudioOutput::status().gain == 0);
  adw_switch_row_set_active(mute, false);
  CHECK(SdlAudioOutput::status().gain == Catch::Approx(0.60));
  CHECK(audio_changes == 4);
  auto *backend = row(parent, "Preferred backend");
  REQUIRE(backend != nullptr);
  REQUIRE(g_list_model_get_n_items(adw_combo_row_get_model(backend)) > 1);
  adw_combo_row_set_selected(backend, 1);
  CHECK(SdlAudioOutput::status().driver == "dummy");
  auto *notice = restart_notice(parent);
  REQUIRE(notice != nullptr);
  CHECK(gtk_widget_get_visible(notice));
  auto *reset = button(parent, "Reset audio settings");
  REQUIRE(reset != nullptr);
  g_signal_emit_by_name(reset, "clicked");
  CHECK(AudioSettings::load() == AudioSettings{});
  CHECK(SdlAudioOutput::status().gain == 1);
  CHECK(VideoSettings::load() == custom);
  CHECK_FALSE(gtk_widget_get_visible(notice));
  CHECK(audio_changes == 5);
  auto *test = button(parent, "Test sound");
  REQUIRE(test != nullptr);
  CHECK_FALSE(gtk_widget_get_sensitive(
      test));  // Dummy deliberately has no speaker output.
}

TEST_CASE("unavailable audio choices and pending restart survive reopening "
          "preferences",
          "[audio][gtk]")
{
  using namespace std::chrono_literals;
  using namespace generator::gtkui;
  if (!init_gtk())
    SKIP("GTK display unavailable");
  AudioSettingsScope audio;
  AudioSettings saved;
  saved.driver = "missing-backend";
  REQUIRE(saved.save());
  Gtk::Window parent;
  parent.set_default_size(900, 850);
  parent.present();
  PreferencesDialog preferences(parent, [] {}, [](int) {});
  preferences.present();
  spin_for(100ms);
  auto *backend = row(parent, "Preferred backend");
  REQUIRE(backend != nullptr);
  auto *item = adw_combo_row_get_selected_item(backend);
  REQUIRE(GTK_IS_STRING_OBJECT(item));
  CHECK(std::string(gtk_string_object_get_string(GTK_STRING_OBJECT(item))) ==
        "missing-backend (unavailable)");
  CHECK(AudioSettings::load().driver == "missing-backend");
  adw_combo_row_set_selected(backend, 0);
  auto *notice = restart_notice(parent);
  REQUIRE(notice != nullptr);
  CHECK(gtk_widget_get_visible(notice));
  auto *dialog = find_in_windows(
      parent, [](auto *widget) { return ADW_IS_PREFERENCES_DIALOG(widget); });
  REQUIRE(dialog != nullptr);
  adw_dialog_force_close(ADW_DIALOG(dialog));
  spin_for(100ms);
  preferences.present();
  spin_for(100ms);
  notice = restart_notice(parent);
  REQUIRE(notice != nullptr);
  CHECK(gtk_widget_get_visible(notice));
  CHECK(adw_combo_row_get_selected(row(parent, "Preferred backend")) == 0);
  auto *test = button(parent, "Test sound");
  REQUIRE(test != nullptr);
  CHECK_FALSE(gtk_widget_get_sensitive(test));
}

TEST_CASE("firmware preferences validate BIOS paths and restore the region",
          "[firmware][gtk]")
{
  using namespace std::chrono_literals;
  using namespace generator::gtkui;
  if (!init_gtk())
    SKIP("GTK display unavailable");
  struct FirmwareScope {
    FirmwareSettings previous = FirmwareSettings::load();
    std::filesystem::path root =
        std::filesystem::current_path() / "test_gtk_firmware_files";
    FirmwareScope()
    {
      std::filesystem::create_directories(root);
      FirmwareSettings{}.save();
    }
    ~FirmwareScope()
    {
      previous.save();
      std::filesystem::remove_all(root);
    }
  } settings;
  auto bios = settings.root / "BIOS with spaces.bin";
  {
    std::vector<char> bytes(128 * 1024);
    std::ofstream out{bios, std::ios::binary};
    out.write(bytes.data(), (std::streamsize)bytes.size());
  }
  Gtk::Window parent;
  parent.set_default_size(900, 850);
  parent.present();
  PreferencesDialog preferences(parent, [] {}, [](int) {});
  preferences.present();
  spin_for(100ms);
  auto find_path = [&](const char *title = "BIOS file") {
    return find_in_windows(parent, [title](auto *widget) {
      return ADW_IS_ENTRY_ROW(widget) &&
             std::strcmp(
                 adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)),
                 title) == 0;
    });
  };
  auto *path = find_path();
  auto *region = row(parent, "BIOS region");
  REQUIRE(path != nullptr);
  REQUIRE(region != nullptr);
  CHECK(g_list_model_get_n_items(adw_combo_row_get_model(region)) == 3);
  REQUIRE(button(parent, "Browse…") != nullptr);
  gtk_editable_set_text(GTK_EDITABLE(path), bios.c_str());
  g_signal_emit_by_name(path, "apply");
  adw_combo_row_set_selected(region, 2);
  CHECK(FirmwareSettings::load().sega_cd_bios == bios.string());
  CHECK(FirmwareSettings::load().sega_cd_region ==
        generator::SegaCdRegion::Europe);

  auto bad_bios = settings.root / "short.bin";
  {
    std::ofstream out{bad_bios};
    out << "short";
  }
  auto *master = find_path("Master SH-2 BIOS file");
  auto *slave = find_path("Slave SH-2 BIOS file");
  REQUIRE(master != nullptr);
  REQUIRE(slave != nullptr);
  gtk_editable_set_text(GTK_EDITABLE(master), bad_bios.c_str());
  g_signal_emit_by_name(master, "apply");
  CHECK(FirmwareSettings::load().x32_master_boot == bad_bios.string());
  CHECK_FALSE(FirmwareSettings::load().media_options().x32_firmware);
  gtk_editable_set_text(GTK_EDITABLE(slave), bad_bios.c_str());
  g_signal_emit_by_name(slave, "apply");
  REQUIRE(FirmwareSettings::load().media_options().x32_firmware);
  CHECK(FirmwareSettings::load().sega_cd_bios == bios.string());
  gtk_editable_set_text(GTK_EDITABLE(master), bios.c_str());
  g_signal_emit_by_name(master, "apply");
  CHECK(FirmwareSettings::load().x32_master_boot == bad_bios.string());
  REQUIRE(find_in_windows(parent, [](auto *widget) {
            return GTK_IS_LABEL(widget) &&
                   gtk_widget_has_css_class(widget, "error") &&
                   std::strstr(gtk_label_get_text(GTK_LABEL(widget)),
                               "32X master");
          }) != nullptr);
  gtk_editable_set_text(GTK_EDITABLE(path), bad_bios.c_str());
  g_signal_emit_by_name(path, "apply");
  CHECK(FirmwareSettings::load().sega_cd_bios == bios.string());
  auto *error = find_in_windows(parent, [](auto *widget) {
    return GTK_IS_LABEL(widget) && gtk_widget_has_css_class(widget, "error") &&
           std::strstr(gtk_label_get_text(GTK_LABEL(widget)), "128 KiB");
  });
  REQUIRE(error != nullptr);
  gtk_editable_set_text(GTK_EDITABLE(path), "");
  g_signal_emit_by_name(path, "apply");
  CHECK_FALSE(FirmwareSettings::load().media_options().sega_cd_firmware);
  gtk_editable_set_text(GTK_EDITABLE(path), bios.c_str());
  g_signal_emit_by_name(path, "apply");
  auto *dialog = find_in_windows(
      parent, [](auto *widget) { return ADW_IS_PREFERENCES_DIALOG(widget); });
  REQUIRE(dialog != nullptr);
  adw_dialog_force_close(ADW_DIALOG(dialog));
  spin_for(100ms);
  preferences.present();
  spin_for(100ms);
  path = find_path();
  REQUIRE(path != nullptr);
  CHECK(std::string(gtk_editable_get_text(GTK_EDITABLE(path))) ==
        bios.string());
  REQUIRE(row(parent, "BIOS region") != nullptr);
  CHECK(adw_combo_row_get_selected(row(parent, "BIOS region")) == 2);
  master = find_path("Master SH-2 BIOS file");
  slave = find_path("Slave SH-2 BIOS file");
  REQUIRE(master != nullptr);
  REQUIRE(slave != nullptr);
  CHECK(std::string(gtk_editable_get_text(GTK_EDITABLE(master))) ==
        bad_bios.string());
  CHECK(std::string(gtk_editable_get_text(GTK_EDITABLE(slave))) ==
        bad_bios.string());
  gtk_editable_set_text(GTK_EDITABLE(master), "");
  g_signal_emit_by_name(master, "apply");
  CHECK_FALSE(FirmwareSettings::load().media_options().x32_firmware);
  CHECK(FirmwareSettings::load().sega_cd_bios == bios.string());
}

namespace {

struct InputSettingsScope {
  generator::gtkui::InputSettings keys =
      generator::gtkui::InputSettings::load();
  generator::gtkui::GamepadSettings pads =
      generator::gtkui::GamepadSettings::load();
  InputSettingsScope()
  {
    generator::gtkui::InputSettings::defaults().save();
    generator::gtkui::GamepadSettings::defaults().save();
  }
  ~InputSettingsScope()
  {
    keys.save();
    pads.save();
  }
};

GtkWidget *input_page(Gtk::Window &parent)
{
  return find_in_windows(parent, [](auto *widget) {
    return ADW_IS_PREFERENCES_PAGE(widget) &&
           std::strcmp(
               adw_preferences_page_get_title(ADW_PREFERENCES_PAGE(widget)),
               "Input") == 0;
  });
}

GtkWidget *preferences_group(Gtk::Window &parent, const char *title)
{
  return find_in_windows(parent, [title](auto *widget) {
    return ADW_IS_PREFERENCES_GROUP(widget) &&
           std::strcmp(
               adw_preferences_group_get_title(ADW_PREFERENCES_GROUP(widget)),
               title) == 0;
  });
}

GtkWidget *button_in(GtkWidget *root, const char *label)
{
  return find(root, [label](auto *widget) {
    const char *text = GTK_IS_BUTTON(widget)
                           ? gtk_button_get_label(GTK_BUTTON(widget))
                           : nullptr;
    return text && std::strcmp(text, label) == 0;
  });
}

GtkWidget *action_row_in(GtkWidget *root, const char *title)
{
  return find(root, [title](auto *widget) {
    return ADW_IS_ACTION_ROW(widget) &&
           std::strcmp(
               adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)),
               title) == 0;
  });
}

/* Deliver a key press through the page's capture-phase controller, as
 * the focused key button would in a real session. */
bool press_key(GtkWidget *page, guint keyval)
{
  GListModel *controllers = gtk_widget_observe_controllers(page);
  bool handled = false;
  for (guint i = 0; i < g_list_model_get_n_items(controllers) && !handled;
       ++i) {
    auto *controller = g_list_model_get_item(controllers, i);
    if (GTK_IS_EVENT_CONTROLLER_KEY(controller)) {
      gboolean result = FALSE;
      g_signal_emit_by_name(controller, "key-pressed", keyval, 0,
                            (GdkModifierType)0, &result);
      handled = result;
    }
    g_object_unref(controller);
  }
  g_object_unref(controllers);
  return handled;
}

}  // namespace

TEST_CASE("input preferences capture keys, reject conflicts and reset",
          "[input][gtk]")
{
  using namespace std::chrono_literals;
  using namespace generator::gtkui;
  if (!init_gtk())
    SKIP("GTK display unavailable");
  InputSettingsScope settings;
  Gtk::Window parent;
  parent.set_default_size(900, 850);
  parent.present();
  int input_changes = 0;
  PreferencesDialog preferences(
      parent, [] {}, [](int) {}, [] {},
      PreferencesDialog::InputCallbacks{
          .changed = [&] { ++input_changes; },
          .current_system = [] { return generator::SystemKind::MasterSystem; },
      });
  preferences.present();
  spin_for(100ms);

  auto *page = input_page(parent);
  REQUIRE(page != nullptr);
  REQUIRE(adw_combo_row_get_selected(row(parent, "Settings for")) == 0);
  auto *up = button_in(preferences_group(parent, "Directions"), "Up");
  REQUIRE(up != nullptr);

  g_signal_emit_by_name(up, "clicked");
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "Press a key…");
  CHECK(press_key(page, GDK_KEY_q));
  CHECK(InputSettings::load().keys[0][PAD_UP] == GDK_KEY_q);
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "Q");
  CHECK(input_changes == 1);

  // A key already assigned to another slot is refused and explained.
  g_signal_emit_by_name(up, "clicked");
  CHECK(press_key(page, GDK_KEY_Down));
  CHECK(InputSettings::load().keys[0][PAD_UP] == GDK_KEY_q);
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "Q");
  CHECK(input_changes == 1);
  CHECK(find_in_windows(parent, [](auto *widget) {
          return GTK_IS_LABEL(widget) &&
                 gtk_widget_has_css_class(widget, "error") &&
                 std::strstr(gtk_label_get_text(GTK_LABEL(widget)),
                             "already used by Player 1 Down");
        }) != nullptr);

  // Escape abandons the capture and keeps the previous binding.
  g_signal_emit_by_name(up, "clicked");
  CHECK(press_key(page, GDK_KEY_Escape));
  CHECK(InputSettings::load().keys[0][PAD_UP] == GDK_KEY_q);
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "Q");

  auto *reset = button(parent, "Reset these bindings");
  REQUIRE(reset != nullptr);
  g_signal_emit_by_name(reset, "clicked");
  CHECK(InputSettings::load() == InputSettings::defaults());
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "Up");
  CHECK(input_changes == 2);

  auto *buttons = preferences_group(parent, "Buttons");
  REQUIRE(action_row_in(buttons, "Button 1") != nullptr);
  REQUIRE(action_row_in(buttons, "Button 2") != nullptr);
  REQUIRE(action_row_in(buttons, "Pause") != nullptr);
  CHECK(action_row_in(buttons, "C") == nullptr);
  adw_combo_row_set_selected(row(parent, "Configure"), 2);
  buttons = preferences_group(parent, "Buttons");
  REQUIRE(action_row_in(buttons, "Button 1") != nullptr);
  CHECK(action_row_in(buttons, "Pause") == nullptr);
}

TEST_CASE(
    "gamepad preferences capture per player and reset the selected device",
    "[input][gtk]")
{
  using namespace std::chrono_literals;
  using namespace generator::gtkui;
  if (!init_gtk())
    SKIP("GTK display unavailable");
  InputSettingsScope settings;
  Gtk::Window parent;
  parent.set_default_size(900, 850);
  parent.present();
  std::function<void(SDL_GamepadButton)> pending_capture;
  int input_changes = 0;
  int gamepad_cancels = 0;
  int capture_player = -1;
  PreferencesDialog preferences(
      parent, [] {}, [](int) {}, [] {},
      PreferencesDialog::InputCallbacks{
          .changed = [&] { ++input_changes; },
          .gamepad_name = [](int) { return std::string("Test Gamepad"); },
          .begin_gamepad_capture =
              [&](int player, std::function<void(SDL_GamepadButton)> callback) {
                capture_player = player;
                pending_capture = std::move(callback);
              },
          .cancel_gamepad_capture =
              [&] {
                ++gamepad_cancels;
                pending_capture = nullptr;
              },
      });
  preferences.present();
  spin_for(100ms);

  auto *page = input_page(parent);
  REQUIRE(page != nullptr);
  adw_combo_row_set_selected(row(parent, "Configure"), 1);
  auto *player1 = preferences_group(parent, "Directions");
  REQUIRE(player1 != nullptr);
  auto *up = button_in(player1, "D-pad Up");
  REQUIRE(up != nullptr);

  g_signal_emit_by_name(up, "clicked");
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "Press a button…");
  REQUIRE(pending_capture);
  CHECK(capture_player == 0);
  pending_capture(SDL_GAMEPAD_BUTTON_NORTH);
  CHECK(GamepadSettings::load().buttons[0][PAD_UP] == SDL_GAMEPAD_BUTTON_NORTH);
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "North (Y)");
  CHECK(input_changes == 1);

  // Buttons already used by another slot of the same player are refused.
  g_signal_emit_by_name(up, "clicked");
  REQUIRE(pending_capture);
  pending_capture(SDL_GAMEPAD_BUTTON_SOUTH);
  CHECK(GamepadSettings::load().buttons[0][PAD_UP] == SDL_GAMEPAD_BUTTON_NORTH);
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "North (Y)");
  CHECK(input_changes == 1);
  CHECK(find_in_windows(parent, [](auto *widget) {
          return GTK_IS_LABEL(widget) &&
                 gtk_widget_has_css_class(widget, "error") &&
                 std::strstr(gtk_label_get_text(GTK_LABEL(widget)),
                             "already used by Player 1 A");
        }) != nullptr);

  // The other player's gamepad is a separate device, so it may reuse a
  // button that Player 1 already maps. Free South on Player 2 first.
  adw_combo_row_set_selected(row(parent, "Configure"), 3);
  auto *player2_buttons = preferences_group(parent, "Buttons");
  REQUIRE(player2_buttons != nullptr);
  auto *a2 = button_in(player2_buttons, "South (A)");
  REQUIRE(a2 != nullptr);
  g_signal_emit_by_name(a2, "clicked");
  REQUIRE(pending_capture);
  CHECK(capture_player == 1);
  pending_capture(SDL_GAMEPAD_BUTTON_NORTH);
  CHECK(GamepadSettings::load().buttons[1][PAD_A] == SDL_GAMEPAD_BUTTON_NORTH);
  CHECK(input_changes == 2);

  auto *up2 = button_in(preferences_group(parent, "Directions"), "D-pad Up");
  REQUIRE(up2 != nullptr);
  g_signal_emit_by_name(up2, "clicked");
  REQUIRE(pending_capture);
  pending_capture(SDL_GAMEPAD_BUTTON_SOUTH);
  CHECK(GamepadSettings::load().buttons[1][PAD_UP] == SDL_GAMEPAD_BUTTON_SOUTH);
  CHECK(input_changes == 3);

  // Escape abandons a pending gamepad capture.
  adw_combo_row_set_selected(row(parent, "Configure"), 1);
  up = button_in(preferences_group(parent, "Directions"), "North (Y)");
  REQUIRE(up != nullptr);
  g_signal_emit_by_name(up, "clicked");
  CHECK(press_key(page, GDK_KEY_Escape));
  CHECK(GamepadSettings::load().buttons[0][PAD_UP] == SDL_GAMEPAD_BUTTON_NORTH);
  CHECK(gamepad_cancels == 1);
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "North (Y)");

  auto *reset = button(parent, "Reset these bindings");
  REQUIRE(reset != nullptr);
  g_signal_emit_by_name(reset, "clicked");
  const auto gamepad_defaults = GamepadSettings::defaults();
  const auto reset_settings = GamepadSettings::load();
  CHECK(reset_settings.buttons[0] == gamepad_defaults.buttons[0]);
  CHECK(reset_settings.buttons[1][PAD_A] == SDL_GAMEPAD_BUTTON_NORTH);
  CHECK(reset_settings.buttons[1][PAD_UP] == SDL_GAMEPAD_BUTTON_SOUTH);
  CHECK(InputSettings::load() == InputSettings::defaults());
  CHECK(std::string(gtk_button_get_label(GTK_BUTTON(up))) == "D-pad Up");
  CHECK(input_changes == 4);
}
