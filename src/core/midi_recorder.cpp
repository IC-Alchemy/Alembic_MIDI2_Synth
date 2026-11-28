#include "core/midi_recorder.h"

#include <algorithm>
#include <cstddef>

#include "core/ump.h"

namespace alembic {
namespace {

constexpr uint64_t kNoPitch = 0xFF;      // pitch field for channel-level controllers
constexpr uint8_t kResetAllControllers = 121;
constexpr uint64_t kRebuildIntervalMicros = 100000;
constexpr std::size_t kNoInsert = ~std::size_t(0);

// Dedup key: lane (group * 16 + channel) << 40 | pitch << 32 | MT << 28 | opcode << 24 | index.
// Keeping the lane in the top bits lets CC 121 erase a whole channel with one range.
uint64_t controllerKeyOf(uint64_t lane, uint64_t pitch, uint64_t mt, uint64_t opcode, uint64_t index) {
  return (lane << 40) | (pitch << 32) | (mt << 28) | (opcode << 24) | index;
}

// Packs a held note for `held_`: MT, group, channel, pitch.
uint32_t heldKeyOf(uint8_t mt, uint8_t group, uint8_t channel, uint8_t pitch) {
  return (uint32_t(mt) << 20) | (uint32_t(group) << 16) | (uint32_t(channel) << 8) | pitch;
}

// Controllers whose messages are actions, not values: data entry (a repeat can
// target a different RPN/NRPN), increment/decrement, (N)RPN selection and
// channel mode messages. Never suppressed as duplicates.
bool isCommandController(uint8_t cc) {
  return cc == 6 || cc == 38 || (cc >= 96 && cc <= 101) || cc >= 120;
}

bool controllerKey(const Ump& p, uint64_t& key, uint32_t& value) {
  const uint64_t lane = uint64_t(umpGroup(p)) * 16 + umpChannel(p);
  const uint8_t opcode = umpStatus(p);
  const uint8_t b2 = umpByte2(p);
  const uint8_t b3 = umpByte3(p);
  if (umpMt(p) == 0x2) {
    value = p.w[0] & 0xFFFF;
    switch (opcode) {
      case 0xA:  // poly pressure: pitch in byte 2
        key = controllerKeyOf(lane, b2 & 0x7F, 2, opcode, 0);
        return true;
      case 0xB:  // control change: number in byte 2
        if (isCommandController(b2 & 0x7F)) return false;
        key = controllerKeyOf(lane, kNoPitch, 2, opcode, b2);
        return true;
      case 0xD:  // channel pressure
      case 0xE:  // pitch bend
        key = controllerKeyOf(lane, kNoPitch, 2, opcode, 0);
        return true;
      default:
        return false;
    }
  }
  if (umpMt(p) == 0x4) {
    value = p.w[1];
    switch (opcode) {
      case kOpRegPerNoteCtrl:
      case kOpAsgPerNoteCtrl:  // per-note controller: pitch in byte 2, index in byte 3
        key = controllerKeyOf(lane, b2 & 0x7F, 4, opcode, b3);
        return true;
      case kOpPerNoteBend:
      case kOpPolyPressure:
        key = controllerKeyOf(lane, b2 & 0x7F, 4, opcode, 0);
        return true;
      case kOpRegCtrl:
      case kOpAsgCtrl:  // bank in byte 2, index in byte 3
        key = controllerKeyOf(lane, kNoPitch, 4, opcode, (uint64_t(b2) << 8) | b3);
        return true;
      case kOpControlChange:
        if (isCommandController(b2 & 0x7F)) return false;
        key = controllerKeyOf(lane, kNoPitch, 4, opcode, b2);
        return true;
      case kOpChannelPressure:
      case kOpPitchBend:
        key = controllerKeyOf(lane, kNoPitch, 4, opcode, 0);
        return true;
      default:
        return false;
    }
  }
  return false;
}

bool isResetAllControllers(const Ump& p) {
  const uint8_t mt = umpMt(p);
  return (mt == 0x2 || mt == 0x4) && umpStatus(p) == kOpControlChange &&
         umpByte2(p) == kResetAllControllers;
}

}  // namespace

MidiRecorder::MidiRecorder(std::size_t maxEvents) : maxEvents_(maxEvents) {}

void MidiRecorder::start() {
  std::lock_guard<std::mutex> lock(mutex_);
  take_ = MidiClip{};
  held_.clear();
  lastValue_.clear();
  haveFirst_ = false;
  firstMicros_ = 0;
  lowestInsert_ = kNoInsert;
  rebuilt_ = false;
  lastRebuildMicros_ = 0;
  full_.store(false, std::memory_order_release);
  uint32_t next = takeId_.load(std::memory_order_relaxed) + 1;
  takeId_.store(next ? next : 1, std::memory_order_relaxed);
  recording_.store(true, std::memory_order_release);
}

std::shared_ptr<MidiClip> MidiRecorder::stop(uint64_t nowMicros) {
  std::lock_guard<std::mutex> lock(mutex_);
  recording_.store(false, std::memory_order_release);
  if (take_.events.empty()) {
    take_ = MidiClip{};
    held_.clear();
    return nullptr;
  }

  double duration = take_.events.back().seconds;
  const double stopSeconds = elapsedLocked(nowMicros);
  bool anyHeld = false;
  for (const auto& entry : held_) {
    const uint8_t mt = uint8_t((entry.first >> 20) & 0xF);
    const uint8_t group = uint8_t((entry.first >> 16) & 0xF);
    const uint8_t channel = uint8_t((entry.first >> 8) & 0xF);
    const uint8_t pitch = uint8_t(entry.first & 0xFF);
    for (uint32_t i = 0; i < entry.second; ++i) {
      Ump off;
      if (mt == 0x4) {
        off = m2NoteOff(channel, pitch, 0, group);
      } else {
        off.w[0] = (0x2u << 28) | (uint32_t(group) << 24) | (0x8u << 20) |
                   (uint32_t(channel) << 16) | (uint32_t(pitch) << 8);
        off.words = 1;
        off.source = kSourceUi;
      }
      insertLocked(stopSeconds, off);
      anyHeld = true;
    }
  }
  if (anyHeld) duration = stopSeconds;
  held_.clear();

  auto clip = std::make_shared<MidiClip>(std::move(take_));
  take_ = MidiClip{};
  finishMidiClip(*clip, duration);
  return clip;
}

double MidiRecorder::elapsed(uint64_t nowMicros) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return elapsedLocked(nowMicros);
}

double MidiRecorder::elapsedLocked(uint64_t nowMicros) const {
  if (!haveFirst_ || nowMicros < firstMicros_) return 0;
  return double(nowMicros - firstMicros_) / 1e6;
}

void MidiRecorder::capture(const Ump& p, uint64_t micros) {
  const uint8_t mt = umpMt(p);
  if (mt != 0x2 && mt != 0x4) return;
  // The engine supplies the resolved absolute controller for live deltas.
  if (mt == 0x4 && (umpStatus(p) == kOpRelRegCtrl || umpStatus(p) == kOpRelAsgCtrl)) return;

  std::lock_guard<std::mutex> lock(mutex_);
  if (!recording_.load(std::memory_order_acquire) || full_.load(std::memory_order_acquire)) return;
  if (!haveFirst_) {
    haveFirst_ = true;
    firstMicros_ = micros;
  }
  if (!acceptLocked(p)) return;

  const double seconds = micros > firstMicros_ ? double(micros - firstMicros_) / 1e6 : 0.0;
  insertLocked(seconds, p);
  if (take_.events.size() >= maxEvents_) full_.store(true, std::memory_order_release);
}

void MidiRecorder::insertLocked(double seconds, const Ump& p) {
  auto& events = take_.events;
  std::size_t index = events.size();
  while (index > 0 && events[index - 1].seconds > seconds) --index;
  if (index < events.size()) lowestInsert_ = std::min(lowestInsert_, index);
  events.insert(events.begin() + static_cast<std::ptrdiff_t>(index), MidiClipEvent{seconds, p});
}

bool MidiRecorder::acceptLocked(const Ump& p) {
  const uint8_t mt = umpMt(p);
  const uint8_t group = umpGroup(p);
  const uint8_t channel = umpChannel(p);
  const uint8_t opcode = umpStatus(p);
  const uint8_t pitch = umpByte2(p);

  if (isResetAllControllers(p)) {
    // Forget every remembered value on this channel, so the next value is kept.
    const uint64_t lane = uint64_t(group) * 16 + channel;
    const uint64_t lo = lane << 40;
    const uint64_t hi = (lane + 1) << 40;
    auto it = lastValue_.lower_bound(lo);
    while (it != lastValue_.end() && it->first < hi) it = lastValue_.erase(it);
    return true;
  }

  // Held notes. MT 0x2 Note On with velocity 0 is a Note Off.
  if (mt == 0x4 && opcode == kOpNoteOn) {
    forgetNoteLocked(group, channel, pitch);
    ++held_[heldKeyOf(mt, group, channel, pitch)];
  } else if (mt == 0x2 && opcode == 0x9 && umpByte3(p) != 0) {
    forgetNoteLocked(group, channel, pitch);
    ++held_[heldKeyOf(mt, group, channel, pitch)];
  } else if ((mt == 0x4 && opcode == kOpNoteOff) || (mt == 0x2 && (opcode == 0x8 || opcode == 0x9))) {
    auto it = held_.find(heldKeyOf(mt, group, channel, pitch));
    if (it != held_.end() && --it->second == 0) held_.erase(it);
  }

  uint64_t key = 0;
  uint32_t value = 0;
  if (!controllerKey(p, key, value)) return true;
  auto it = lastValue_.find(key);
  if (it != lastValue_.end() && it->second == value) return false;
  lastValue_[key] = value;
  return true;
}

void MidiRecorder::forgetNoteLocked(uint8_t group, uint8_t channel, uint8_t pitch) {
  const uint64_t lane = uint64_t(group) * 16 + channel;
  const uint64_t lo = (lane << 40) | (uint64_t(pitch & 0x7F) << 32);
  const uint64_t hi = lo + (uint64_t(1) << 32);
  auto it = lastValue_.lower_bound(lo);
  while (it != lastValue_.end() && it->first < hi) it = lastValue_.erase(it);
}

void MidiRecorder::snapshot(MidiClip& live, uint64_t nowMicros) {
  // Only the new tail is copied under the lock: capture() runs on MIDI input
  // threads and must never wait for the UI to rebuild a long take.
  std::vector<MidiClipEvent> tail;
  std::size_t from = 0;
  double duration = 0;
  bool due = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto& events = take_.events;
    duration = elapsedLocked(nowMicros);
    // Events before the lowest insertion point are unchanged; everything after
    // it is re-copied (almost always just the tail).
    from = std::min({live.events.size(), lowestInsert_, events.size()});
    tail.assign(events.begin() + static_cast<std::ptrdiff_t>(from), events.end());
    lowestInsert_ = kNoInsert;
    due = !rebuilt_ || (nowMicros >= lastRebuildMicros_ && nowMicros - lastRebuildMicros_ >= kRebuildIntervalMicros);
    if (due) {
      rebuilt_ = true;
      lastRebuildMicros_ = nowMicros;
    }
  }
  live.events.erase(live.events.begin() + static_cast<std::ptrdiff_t>(from), live.events.end());
  live.events.insert(live.events.end(), tail.begin(), tail.end());
  // Notes are rebuilt at most every kRebuildIntervalMicros, on the UI thread only.
  if (due) finishMidiClip(live, duration);
  else live.duration = duration;
}

}  // namespace alembic
