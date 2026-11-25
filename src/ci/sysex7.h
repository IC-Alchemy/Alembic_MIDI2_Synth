#pragma once
// UMP SysEx7 (message type 0x3) transport for MIDI-CI. A payload is the
// message without F0/F7 (it starts at 7E). Splitting turns one payload into
// 64-bit packets of up to six bytes; the assembler joins packets back into
// payloads, keeping a separate partial message per (endpoint, group).
//
// Adapted from MIDI2Sound's src/ci/sysex7.h. Not real-time: used on the
// control thread only.

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "core/ump.h"

namespace alembic::ci {

enum SysExForm : uint8_t { kComplete = 0, kStart = 1, kContinue = 2, kEnd = 3 };

inline std::vector<Ump> packetizeSysEx7(uint8_t group, const uint8_t* data, size_t size, uint16_t source = 0) {
  std::vector<Ump> out;
  size_t pos = 0;
  do {
    const size_t n = size - pos < 6 ? size - pos : 6;
    const bool first = pos == 0, last = pos + n >= size;
    const uint8_t form = first && last ? kComplete : first ? kStart : last ? kEnd : kContinue;
    uint8_t b[6] = {};
    for (size_t i = 0; i < n; ++i) b[i] = data[pos + i] & 0x7F;
    Ump p;
    p.words = 2;
    p.source = source;
    p.w[0] = (0x3u << 28) | (uint32_t(group & 0xF) << 24) | (uint32_t(form) << 20) | (uint32_t(n) << 16) |
             (uint32_t(b[0]) << 8) | b[1];
    p.w[1] = (uint32_t(b[2]) << 24) | (uint32_t(b[3]) << 16) | (uint32_t(b[4]) << 8) | b[5];
    out.push_back(p);
    pos += n;
  } while (pos < size);
  return out;
}

class SysEx7Assembler {
 public:
  explicit SysEx7Assembler(size_t maxBytes = 1 << 20) : max_(maxBytes) {}

  // Feeds one packet. Returns true when `out` holds a complete payload. A Start
  // before the previous End discards the partial message; a Continue or End
  // with no Start, and over-long messages, are dropped and counted.
  bool feed(const Ump& p, std::vector<uint8_t>& out) {
    if (umpMt(p) != 0x3) return false;
    const uint8_t form = (p.w[0] >> 20) & 0xF;
    size_t n = (p.w[0] >> 16) & 0xF;
    if (n > 6) n = 6;
    const uint8_t b[6] = {uint8_t(p.w[0] >> 8), uint8_t(p.w[0]),       uint8_t(p.w[1] >> 24),
                          uint8_t(p.w[1] >> 16), uint8_t(p.w[1] >> 8), uint8_t(p.w[1])};
    Partial& s = partial_[{p.source, umpGroup(p)}];
    switch (form) {
      case kComplete:
        if (s.active) ++dropped_;
        s = {};
        out.assign(b, b + n);
        return true;
      case kStart:
        if (s.active) ++dropped_;
        s.active = true;
        s.bytes.assign(b, b + n);
        return false;
      case kContinue:
      case kEnd:
        if (!s.active) {
          ++dropped_;
          return false;
        }
        if (s.bytes.size() + n > max_) {
          ++dropped_;
          s = {};
          return false;
        }
        s.bytes.insert(s.bytes.end(), b, b + n);
        if (form == kContinue) return false;
        out = std::move(s.bytes);
        s = {};
        return true;
      default:
        ++dropped_;
        return false;
    }
  }

  void reset() { partial_.clear(); }
  uint64_t dropped() const { return dropped_; }

 private:
  struct Partial {
    bool active = false;
    std::vector<uint8_t> bytes;
  };
  size_t max_;
  std::map<std::pair<uint16_t, uint8_t>, Partial> partial_;
  uint64_t dropped_ = 0;
};

}  // namespace alembic::ci
