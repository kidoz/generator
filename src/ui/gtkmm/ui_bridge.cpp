#include "ui_bridge.hpp"
#include "generator_app.hpp"
#include "main_window.hpp"
#include "emulator_core.hpp"
#include "screen_geometry.hpp"
#include "audio_preferences.hpp"
#include "platform/sdl3/audio_output.hpp"

#include "sdl_audio_backend.hpp"
#include "shutdown.hpp"
#include "stream_logger.hpp"
#include "vdp_frame_renderer.hpp"

#include <iostream>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "generator.h"
#include "gtkopts.h"
#include "ui.h"
#include "gensoundp.h"
#include "initcart.h"

using namespace generator;

// Global UI application reference
static Glib::RefPtr<GeneratorApp> g_app;

// Global emulator core instance
std::unique_ptr<EmulatorCore> g_emulator_core;

// Stored argc/argv for ui_loop
static int g_argc = 0;
static char **g_argv = nullptr;

/* Converts VDP scanlines into the fixed-stride ARGB8888 buffer GDK uploads.
   The conversion itself -- the palette cache and the opaque-alpha fixup --
   lives in the shared generator::ui::VdpFrameRenderer. */
class UiBridgeVideo : public IVideoBackend {
public:
  void set_palette(std::span<const uint16_t, 64> cram) override
  {
    renderer_.set_palette(cram);
  }

  void render_line(int line, std::span<const uint8_t> pixels) override
  {
    if (line < 0 || line >= static_cast<int>(VMAXSIZE))
      return;

    renderer_.render_pushed(line, pixels, back_.data() + line * HMAXSIZE);
  }

  void render_line_rgba(int line, std::span<const uint32_t> pixels) override
  {
    if (line < 0 || line >= static_cast<int>(VMAXSIZE))
      return;

    renderer_.render_pushed_rgba(line, pixels, back_.data() + line * HMAXSIZE);
  }

  void present_field() override
  {
    const auto width = renderer_.field_width();
    const int lines = renderer_.end_field();
    if (lines == 0)
      return;
    std::lock_guard lock(mutex_);
    front_.swap(back_);
    width_ = static_cast<int>(width);
    height_ = lines;
  }

  Glib::RefPtr<Glib::Bytes> snapshot(int *width, int *height)
  {
    // Copy under the lock so the worker can reuse this buffer next field.
    std::lock_guard lock(mutex_);
    *width = width_;
    *height = height_;
    if (!height_)
      return {};
    return Glib::Bytes::create(front_.data(),
                               height_ * HMAXSIZE * sizeof(uint32_t));
  }

private:
  generator::ui::VdpFrameRenderer renderer_;
  std::mutex mutex_;
  int width_ = 0;
  int height_ = 0;
  std::vector<uint32_t> front_ = std::vector<uint32_t>(HMAXSIZE * VMAXSIZE);
  std::vector<uint32_t> back_ = std::vector<uint32_t>(HMAXSIZE * VMAXSIZE);
};

Glib::RefPtr<Glib::Bytes> ui_take_frame(int *width, int *height)
{
  *width = 0;
  *height = 0;
  if (!g_emulator_core)
    return {};
  auto &video =
      static_cast<UiBridgeVideo &>(g_emulator_core->get_video_backend());
  return video.snapshot(width, height);
}

bool ui_poll_events()
{
  if (gen_quit) {
    if (g_app) {
      if (auto *window = g_app->get_main_window())
        window->close();
      g_app->quit();
    }
    return false;
  }

  if (g_app && g_app->get_main_window()) {
    g_app->get_main_window()->get_input_controller().poll_sdl_events();
  }

  return true;
}

/* Path of the persisted option file; the directory is created on demand. */
static std::string gtkopts_conf_path()
{
  const char *base = g_get_user_config_dir();
  const std::string dir =
      std::string(base && *base ? base : g_get_home_dir()) + "/generator";
  g_mkdir_with_parents(dir.c_str(), 0700);
  return dir + "/generator.conf";
}

/*** ui_init - called by main() in generator.c ***/
int ui_init(int argc, char *argv[])
{
  g_argc = argc;
  g_argv = argv;

  /* Load persisted options before anything reads them: the input map and
     the preferences dialog both do. On a first run there is no file and
     the documented defaults apply. */
  static const std::string conf_path = gtkopts_conf_path();
  if (g_file_test(conf_path.c_str(), G_FILE_TEST_EXISTS))
    gtkopts_load(conf_path.c_str());

  /* The preferred SDL audio backend has to be set before the audio
     subsystem is initialized, which happens in soundp_start() below. */
  const char *driver = gtkopts_getvalue("audio_driver");
  if (driver && g_strcmp0(driver, "auto") != 0)
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, driver);
  auto audio_settings = generator::gtkui::AudioSettings::load();
  generator::audio::SdlAudioOutput::set_controls(audio_settings.volume,
                                                 audio_settings.muted);

  return 0;
}

/*** ui_loop - enters the main application loop ***/
int ui_loop(void)
{
  try {
    g_emulator_core = std::make_unique<EmulatorCore>(
        std::make_unique<generator::ui::SdlAudioBackend>(),
        std::make_unique<UiBridgeVideo>(),
        std::make_shared<generator::ui::StreamLogger>());
    if (g_emulator_core->audio_start() != 0) {
      std::cerr << "Continuing without sound: no audio device" << std::endl;
    }

    std::span<const uint8_t> initcart_span(initcart, initcart_len);
    auto res = g_emulator_core->load_rom_mem(initcart_span);
    if (!res) {
      std::cerr << "Failed to load splash screen ROM: " << res.error()
                << std::endl;
    }
  } catch (const std::exception &e) {
    std::cerr << "FATAL ERROR: Failed to initialize EmulatorCore: " << e.what()
              << std::endl;
    return 1;
  }

  g_app = GeneratorApp::create();
  const int status = g_app->run(g_argc, g_argv);
  g_app->get_emulator_thread().stop();
  return generator::ui::finish_session(*g_emulator_core) ? status : 1;
}

/* ui_err comes from src/ui/common/ui_error.cpp. */

/*** ui_final - graceful shutdown ***/
void ui_final(void)
{
  gtkopts_save(gtkopts_conf_path().c_str());

  g_emulator_core.reset();
}
