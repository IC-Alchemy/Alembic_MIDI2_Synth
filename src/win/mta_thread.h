#pragma once
// A dedicated multi-threaded-apartment worker. All Windows MIDI Services (WinRT) calls
// of the module run here, so MidiInput works no matter which apartment (STA UI thread,
// MTA, or none) the caller is in, and the SDK delivers MessageReceived without marshalling.

#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <utility>

namespace alembic::win::midi_detail {

class MtaThread {
 public:
  // `onStart` / `onStop` run on the worker thread (apartment init / final cleanup).
  MtaThread(std::function<void()> onStart, std::function<void()> onStop)
      : onStop_(std::move(onStop)) {
    std::promise<void> started;
    auto f = started.get_future();
    thread_ = std::thread([this, onStart = std::move(onStart), &started] {
      if (onStart) onStart();
      started.set_value();
      loop();
      if (onStop_) onStop_();
    });
    f.get();
  }

  ~MtaThread() { stop(); }

  void stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (quit_) return;
      quit_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
  }

  // Runs `fn` on the worker without waiting. It must not throw.
  void post(std::function<void()> fn) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (quit_) return;
      jobs_.push_back(std::move(fn));
    }
    cv_.notify_all();
  }

  // Runs `fn` on the worker and waits for it. Exceptions propagate to the caller.
  template <typename F>
  auto run(F&& fn) -> decltype(fn()) {
    using R = decltype(fn());
    if (std::this_thread::get_id() == thread_.get_id()) return fn();
    std::packaged_task<R()> task(std::forward<F>(fn));
    auto fut = task.get_future();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      jobs_.emplace_back([&task] { task(); });
    }
    cv_.notify_all();
    return fut.get();
  }

 private:
  void loop() {
    for (;;) {
      std::function<void()> job;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] { return quit_ || !jobs_.empty(); });
        if (jobs_.empty()) return;  // quit with nothing left
        job = std::move(jobs_.front());
        jobs_.pop_front();
      }
      job();
    }
  }

  std::function<void()> onStop_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> jobs_;
  bool quit_ = false;
  std::thread thread_;
};

}  // namespace alembic::win::midi_detail
