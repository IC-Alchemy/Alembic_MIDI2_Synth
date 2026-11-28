#pragma once
// Records live MIDI input into a MidiClip. capture() may be called from any
// thread (MIDI backend threads and the UI); everything else from the control
// thread. Never used on the audio thread.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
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
  uint32_t activeTake() const { return recording() ? takeId_.load(std::memory_order_relaxed) : 0; }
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
  // All of these are guarded by mutex_ (the flags are also atomic for readers).
  // Inserts `seconds`/`p` in time order, scanning back from the end.
  void insertLocked(double seconds, const Ump& p);
  // Tracks held notes and channel/per-note controller values; returns false
  // when the message repeats the last recorded value and must be dropped.
  bool acceptLocked(const Ump& p);
  void forgetNoteLocked(uint8_t group, uint8_t channel, uint8_t pitch);
  double elapsedLocked(uint64_t nowMicros) const;

  std::size_t maxEvents_;
  std::atomic<bool> recording_{false};
  std::atomic<uint32_t> takeId_{0};
  std::atomic<bool> full_{false};
  mutable std::mutex mutex_;

  MidiClip take_;
  bool haveFirst_ = false;
  uint64_t firstMicros_ = 0;
  // Last recorded value per controller key (see midi_recorder.cpp).
  std::map<uint64_t, uint32_t> lastValue_;
  // Open notes: packed (MT, group, channel, pitch) -> count.
  std::map<uint32_t, uint32_t> held_;
  // Lowest index inserted before the last snapshot (SIZE_MAX if none).
  std::size_t lowestInsert_ = ~std::size_t(0);
  bool rebuilt_ = false;
  uint64_t lastRebuildMicros_ = 0;
};

}  // namespace alembic
