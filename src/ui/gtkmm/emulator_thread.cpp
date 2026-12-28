#include "emulator_thread.hpp"
#include <algorithm>

#include "netplay_session.hpp"
#include "core_instance.hpp"

#include <chrono>

#include "gensoundp.h"

#include "field_timing.h"

EmulatorThread::EmulatorThread() = default;

EmulatorThread::~EmulatorThread()
{
  stop();
}

void EmulatorThread::start()
{
  m_worker.start([this] {
    render_complete.store(0);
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
  m_emulation_running.store(running);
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

    if (generator::gtkui::NetplaySession::poll)
      generator::gtkui::NetplaySession::poll();

    if (m_emulation_running.load() && g_emulator_core) {
      const auto now = Clock::now();
      const auto elapsed = now - last_field;

      int pending = g_emulator_core->audio_samples_buffered();
      int threshold = SOUNDP_THRESHOLD;
      bool need_frame = false;

      if (wake == Wake::Requested) {
        need_frame = true;
      } else if (elapsed >= field_duration * 2) {
        need_frame = (pending < threshold * 2);
      } else {
        need_frame = (pending < threshold / 2);
      }

      if (pending > threshold * 3) {
        need_frame = false;
      }

      if (need_frame) {
        /* Crystal-exact field period (59.92/49.70 Hz), not nominal
         * 60/50 — see include/generator/field_timing.h. */
        field_duration =
            generator::field_duration(g_emulator_core->video_mode() != 0);

        if (netplay_on_frame && !netplay_on_frame(*g_emulator_core)) {
          last_field = Clock::now();
          continue;
        }
        g_emulator_core->run_frame();
        last_field = now;

        render_complete.store(1);
      }
    } else {
      last_field = Clock::now();
    }
  }
}
