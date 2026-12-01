#pragma once
// The MIDI monitor's data side (ported from MIDI2Sound's ui/model): a lock-free
// tap the MIDI threads push every incoming UMP into, a 20,000-packet log with
// category filters, pause and auto-scroll state, and live statistics derived
// from the same stream. Platform independent so it can be tested anywhere.
//
// Threads:
//  - MIDI callbacks (and the on-screen keyboard): Tap::push. Wait-free apart
//    from the queue's CAS; never allocates, never blocks, never logs. A full
//    queue drops the packet and counts it.
//  - control thread (the window's frame): Tap::pop, Monitor::ingest and
//    everything else here.
//  - the audio thread never touches any of this.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

#include "core/queue.h"
#include "core/ump.h"
#include "core/ump_text.h"

namespace alembic::monitor {

enum Cat : int {
  kCatNotes,
  kCatPressure,
  kCatCC,
  kCatPB,
  kCatPerNote,
  kCatProgram,
  kCatSystem,
  kCatSysEx,
  kCatStream,
  kCatFlex,
  kCatUtility,
  kCatCount
};
// "Notes", "Pressure", "CC/RPN/NRPN", ... in Cat order.
extern const char* const kCatNames[kCatCount];
Cat categorize(const Ump& p);

// MIDI threads -> control thread.
class Tap {
 public:
  static constexpr size_t kCapacity = 4096;
  bool push(const Ump& p) {
    if (q_.push(p)) return true;
    dropped_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  bool pop(Ump& out) { return q_.pop(out); }
  uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

 private:
  MpscQueue<Ump, kCapacity> q_;
  std::atomic<uint64_t> dropped_{0};
};

struct Entry {
  Ump p;
  uint64_t seq = 0;
  uint64_t deltaUs = 0;  // since the previous packet (any category)
  uint8_t cat = 0;
};

// The packet log: a ring of the last kCap packets and the filtered view over it.
class Log {
 public:
  static constexpr size_t kCap = 20000;
  Log() : ring_(kCap) {
    for (bool& c : catOn) c = true;
  }

  void push(const Ump& p, uint64_t deltaUs, uint8_t cat);
  void rebuildFilter();  // after changing catOn
  void clear();

  uint64_t stored() const { return stored_; }  // seqs [oldestSeq(), stored()) are valid
  uint64_t oldestSeq() const { return stored_ > kCap ? stored_ - kCap : 0; }
  size_t buffered() const { return size_t(stored_ - oldestSeq()); }
  const Entry& at(uint64_t seq) const { return ring_[size_t(seq % kCap)]; }
  // Seqs that pass the category filter, oldest first.
  const std::deque<uint64_t>& filtered() const { return filtered_; }

  bool catOn[kCatCount];
  bool paused = false;
  bool autoScroll = true;
  double topRow = 0;     // first visible row of filtered()
  uint64_t skipped = 0;  // packets not stored while paused

 private:
  std::vector<Entry> ring_;
  uint64_t stored_ = 0;
  std::deque<uint64_t> filtered_;
};

struct CcState {
  bool seen = false;
  uint32_t value = 0;  // 32-bit (MIDI 1.0 values are scaled up)
  uint8_t ch = 0, grp = 0;
  bool m1 = false;
  double time = -100;
};

// Statistics and per-channel state derived from the incoming stream.
struct Live {
  Live() {
    for (double& d : grpFlash) d = -100;
    for (double& d : chFlash) d = -100;
  }
  uint64_t total = 0, words = 0, cat[kCatCount] = {}, mt2 = 0, mt4 = 0, other = 0;
  double pps = 0, wps = 0;  // packets and words per second
  double grpFlash[16], chFlash[16];  // time of the last packet per group / channel
  CcState cc[128];
  float pitchBend[16] = {};     // -1..1 per channel (any group)
  float chanPressure[16] = {};  // 0..1 per channel (any group)
  bool hasKeySignature = false;
  KeySignature keySignature;

  uint64_t rateTotal0 = 0, rateWords0 = 0;
  double rateTime = 0;
  uint64_t prevTime = 0;
  bool havePrev = false;
};

struct Monitor {
  Log log;
  Live live;
  // Accounts one received packet into the statistics and the log. `now` is
  // the UI clock in seconds (used for activity flashes).
  void ingest(const Ump& p, double now);
  // Pops everything waiting in the tap. Returns the number of packets.
  size_t drain(Tap& tap, double now);
  void updateRates(double now);
  // Zeroes statistics and the log (the Clear button clears only the log).
  void reset();
};

}  // namespace alembic::monitor
