/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Emulation thread for the NodalKit UI backend */

#include "emulator_thread.hpp"
#include <algorithm>
#include "ui_bridge.hpp"

#include "emulator_core.hpp"
#include "field_timing.h"

#include "gensoundp.h"

namespace generator::nkui {

EmulatorThread::EmulatorThread() = default;

EmulatorThread::~EmulatorThread()
{
  stop();
}

void EmulatorThread::start()
{
  m_worker.start([this] {
    render_complete_.store(false);
    thread_loop();
  });
}

void EmulatorThread::stop()
{
  m_worker.stop();
}

void EmulatorThread::request_frame()
{
  m_worker.request_frame();
}

void EmulatorThread::set_emulation_running(bool running)
{
  emulation_running_.store(running, std::memory_order_relaxed);
  request_frame();
}

void EmulatorThread::run_exclusive(const std::function<void()> &fn)
{
  m_worker.run_exclusive(fn);
}

void EmulatorThread::thread_loop()
{
  using Wake = generator::FrameWorker::Wake;
  using Clock = generator::FrameWorker::Clock;
  auto field_duration = generator::kFieldNtsc;
  auto last_field = Clock::now();
  auto retry = last_field;

  for (;;) {
    auto wake =
        m_worker.wait_until(std::max(last_field + field_duration, retry));
    if (wake == Wake::Stop)
      return;
    if (wake == Wake::Resumed) {
      last_field = Clock::now();
      continue;
    }
    // Avoid spinning on an expired deadline when the audio queue is full.
    retry = Clock::now() + std::chrono::milliseconds(1);

    if (!emulation_running_.load(std::memory_order_relaxed) ||
        !g_emulator_core) {
      last_field = Clock::now();
      continue;
    }

    const auto now = Clock::now();
    const auto elapsed = now - last_field;

    /* Wall clock decides; the audio queue only guards the edges. A queue
     * this close to empty would underrun before the next field is due,
     * so allow one early — but only when the buffer is genuinely about
     * to starve, not merely below the comfort level, or the loop runs
     * fields at double tempo. A queue well past the threshold means we
     * are ahead of the sound hardware, so skip this round entirely. */
    const int pending = g_emulator_core->audio_samples_buffered();
    const int threshold = SOUNDP_THRESHOLD;

    bool need_field = elapsed >= field_duration;
    if (!need_field && pending < SOUNDP_SAMPLES_PER_FIELD / 2 &&
        elapsed >= field_duration * 3 / 4)
      need_field = true;
    if (threshold > 0 && pending > threshold * 3)
      need_field = false;

    if (!need_field)
      continue;

    field_duration =
        generator::field_duration(g_emulator_core->video_mode() != 0);

    g_emulator_core->run_frame();

    /* Advance on the fixed grid so rounding does not accumulate, but
     * resynchronise after a stall rather than trying to catch up. */
    last_field += field_duration;
    if (Clock::now() - last_field > field_duration * 4)
      last_field = Clock::now();

    render_complete_.store(true, std::memory_order_release);
  }
}

}  // namespace generator::nkui
