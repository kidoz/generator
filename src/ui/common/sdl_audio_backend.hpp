/* SPDX-License-Identifier: GPL-2.0-or-later */
/* IAudioBackend that plays samples through the SDL3 platform layer */

#pragma once

#include "interfaces/audio_backend.hpp"

#include "gensoundp.h"

#include <algorithm>

namespace generator::ui {

/* The core hands the board's field of samples straight to the platform
 * queue. soundp_start() must have opened a device first; with none open
 * soundp_output() discards the field, so a backend that fails to start
 * still runs, silently. */
class SdlAudioBackend : public IAudioBackend {
public:
  int start() override
  {
    return soundp_start();
  }
  void stop() override
  {
    soundp_stop();
  }
  void pause() override
  {
    soundp_pause();
  }
  void resume() override
  {
    soundp_resume();
  }
  int samples_buffered() const override
  {
    return soundp_samplesbuffered();
  }

  void output_samples(std::span<const uint16_t> left,
                      std::span<const uint16_t> right) override
  {
    const std::size_t samples = std::min(left.size(), right.size());
    if (samples == 0) {
      return;
    }
    soundp_output(left.data(), right.data(), (unsigned int)samples);
  }
};

}  // namespace generator::ui
