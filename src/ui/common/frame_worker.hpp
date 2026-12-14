/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace generator {

// Shared field-boundary synchronization. The backend owns pacing and must
// stop the worker before destroying anything its frame loop borrows.
class FrameWorker {
public:
  using Clock = std::chrono::steady_clock;
  enum class Wake {
    Stop,
    Resumed,
    Requested,
    Deadline
  };

  void start(std::function<void()> loop)
  {
    std::lock_guard caller(m_callers);
    std::lock_guard lock(m_mutex);
    if (m_alive)
      return;
    m_requested = false;
    m_thread = std::thread(std::move(loop));
    m_alive = true;
  }

  void stop()
  {
    std::lock_guard caller(m_callers);
    {
      std::lock_guard lock(m_mutex);
      m_alive = false;
      m_changed.notify_all();
    }
    if (m_thread.joinable())
      m_thread.join();
  }

  void request_frame()
  {
    std::lock_guard lock(m_mutex);
    m_requested = true;
    m_changed.notify_all();
  }

  void run_exclusive(const std::function<void()> &fn)
  {
    std::lock_guard caller(m_callers);
    std::unique_lock lock(m_mutex);
    if (!m_alive) {
      lock.unlock();
      fn();
      return;
    }
    m_exclusive = true;
    m_changed.notify_all();
    m_changed.wait(lock, [this] { return m_parked; });
    lock.unlock();
    // Always release the worker, including when a UI callback throws.
    struct Resume {
      FrameWorker &worker;
      ~Resume()
      {
        worker.resume();
      }
    } resume{*this};
    fn();
  }

  Wake wait_until(Clock::time_point deadline)
  {
    std::unique_lock lock(m_mutex);
    m_changed.wait_until(lock, deadline, [this] {
      return !m_alive || m_exclusive || m_requested;
    });
    if (!m_alive)
      return Wake::Stop;
    if (m_exclusive) {
      m_parked = true;
      m_changed.notify_all();
      m_changed.wait(lock, [this] { return !m_exclusive; });
      m_parked = false;
      m_changed.notify_all();
      return Wake::Resumed;
    }
    return std::exchange(m_requested, false) ? Wake::Requested : Wake::Deadline;
  }

private:
  void resume()
  {
    std::unique_lock lock(m_mutex);
    m_exclusive = false;
    m_changed.notify_all();
    // The next caller must not hide this release from the parked worker.
    m_changed.wait(lock, [this] { return !m_parked; });
  }

  std::thread m_thread;
  std::mutex m_callers;
  std::mutex m_mutex;
  std::condition_variable m_changed;
  bool m_alive = false;
  bool m_requested = false;
  bool m_exclusive = false;
  bool m_parked = false;
};

}  // namespace generator
