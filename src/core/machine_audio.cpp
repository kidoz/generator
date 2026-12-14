/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "machine.hpp"
#include "gensoundp.h" /* SOUND_SAMPLERATE */
#include <algorithm>
#include <cmath>

namespace generator {

void Machine::emit_audio_sample()
{
  /* Windowed mean of the held chip mix (box-filter decimation), then the
   * console's output RC stage as a first-order low-pass. Point-sampling
   * the chips instead would beat the FM's 53267 Hz update rate against
   * SOUND_SAMPLERATE and repeat/skip staircase steps — a periodic
   * clicking that dominates everything else. */
  int32_t out_l = 0;
  int32_t out_r = 0;
  if (m_mix_ticks != 0) {
    const double mean_l = (double)m_mix_acc_l / (double)m_mix_ticks;
    const double mean_r = (double)m_mix_acc_r / (double)m_mix_ticks;
    m_mix_acc_l = 0;
    m_mix_acc_r = 0;
    m_mix_ticks = 0;
    m_lp_l += m_lp_alpha * (mean_l - m_lp_l);
    m_lp_r += m_lp_alpha * (mean_r - m_lp_r);
    out_l = (int32_t)std::lround(m_lp_l);
    out_r = (int32_t)std::lround(m_lp_r);
  }
  m_audio_left.push_back((uint16_t)(int16_t)std::clamp(out_l, -32768, 32767));
  m_audio_right.push_back((uint16_t)(int16_t)std::clamp(out_r, -32768, 32767));
}

void Machine::flush_audio()
{
  /* A field with no emulation behind it (no cartridge, or the machine
   * halted) still owes the sound hardware its samples, or the device
   * underruns and the UI pacing loop free-runs. */
  const std::size_t owed = (std::size_t)SOUND_SAMPLERATE / framerate();
  while (m_audio_left.size() < owed) {
    m_audio_left.push_back(0);
    m_audio_right.push_back(0);
  }

  m_audio->output_samples(m_audio_left, m_audio_right);
  m_audio_left.clear();
  m_audio_right.clear();
}

}  // namespace generator
