#pragma once

#include "../common/frame_worker.hpp"

#include <atomic>
#include <functional>

class EmulatorThread {
public:
  EmulatorThread();
  ~EmulatorThread();

  void start();
  void stop();

  // Called by the main thread to request a frame to be rendered
  void request_frame();

  // Checked by the main thread to see if a frame has finished rendering
  std::atomic<int> render_complete{0};

  // Set to true to allow emulation, false to pause
  void set_emulation_running(bool running);

  // Run fn with frame execution quiesced at a field boundary, so the core
  // can be read or replaced without racing the emulation thread.
  void run_exclusive(const std::function<void()> &fn);

  // UI-thread read; whether nudging the thread with request_frame() can
  // currently achieve anything
  bool emulation_running() const
  {
    return m_emulation_running.load(std::memory_order_relaxed);
  }

private:
  void thread_loop();

  generator::FrameWorker m_worker;
  std::atomic<bool> m_emulation_running{false};
};
