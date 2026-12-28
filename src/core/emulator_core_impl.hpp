/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "emulator_core.hpp"
#include "emulator_machine.hpp"

namespace generator {

struct EmulatorCore::Impl {
  Impl(std::unique_ptr<IAudioBackend> audio,
       std::unique_ptr<IVideoBackend> video, std::shared_ptr<ILogger> logger);

  std::unique_ptr<IAudioBackend> m_audio;
  std::unique_ptr<IVideoBackend> m_video;
  std::shared_ptr<ILogger> m_logger;
  std::unique_ptr<EmulatorMachine> m_machine;
  MediaInfo m_media_info{};

  std::expected<void, std::string> load_candidate(EmulatorMachine &candidate,
                                                  std::span<const uint8_t> data,
                                                  std::string_view filename);
  std::expected<void, std::string>
  load_detected(const MediaInfo &info, std::span<const uint8_t> data,
                std::string_view filename, const MediaLoadOptions &options);
  std::expected<void, std::string> load_x32(const MediaInfo &info,
                                            std::span<const uint8_t> data,
                                            std::string_view filename,
                                            const MediaLoadOptions &options);
  std::expected<void, std::string> load_disc(const MediaInfo &info,
                                             std::string_view filename,
                                             const MediaLoadOptions &options);
  std::expected<void, std::string> load_media(std::string_view filename,
                                              const MediaLoadOptions &options);
  std::expected<void, std::string>
  load_rom_mem(std::span<const uint8_t> rom_data);
  std::expected<void, StateError> unload_rom();
};

}  // namespace generator
