/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "machine.hpp"
#include "segacd/sega_cd.hpp"
#include "x32/x32.hpp"
#include "gensoundp.h" /* SOUND_SAMPLERATE */
#include "uiplot_cram.h"
#include <algorithm>

namespace generator {

void Machine::run_frame()
{
  if (!rom_loaded() || m_halted) {
    /* Still emit a field so backends observe time passing. */
    finish_frame_video();
    m_frames++;
    (void)flush_battery();
    return;
  }
  if (!m_powered) {
    power_on();
  }

  const uint64_t frame_start = m_vdp.frame_index();
  while (m_vdp.frame_index() == frame_start) {
    if (m_cpu.halted()) {
      halt("68K halted (double fault)");
      break;
    }
    if (m_cpu.fault().kind == M68k::Fault::Kind::UnimplementedOpcode) {
      char text[96];
      std::snprintf(text, sizeof(text), "68K unimplemented opcode %04X at %06X",
                    m_cpu.fault().opcode, m_cpu.fault().pc);
      halt(text);
      break;
    }
    if (m_cpu.stopped()) {
      /* STOP: the CPU is idle, so nothing here consumes 68K cycles --
       * step the rest of the machine on so the VDP can reach the line
       * that raises the interrupt. The step() below is what releases
       * the stop: it is the only place that takes a pending interrupt,
       * so skipping it while stopped leaves the CPU asleep for good. */
      const uint64_t before = m_vdp.frame_index();
      advance_mclk(64);
      m_cpu.step();
      if (m_cpu.stopped() && m_vdp.frame_index() != before) {
        break;
      }
      continue;
    }
    m_cpu.step();

    /* Completed DMA stole the 68K bus: advance every other domain by
     * the debt while the CPU's own clock stands still (the halt). */
    const uint64_t debt = m_vdp.take_dma_debt();
    if (debt != 0) {
      advance_mclk(debt);
    }
  }

  finish_frame_video();
  m_frames++;
  (void)flush_battery();
}

void Machine::finish_frame_video()
{
  flush_x32();
  /* Publish the CRAM snapshot for uiplot's palette cache */
  uiplot_set_cram(m_vdp.cram(), m_vdp.cram_dirty());

  const int height = (int)m_vdp.visible_lines();
  /* Only the cells the VDP is actually displaying: the line buffer is
   * always allocated for H40, so handing the backend its full width pads
   * an H32 field with 64 columns of backdrop and leaves the picture
   * sitting against the left edge. */
  const std::size_t width = m_vdp.visible_width();
  const bool composite_x32 = m_x32 && !m_x32->video_blank();
  for (int line = 0; line < height; line++) {
    const std::span<const uint8_t> md_pixels(m_vdp.line_pixels((uint32_t)line),
                                             width);
    if (composite_x32) {
      const std::span<uint32_t> output(m_x32_line.data(), width);
      m_x32->composite_line((uint32_t)line, md_pixels, m_vdp.cram(), output);
      m_video->render_line_rgba(line, output);
    } else {
      m_video->render_line(line, md_pixels);
    }
  }
  m_video->present_field();

  flush_audio();
}

/* ------------------------------------------------------------------ */
/* MasterClockSink                                                     */
/* ------------------------------------------------------------------ */

void Machine::flush_x32()
{
  if (m_x32 && m_x32_pending_mclk != 0) {
    const uint64_t pending = m_x32_pending_mclk;
    m_x32_pending_mclk = 0;
    m_x32->advance_mclk(pending);
  }
}

void Machine::advance_68k_clocks(uint64_t clocks)
{
  advance_mclk(clocks * 7);
}

void Machine::advance_mclk(uint64_t ticks)
{
  const uint64_t per_second = m_pal ? kMclkPerSecondPal : kMclkPerSecondNtsc;
  constexpr uint64_t kSampleRate = SOUND_SAMPLERATE;

  /* Integrate the held mix only until a chip changes output or a host
   * sample is due. A long DMA can span several chip updates per host
   * sample; holding the old output across those updates distorts the
   * waveform. Use each chip's phase, not the absolute machine clock. */
  while (ticks != 0) {
    uint64_t chunk = ticks;
    if (m_audio_acc + chunk * kSampleRate >= per_second) [[unlikely]] {
      const uint64_t scaled_remaining = per_second - m_audio_acc;
      const uint64_t to_sample =
          (scaled_remaining + kSampleRate - 1) / kSampleRate;
      if (to_sample < chunk)
        chunk = to_sample;
    }
    const uint64_t ym_rem = m_z80bus.ym().mclk_until_output();
    if (ym_rem < chunk)
      chunk = ym_rem;
    const uint64_t psg_rem = m_z80bus.psg().mclk_until_output();
    if (psg_rem < chunk)
      chunk = psg_rem;
    if (m_x32) {
      const uint64_t latch_rem = m_vdp.mclk_until_line_mclk(
          X32Video::kHblankStartLineMclk + X32Video::kBitmapLatchHblankMclk);
      if (latch_rem < chunk)
        chunk = latch_rem;
      if (m_x32->pwm_update_within(m_x32_pending_mclk + chunk)) [[unlikely]] {
        flush_x32();
        const uint64_t pwm_rem = m_x32->mclk_until_pwm_update();
        if (pwm_rem < chunk)
          chunk = pwm_rem;
      }
    }

    /* Cross-chip gain stage. Each core normalises internally for its own
     * headroom (the FM channel sum is /3, the PSG sum >>3), and those
     * constants do not encode the console's analog mix — summing them raw
     * left the FM section ~10 dB below and the PSG ~14 dB above a hardware
     * recording of Comix Zone's intro. Calibrated 2026-10-10 against that
     * recording (tmp/sound-ab-20261010/REPORT.md): the FM gain undoes the
     * core's /3 so the chip's own full scale reaches the mix, and the PSG
     * sits under it the way the console's mixing network puts it there. */
    const int32_t psg = m_z80bus.psg().output() / kPsgGainDiv;
    const int32_t cd_left = m_sega_cd ? m_sega_cd->audio_left() : 0;
    const int32_t cd_right = m_sega_cd ? m_sega_cd->audio_right() : 0;
    const int32_t x32_left = m_x32 ? m_x32->audio_left() : 0;
    const int32_t x32_right = m_x32 ? m_x32->audio_right() : 0;
    m_mix_acc_l += (int64_t)(m_z80bus.ym().sample_left() * kFmGain + psg +
                             cd_left + x32_left) *
                   (int64_t)chunk;
    m_mix_acc_r += (int64_t)(m_z80bus.ym().sample_right() * kFmGain + psg +
                             cd_right + x32_right) *
                   (int64_t)chunk;
    m_mix_ticks += chunk;
    m_mclk_total += chunk;

    const int ipl = m_vdp.advance_mclk(chunk);
    m_cpu.set_ipl(ipl);
    /* The FM chip's /IRQ pin is not routed on this board — the sound CPU's
     * only interrupt source is the VDP. Drivers poll the FM status register
     * for timer overflows instead, so the chip still tracks its own IRQ
     * line but nothing consumes it. */
    m_z80bus.ym().advance_mclk(chunk);
    m_z80bus.psg().advance_mclk(chunk);
    m_z80.set_int(m_vdp.zint());

    uint64_t z80_ticks = chunk;
    if (m_z80_resume_delay > 0) {
      const uint32_t consume =
          (uint32_t)std::min<uint64_t>(m_z80_resume_delay, z80_ticks);
      m_z80_resume_delay -= consume;
      z80_ticks -= consume;
    }
    if (z80_ticks != 0) {
      m_z80.advance_mclk(z80_ticks, m_z80_busreq);
    }
    if (m_sega_cd) {
      m_sega_cd->advance_mclk(chunk);
    }
    if (m_x32) {
      const bool vblank = m_vdp.in_vblank();
      const bool hblank = m_vdp.dot() >= m_vdp.visible_width();
      uint64_t hblank_mclk = 0;
      if (hblank) {
        const uint64_t line_mclk = m_vdp.line_mclk();
        if (line_mclk >= X32Video::kHblankStartLineMclk)
          hblank_mclk = line_mclk - X32Video::kHblankStartLineMclk;
      }
      if (m_x32->blanking_needs_update(vblank, hblank, hblank_mclk)) {
        flush_x32();
        m_x32->set_blanking(vblank, hblank, hblank_mclk);
      }
      m_x32_pending_mclk += chunk;
      if (!m_x32->can_defer() || m_x32->pwm_update_within(m_x32_pending_mclk)) {
        flush_x32();
      }
    }

    m_audio_acc += chunk * kSampleRate;
    if (m_audio_acc >= per_second) {
      m_audio_acc -= per_second;
      emit_audio_sample();
    }
    ticks -= chunk;
  }
}

}  // namespace generator
