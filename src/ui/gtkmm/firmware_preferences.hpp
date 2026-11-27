/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "media.hpp"

#include <expected>
#include <string>

namespace generator::gtkui {

struct FirmwareSettings {
  std::string sega_cd_bios;
  SegaCdRegion sega_cd_region = SegaCdRegion::Japan;
  std::string x32_master_boot;
  std::string x32_slave_boot;

  static FirmwareSettings load();
  bool save() const;
  std::expected<void, std::string> validate() const;
  std::expected<void, std::string> validate_sega_cd() const;
  std::expected<void, std::string> validate_x32() const;
  MediaLoadOptions media_options() const;
  bool operator==(const FirmwareSettings &) const = default;
};

}  // namespace generator::gtkui
