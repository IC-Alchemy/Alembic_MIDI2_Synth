#pragma once
// Records live MIDI input into a MidiClip. capture() may be called from any
// thread (MIDI backend threads and the UI); everything else from the control
// thread. Never used on the audio thread.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>

#include "core/midi_clip.h"

namespace alembic {

class MidiRecorder {
 public:
  static constexpr std::size_t kMaxEvents = 2000000;
  explicit MidiRecorder(std::size_t maxEvents = kMaxEvents);

  // Clears any previous take and starts recording.
  void start();
  // Stops; notes still held end at `nowMicros`. nullptr if nothing was captured.
  std::shared_ptr<MidiClip> stop(uint64_t nowMicros);
  bool recording() const { return recording_.load(std::memory_order_acquire); }
  // The take reached its event cap; further messages are ignored.
  bool full() const { return full_.load(std::memory_order_acquire); }
  // Seconds since the first captured message (0 before it).
  double elapsed(uint64_t nowMicros) const;
  // Channel voice messages (MT 0x2 / 0x4) only; anything else is ignored.
  void capture(const Ump& p, uint64_t micros);
  // Live view: appends events captured since the last call to `live`,
  // refreshes its notes, and sets its duration to elapsed(nowMicros).
  void snapshot(MidiClip& live, uint64_t nowMicros);

 private:
  std::size_t maxEvents_;
  std::atomic<bool> recording_{false};
  std::atomic<bool> full_{false};
  mutable std::mutex mutex_;
};

}  // namespace alembic
