/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "firmware_preferences.hpp"
#include "gtkopts.h"

#include <filesystem>
#include <fstream>
#include <string_view>
#include <utility>

namespace generator::gtkui {

FirmwareSettings FirmwareSettings::load()
{
  FirmwareSettings settings;
  if (const char *path = gtkopts_getvalue("sega_cd_bios"))
    settings.sega_cd_bios = path;
  if (const char *path = gtkopts_getvalue("x32_master_boot"))
    settings.x32_master_boot = path;
  if (const char *path = gtkopts_getvalue("x32_slave_boot"))
    settings.x32_slave_boot = path;
  if (const char *region = gtkopts_getvalue("sega_cd_region")) {
    if (std::string_view(region) == "north-america")
      settings.sega_cd_region = SegaCdRegion::NorthAmerica;
    else if (std::string_view(region) == "europe")
      settings.sega_cd_region = SegaCdRegion::Europe;
  }
  return settings;
}

bool FirmwareSettings::save() const
{
  // The option file stores one unquoted value per line, up to 1023 bytes.
  for (const auto *path : {&sega_cd_bios, &x32_master_boot, &x32_slave_boot}) {
    if (path->find_first_of("\r\n") != std::string::npos ||
        path->find('\0') != std::string::npos || path->size() > 1000 ||
        (!path->empty() && path->back() == ' '))
      return false;
  }
  const char *region = "japan";
  switch (sega_cd_region) {
  case SegaCdRegion::Japan:
    break;
  case SegaCdRegion::NorthAmerica:
    region = "north-america";
    break;
  case SegaCdRegion::Europe:
    region = "europe";
    break;
  default:
    return false;
  }
  return gtkopts_setvalue("sega_cd_bios", sega_cd_bios.c_str()) == 0 &&
         gtkopts_setvalue("sega_cd_region", region) == 0 &&
         gtkopts_setvalue("x32_master_boot", x32_master_boot.c_str()) == 0 &&
         gtkopts_setvalue("x32_slave_boot", x32_slave_boot.c_str()) == 0;
}

std::expected<void, std::string> FirmwareSettings::validate() const
{
  auto valid = validate_sega_cd();
  if (!valid)
    return valid;
  return validate_x32();
}

std::expected<void, std::string> FirmwareSettings::validate_sega_cd() const
{
  if (sega_cd_bios.empty())
    return {};
  std::error_code ec;
  const auto size = std::filesystem::file_size(sega_cd_bios, ec);
  if (ec)
    return std::unexpected("Cannot open the selected Sega CD BIOS file.");
  if (size != 128u * 1024u)
    return std::unexpected("The Sega CD BIOS must be exactly 128 KiB.");
  std::ifstream in{sega_cd_bios, std::ios::binary};
  if (!in || in.peek() == std::ifstream::traits_type::eof())
    return std::unexpected("Cannot read the selected Sega CD BIOS file.");
  return {};
}

std::expected<void, std::string> FirmwareSettings::validate_x32() const
{
  for (const auto &[path, role] : {std::pair{&x32_master_boot, "master"},
                                   std::pair{&x32_slave_boot, "slave"}}) {
    if (path->empty())
      continue;
    const std::string name = std::string("32X ") + role + " boot ROM";
    std::error_code error;
    const auto size = std::filesystem::file_size(*path, error);
    if (error)
      return std::unexpected("Cannot open the selected " + name + " file.");
    if (size == 0 || size > 64u * 1024u)
      return std::unexpected("The " + name + " must be 1 byte to 64 KiB.");
    std::ifstream input{*path, std::ios::binary};
    if (!input || input.peek() == std::ifstream::traits_type::eof())
      return std::unexpected("Cannot read the selected " + name + " file.");
  }
  return {};
}

MediaLoadOptions FirmwareSettings::media_options() const
{
  MediaLoadOptions options;
  if (!sega_cd_bios.empty())
    options.sega_cd_firmware = SegaCdFirmware{sega_cd_bios, sega_cd_region};
  if (!x32_master_boot.empty() && !x32_slave_boot.empty())
    options.x32_firmware = X32Firmware{x32_master_boot, x32_slave_boot};
  return options;
}

}  // namespace generator::gtkui
