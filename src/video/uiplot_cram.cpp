/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "uiplot_cram.h"

#include <algorithm>

namespace generator::ui {

void VdpPalette::update(std::span<const uint16_t, 64> cram)
{
  const auto channel = [](unsigned value) {
    value &= 14;
    return (value << 4) | (value << 1) | (value >> 2);
  };
  const auto highlight = [](unsigned value) {
    return std::min(value + 16, 255u);
  };
  for (size_t i = 0; i < cram.size(); ++i) {
    const auto r = channel(cram[i]);
    const auto g = channel(cram[i] >> 4);
    const auto b = channel(cram[i] >> 8);
    colors_[i] = (r << 16) | (g << 8) | b;
    colors_[i + 64] = (highlight(r) << 16) | (highlight(g) << 8) | highlight(b);
    colors_[i + 128] = (colors_[i] >> 1) & 0x7f7f7f;
  }
}

void VdpPalette::update16(std::span<const uint16_t, 64> cram, int red,
                          int green, int blue, int green_bits)
{
  update(cram);
  for (auto &pixel : colors_) {
    pixel = ((pixel >> 19) << red) |
            ((((pixel >> 8) & 255) >> (8 - green_bits)) << green) |
            (((pixel & 255) >> 3) << blue);
  }
}

}  // namespace generator::ui
