#pragma once
// What it takes to survive a MIDI connection that goes away: deciding which
// inputs to close and open again, and letting go of the notes a lost input was
// holding. Platform independent, so the tests cover it without any MIDI hardware.

#include <array>
#include <bitset>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/ump.h"

namespace alembic {

// The keys and sustain pedals one input holds down. When the input disappears
// its note offs never come, so release() supplies them.
class HeldNotes {
 public:
  void feed(const Ump& p) {
    const uint8_t mt = umpMt(p), op = umpStatus(p);
    if (mt != 0x2 && mt != 0x4) return;
    const uint8_t d1 = umpByte2(p) & 0x7F, d2 = umpByte3(p) & 0x7F;
    Group& g = groups_[umpGroup(p)];
    const uint8_t ch = umpChannel(p);
    if (op == kOpNoteOn || op == kOpNoteOff) {
      const bool down = op == kOpNoteOn && (mt == 0x4 || d2 > 0);  // MIDI 1.0: velocity 0 is a note off
      if (!g) {
        if (!down) return;
        g = std::make_unique<Channels>();
      }
      (*g)[ch].keys[d1] = down;
    } else if (op == kOpControlChange && d1 == 64) {
      const bool down = mt == 0x4 ? p.w[1] >= 0x80000000u : d2 >= 64;
      if (!g) {
        if (!down) return;
        g = std::make_unique<Channels>();
      }
      (*g)[ch].sustain = down;
    }
  }

  // Calls emit(Ump) with the pedal up and note off for everything still held.
  template <typename F>
  void release(uint16_t source, F&& emit) {
    for (uint8_t group = 0; group < 16; ++group) {
      if (!groups_[group]) continue;
      for (uint8_t ch = 0; ch < 16; ++ch) {
        Channel& c = (*groups_[group])[ch];
        auto send = [&](Ump p) {
          p.source = source;
          emit(p);
        };
        if (c.sustain) send(m2ControlChange(ch, 64, 0, group));
        if (c.keys.any())
          for (uint8_t key = 0; key < 128; ++key)
            if (c.keys[key]) send(m2NoteOff(ch, key, 0, group));
      }
      groups_[group].reset();
    }
  }

 private:
  struct Channel {
    std::bitset<128> keys;
    bool sustain = false;
  };
  using Channels = std::array<Channel, 16>;
  using Group = std::unique_ptr<Channels>;
  std::array<Group, 16> groups_;
};

// Decides what to close and what to open. Ids are the backend's endpoint ids.
class MidiReconnect {
 public:
  static constexpr uint64_t kRetryMs = 5000;  // between tries at an input that is there but won't open

  struct Open {
    std::wstring id;
    bool lost = false;  // the system reported it disconnected
  };
  struct Plan {
    std::vector<std::wstring> close, open;
  };

  // "" wants every input.
  void want(const std::wstring& id) {
    wanted_ = id;
    active_ = true;
    retryAt_.clear();
  }
  void wantNothing() { active_ = false; }
  bool active() const { return active_; }

  // present: the endpoints that exist now. A lost input that is present again
  // is closed and opened: its old connection stays silent.
  Plan plan(const std::vector<std::wstring>& present, const std::vector<Open>& open, uint64_t nowMs) const {
    Plan out;
    if (!active_) return out;
    auto isPresent = [&](const std::wstring& id) {
      for (const auto& p : present)
        if (same(p, id)) return true;
      return false;
    };
    for (const auto& o : open)
      if (o.lost || !isPresent(o.id)) out.close.push_back(o.id);
    for (const auto& p : present) {
      if (!wanted_.empty() && !same(p, wanted_)) continue;
      bool stays = false;
      for (const auto& o : open) stays = stays || (same(o.id, p) && !o.lost);
      const auto retry = retryAt_.find(p);
      if (!stays && (retry == retryAt_.end() || nowMs >= retry->second)) out.open.push_back(p);
    }
    return out;
  }
  void tried(const std::wstring& id, bool ok, uint64_t nowMs) {
    if (ok) retryAt_.erase(id);
    else retryAt_[id] = nowMs + kRetryMs;
  }

  // Endpoint ids are device paths: Windows may change their case.
  static bool same(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? wchar_t(c - L'A' + L'a') : c; };
    for (size_t i = 0; i < a.size(); ++i)
      if (lower(a[i]) != lower(b[i])) return false;
    return true;
  }

 private:
  std::wstring wanted_;
  bool active_ = false;
  std::map<std::wstring, uint64_t> retryAt_;
};

}  // namespace alembic
