/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace generator::ui {

// Each renderer owns one table. All byte indices are defined, including
// reserved values outside the normal, highlight and shadow banks.
class VdpPalette {
public:
  void update(std::span<const uint16_t, 64> cram);
  void update16(std::span<const uint16_t, 64> cram, int red, int green,
                int blue, int green_bits);

  template <typename Pixel>
  void convert(std::span<const uint8_t> indices, Pixel *dest) const
  {
    for (auto index : indices)
      *dest++ = static_cast<Pixel>(colors_[index]);
  }

private:
  std::array<uint32_t, 256> colors_{};
};

}  // namespace generator::ui
