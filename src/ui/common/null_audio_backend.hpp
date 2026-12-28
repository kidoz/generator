/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "interfaces/audio_backend.hpp"

namespace generator::ui {

// A silent sink for tests and clients without playback.
class NullAudioBackend : public IAudioBackend {
public:
  void output_samples(std::span<const uint16_t> /*left*/,
                      std::span<const uint16_t> /*right*/) override
  {
  }
};

}  // namespace generator::ui
