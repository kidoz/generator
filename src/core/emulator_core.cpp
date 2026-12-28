/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "emulator_core.hpp"

#include "emulator_core_impl.hpp"

namespace generator {

EmulatorCore::EmulatorCore(std::unique_ptr<IAudioBackend> audio,
                           std::unique_ptr<IVideoBackend> video,
                           std::shared_ptr<ILogger> logger)
    : m_impl(std::make_unique<Impl>(std::move(audio), std::move(video),
                                    std::move(logger)))
{
}

EmulatorCore::~EmulatorCore() = default;

std::expected<void, std::string>
EmulatorCore::load_media(std::string_view filename,
                         const MediaLoadOptions &options)
{
  return m_impl->load_media(filename, options);
}

MediaInfo EmulatorCore::media_info() const
{
  return m_impl->m_media_info;
}

std::expected<void, std::string>
EmulatorCore::load_rom(std::string_view filename)
{
  return load_media(filename);
}

std::expected<void, std::string>
EmulatorCore::load_rom_mem(std::span<const uint8_t> rom_data)
{
  return m_impl->load_rom_mem(rom_data);
}

std::expected<void, StateError> EmulatorCore::unload_rom()
{
  return m_impl->unload_rom();
}

bool EmulatorCore::rom_loaded() const
{
  return m_impl->m_machine->rom_loaded();
}

void EmulatorCore::run_frame()
{
  if (m_paused) {
    return;
  }
  m_impl->m_machine->run_frame();
}

void EmulatorCore::reset()
{
  m_impl->m_machine->reset();
}

void EmulatorCore::soft_reset()
{
  m_impl->m_machine->soft_reset();
}

void EmulatorCore::pause(bool paused)
{
  m_paused = paused;
  if (paused)
    audio_pause();
  else
    audio_resume();
}

std::expected<void, StateError>
EmulatorCore::save_state(std::string_view filename)
{
  return m_impl->m_machine->save_state(filename);
}

std::expected<void, StateError>
EmulatorCore::load_state(std::string_view filename)
{
  return m_impl->m_machine->load_state(filename);
}

std::expected<std::vector<uint8_t>, StateError> EmulatorCore::capture_state()
{
  return m_impl->m_machine->capture_state();
}

std::expected<void, StateError> EmulatorCore::save_state_slot(int slot)
{
  return m_impl->m_machine->save_state_slot(slot);
}

std::expected<void, StateError> EmulatorCore::load_state_slot(int slot)
{
  return m_impl->m_machine->load_state_slot(slot);
}

time_t EmulatorCore::state_slot_date(int slot) const
{
  return m_impl->m_machine->state_slot_date(slot);
}

std::expected<void, StateError> EmulatorCore::save_sram()
{
  return m_impl->m_machine->save_sram();
}

std::expected<void, StateError> EmulatorCore::load_sram()
{
  return m_impl->m_machine->load_sram();
}

void EmulatorCore::debug_log_zram_to(const char *path)
{
  m_impl->m_machine->debug_log_zram_to(path);
}

void EmulatorCore::set_input(int player, unsigned int up, unsigned int down,
                             unsigned int left, unsigned int right,
                             unsigned int start, unsigned int a, unsigned int b,
                             unsigned int c, unsigned int x, unsigned int y,
                             unsigned int z, unsigned int mode)
{
  m_impl->m_machine->set_input(player, up, down, left, right, start, a, b, c, x,
                               y, z, mode);
}

int EmulatorCore::audio_start()
{
  return m_impl->m_audio->start();
}
void EmulatorCore::audio_stop()
{
  m_impl->m_audio->stop();
}
void EmulatorCore::audio_pause()
{
  m_impl->m_audio->pause();
}
void EmulatorCore::audio_resume()
{
  m_impl->m_audio->resume();
}
int EmulatorCore::audio_samples_buffered() const
{
  return m_impl->m_audio->samples_buffered();
}

void EmulatorCore::set_video_mode(int pal, int autodetect)
{
  m_impl->m_machine->set_video_mode(pal, autodetect);
}

int EmulatorCore::video_mode() const
{
  return m_impl->m_machine->video_mode();
}

unsigned int EmulatorCore::framerate() const
{
  return m_impl->m_machine->framerate();
}

void EmulatorCore::screen_size(int *width, int *height) const
{
  m_impl->m_machine->screen_size(width, height);
}

const t_cartinfo *EmulatorCore::rom_info() const
{
  return m_impl->m_machine->rom_info();
}

const char *EmulatorCore::rom_name() const
{
  return m_impl->m_machine->rom_name();
}

void EmulatorCore::set_debug(int enabled)
{
  m_impl->m_machine->set_debug(enabled);
}

void EmulatorCore::set_loglevel(int level)
{
  m_impl->m_machine->set_loglevel(level);
}

unsigned int EmulatorCore::frame_count() const
{
  return m_impl->m_machine->frame_count();
}

IAudioBackend &EmulatorCore::get_audio_backend() const
{
  return *m_impl->m_audio;
}

IVideoBackend &EmulatorCore::get_video_backend() const
{
  return *m_impl->m_video;
}

ILogger &EmulatorCore::get_logger() const
{
  return *m_impl->m_logger;
}

}  // namespace generator
