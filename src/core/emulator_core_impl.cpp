/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "emulator_core_impl.hpp"

#include "machine.hpp"
#include "media_detect.hpp"
#include "segacd/disc.hpp"
#include "segacd/firmware.hpp"
#include "segacd/sega_cd.hpp"
#include "sms/sms_machine.hpp"
#include "x32/x32.hpp"

#include <ctime>
#include <utility>

namespace generator {

namespace {

std::expected<void, std::string> unsupported_system(const MediaInfo &info)
{
  return std::unexpected(std::string(system_name(info.system)) +
                         " support is not implemented yet");
}

struct X32BootImages {
  std::vector<uint8_t> master;
  std::vector<uint8_t> slave;
};

std::expected<X32BootImages, std::string>
read_x32_boot_images(const MediaLoadOptions &options)
{
  if (!options.x32_firmware) {
    return std::unexpected("32X master and slave boot ROMs are required; set "
                           "MediaLoadOptions::x32_firmware");
  }
  auto master = read_media_file(options.x32_firmware->master_boot.string());
  if (!master)
    return std::unexpected(master.error());
  auto slave = read_media_file(options.x32_firmware->slave_boot.string());
  if (!slave)
    return std::unexpected(slave.error());
  if (master->empty() || master->size() > 0x10000 || slave->empty() ||
      slave->size() > 0x10000) {
    return std::unexpected("32X boot ROMs must be 1 byte to 64 KiB each");
  }
  return X32BootImages{std::move(*master), std::move(*slave)};
}

}  // namespace

EmulatorCore::Impl::Impl(std::unique_ptr<IAudioBackend> audio,
                         std::unique_ptr<IVideoBackend> video,
                         std::shared_ptr<ILogger> logger)
    : m_audio(std::move(audio)), m_video(std::move(video)),
      m_logger(std::move(logger)), m_machine(std::make_unique<Machine>(
                                       m_audio.get(), m_video.get(), m_logger))
{
  m_logger->log(LogLevel::Verbose, "core: machine created");
}

std::expected<void, std::string>
EmulatorCore::Impl::load_candidate(EmulatorMachine &candidate,
                                   std::span<const uint8_t> data,
                                   std::string_view filename)
{
  // Different discs can share a BIOS and its backup RAM file.
  if (!m_machine->flush_battery())
    return std::unexpected("Could not save battery RAM for the current game");
  return candidate.load_rom_mem(data, filename);
}

std::expected<void, std::string> EmulatorCore::Impl::load_detected(
    const MediaInfo &info, std::span<const uint8_t> data,
    std::string_view filename, const MediaLoadOptions &options)
{
  if (info.system == SystemKind::X32) {
    return load_x32(info, data, filename, options);
  }
  if (info.system != SystemKind::MegaDrive &&
      info.system != SystemKind::MasterSystem) {
    return unsupported_system(info);
  }

  if (m_machine->system_kind() == info.system) {
    auto result = m_machine->load_rom_mem(data, filename);
    if (result) {
      m_media_info = info;
    }
    return result;
  }

  std::unique_ptr<EmulatorMachine> candidate;
  if (info.system == SystemKind::MasterSystem) {
    candidate = std::make_unique<MasterSystemMachine>(m_audio.get(),
                                                      m_video.get(), m_logger);
  } else {
    candidate =
        std::make_unique<Machine>(m_audio.get(), m_video.get(), m_logger);
  }

  auto result = load_candidate(*candidate, data, filename);
  if (!result) {
    return result;
  }
  m_machine = std::move(candidate);
  m_media_info = info;
  return {};
}

std::expected<void, std::string> EmulatorCore::Impl::load_x32(
    const MediaInfo &info, std::span<const uint8_t> data,
    std::string_view filename, const MediaLoadOptions &options)
{
  auto boot = read_x32_boot_images(options);
  if (!boot)
    return std::unexpected(boot.error());

  auto candidate =
      std::make_unique<Machine>(m_audio.get(), m_video.get(), m_logger);
  auto loaded = load_candidate(*candidate, data, filename);
  if (!loaded) {
    return loaded;
  }
  candidate->attach_x32_cartridge(boot->master, boot->slave);
  m_machine = std::move(candidate);
  m_media_info = info;
  return {};
}

std::expected<void, std::string>
EmulatorCore::Impl::load_disc(const MediaInfo &info, std::string_view filename,
                              const MediaLoadOptions &options)
{
  if (info.system != SystemKind::SegaCd &&
      info.system != SystemKind::SegaCdX32) {
    return unsupported_system(info);
  }
  auto disc = SegaCdDisc::load(filename);
  if (!disc) {
    return std::unexpected(disc.error());
  }
  if (!options.sega_cd_firmware) {
    return std::unexpected(
        "Sega CD BIOS is required; set MediaLoadOptions::sega_cd_firmware");
  }
  auto firmware = SegaCdFirmwareImage::load(*options.sega_cd_firmware);
  if (!firmware) {
    return std::unexpected(firmware.error());
  }

  const bool pal = firmware->region() == SegaCdRegion::Europe;
  auto candidate =
      std::make_unique<Machine>(m_audio.get(), m_video.get(), m_logger);
  candidate->attach_sega_cd(std::make_unique<SegaCd>(
      std::move(*disc), pal ? 53203424ULL : 53693175ULL));
  if (info.system == SystemKind::SegaCdX32) {
    auto boot = read_x32_boot_images(options);
    if (!boot)
      return std::unexpected(boot.error());
    candidate->attach_x32(std::make_unique<X32>(std::span<const uint8_t>{},
                                                boot->master, boot->slave));
  }
  auto loaded = load_candidate(*candidate, firmware->bytes(),
                               options.sega_cd_firmware->path.string());
  if (!loaded) {
    return loaded;
  }
  // BIOS headers pass through cartridge parsing, which may reset the video
  // mode. The explicitly selected firmware region determines CD timing.
  candidate->set_video_mode(pal ? 1 : 0, 0);
  m_machine = std::move(candidate);
  m_media_info = info;
  return {};
}

std::expected<void, std::string>
EmulatorCore::Impl::load_media(std::string_view filename,
                               const MediaLoadOptions &options)
{
  auto detected = detect_media(filename, {}, options);
  if (!detected) {
    return std::unexpected(detected.error());
  }
  if (detected->kind == MediaKind::Disc) {
    return load_disc(*detected, filename, options);
  }
  if (detected->system != SystemKind::MegaDrive &&
      detected->system != SystemKind::MasterSystem &&
      detected->system != SystemKind::X32) {
    return unsupported_system(*detected);
  }

  auto data = read_media_file(filename);
  if (!data) {
    return std::unexpected(data.error());
  }
  detected = detect_media(filename, *data, options);
  if (!detected) {
    return std::unexpected(detected.error());
  }
  return load_detected(*detected, *data, filename, options);
}

std::expected<void, std::string>
EmulatorCore::Impl::load_rom_mem(std::span<const uint8_t> rom_data)
{
  auto detected = detect_media({}, rom_data);
  if (!detected) {
    return std::unexpected(detected.error());
  }
  return load_detected(*detected, rom_data, {}, MediaLoadOptions{});
}

std::expected<void, StateError> EmulatorCore::Impl::unload_rom()
{
  auto result = m_machine->unload_rom();
  if (result)
    m_media_info = {};
  return result;
}

}  // namespace generator
