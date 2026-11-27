#pragma once
// Universal MIDI Packet value type and field helpers. Platform independent:
// everything inside Alembic is UMP. MIDI 1.0 bytes (WinMM fallback) are
// up-converted to MT 0x2 packets before they reach the engine.
//
// Reference: M2-104-UM, Universal MIDI Packet and MIDI 2.0 Protocol.

#include <cstddef>
#include <cstdint>

namespace alembic {

// Reserved source indexes for the on-screen keyboard and file playback.
inline constexpr uint16_t kSourceUi = 0xFFFF;
inline constexpr uint16_t kSourceMidiClip = 0xFFFE;

struct Ump {
  uint32_t w[4] = {};
  uint8_t words = 1;      // 1..4, matches the message type
  uint16_t source = 0;    // endpoint index or a reserved internal source
  uint64_t timeMicros = 0;
};

inline uint8_t umpWordCount(uint8_t mt) {
  static constexpr uint8_t kCounts[16] = {1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4};
  return kCounts[mt & 0xF];
}

inline uint8_t umpMt(const Ump& p) { return static_cast<uint8_t>(p.w[0] >> 28); }
inline uint8_t umpGroup(const Ump& p) { return static_cast<uint8_t>((p.w[0] >> 24) & 0xF); }
inline uint8_t umpStatus(const Ump& p) { return static_cast<uint8_t>((p.w[0] >> 20) & 0xF); }
inline uint8_t umpChannel(const Ump& p) { return static_cast<uint8_t>((p.w[0] >> 16) & 0xF); }
inline uint8_t umpByte2(const Ump& p) { return static_cast<uint8_t>((p.w[0] >> 8) & 0xFF); }
inline uint8_t umpByte3(const Ump& p) { return static_cast<uint8_t>(p.w[0] & 0xFF); }

// MIDI 2.0 channel voice opcodes (MT 0x4 status nibble).
enum Midi2Op : uint8_t {
  kOpRegPerNoteCtrl = 0x0,
  kOpAsgPerNoteCtrl = 0x1,
  kOpRegCtrl = 0x2,
  kOpAsgCtrl = 0x3,
  kOpRelRegCtrl = 0x4,
  kOpRelAsgCtrl = 0x5,
  kOpPerNoteBend = 0x6,
  kOpNoteOff = 0x8,
  kOpNoteOn = 0x9,
  kOpPolyPressure = 0xA,
  kOpControlChange = 0xB,
  kOpProgramChange = 0xC,
  kOpChannelPressure = 0xD,
  kOpPitchBend = 0xE,
  kOpPerNoteMgmt = 0xF,
};

// --- Builders (used by the on-screen keyboard, tests and tools) -----------------

inline Ump makeUmp2(uint32_t w0, uint32_t w1, uint16_t source = kSourceUi) {
  Ump p;
  p.w[0] = w0;
  p.w[1] = w1;
  p.words = 2;
  p.source = source;
  return p;
}

inline uint32_t m2Head(uint8_t group, uint8_t op, uint8_t ch, uint8_t b2, uint8_t b3) {
  return (0x4u << 28) | (uint32_t(group & 0xF) << 24) | (uint32_t(op & 0xF) << 20) |
         (uint32_t(ch & 0xF) << 16) | (uint32_t(b2) << 8) | b3;
}

inline Ump m2NoteOn(uint8_t ch, uint8_t note, uint16_t vel16, uint8_t attrType = 0,
                    uint16_t attr = 0, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpNoteOn, ch, note & 0x7F, attrType),
                  (uint32_t(vel16) << 16) | attr);
}
inline Ump m2NoteOff(uint8_t ch, uint8_t note, uint16_t vel16 = 0, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpNoteOff, ch, note & 0x7F, 0), uint32_t(vel16) << 16);
}
inline Ump m2PolyPressure(uint8_t ch, uint8_t note, uint32_t v, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpPolyPressure, ch, note & 0x7F, 0), v);
}
inline Ump m2PerNoteBend(uint8_t ch, uint8_t note, uint32_t v, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpPerNoteBend, ch, note & 0x7F, 0), v);
}
inline Ump m2PerNoteCtrl(bool registered, uint8_t ch, uint8_t note, uint8_t index, uint32_t v,
                         uint8_t group = 0) {
  return makeUmp2(m2Head(group, registered ? kOpRegPerNoteCtrl : kOpAsgPerNoteCtrl, ch,
                         note & 0x7F, index),
                  v);
}
inline Ump m2PerNoteMgmt(uint8_t ch, uint8_t note, bool detach, bool reset, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpPerNoteMgmt, ch, note & 0x7F,
                         uint8_t((detach ? 2 : 0) | (reset ? 1 : 0))),
                  0);
}
inline Ump m2ControlChange(uint8_t ch, uint8_t cc, uint32_t v, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpControlChange, ch, cc & 0x7F, 0), v);
}
inline Ump m2ChannelPressure(uint8_t ch, uint32_t v, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpChannelPressure, ch, 0, 0), v);
}
inline Ump m2PitchBend(uint8_t ch, uint32_t v, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpPitchBend, ch, 0, 0), v);
}
inline Ump m2ProgramChange(uint8_t ch, uint8_t program, bool bankValid = false, uint8_t msb = 0,
                           uint8_t lsb = 0, uint8_t group = 0) {
  return makeUmp2(m2Head(group, kOpProgramChange, ch, 0, bankValid ? 1 : 0),
                  (uint32_t(program & 0x7F) << 24) | (uint32_t(msb & 0x7F) << 8) | (lsb & 0x7F));
}
inline Ump m2Controller(bool registered, uint8_t ch, uint8_t bank, uint8_t index, uint32_t v,
                        uint8_t group = 0) {
  return makeUmp2(m2Head(group, registered ? kOpRegCtrl : kOpAsgCtrl, ch, bank & 0x7F, index & 0x7F),
                  v);
}

// System real time (MT 0x1).
inline Ump umpSystem(uint8_t status, uint8_t b1 = 0, uint8_t b2 = 0, uint8_t group = 0) {
  Ump p;
  p.w[0] = (0x1u << 28) | (uint32_t(group & 0xF) << 24) | (uint32_t(status) << 16) |
           (uint32_t(b1 & 0x7F) << 8) | (b2 & 0x7F);
  p.words = 1;
  p.source = kSourceUi;
  return p;
}

// --- Value scaling (M2-104-UM appendix D, min-center-max) -------------------------

inline uint32_t scale7To32(uint8_t v7) {
  v7 &= 0x7F;
  const uint32_t shifted = uint32_t(v7) << 25;
  if (v7 <= 0x40) return shifted;
  const uint32_t rep = v7 & 0x3F;  // repeat the lower six bits
  uint32_t fill = 0;
  for (int pos = 19; pos >= -5; pos -= 6) fill |= pos >= 0 ? rep << pos : rep >> -pos;
  return shifted | fill;
}
inline uint16_t scale7To16(uint8_t v7) { return uint16_t(scale7To32(v7) >> 16); }
inline uint32_t scale14To32(uint16_t v14) {
  v14 &= 0x3FFF;
  const uint32_t shifted = uint32_t(v14) << 18;
  if (v14 <= 0x2000) return shifted;
  const uint32_t rep = v14 & 0x1FFF;
  return shifted | (rep << 5) | (rep >> 8);
}

// Delta is a signed two’s-complement word in the matching absolute controller's units.
inline uint32_t applyRelativeController(uint32_t current, uint32_t delta) {
  const int64_t signedDelta = int64_t(delta) - ((delta & 0x80000000u) ? (int64_t(1) << 32) : 0);
  const int64_t next = int64_t(current) + signedDelta;
  if (next < 0) return 0;
  if (next > 0xFFFFFFFFll) return 0xFFFFFFFFu;
  return uint32_t(next);
}

inline bool isChannelParameterController(const Ump& p) {
  return umpMt(p) == 4 && umpStatus(p) >= kOpRegCtrl && umpStatus(p) <= kOpRelAsgCtrl;
}

inline float unit32(uint32_t v) { return float(double(v) / 4294967295.0); }
inline float unit16(uint16_t v) { return float(v) / 65535.0f; }
inline float bipolar32(uint32_t v) {  // 0x80000000 = 0
  return float((double(v) - 2147483648.0) / 2147483648.0);
}
inline uint32_t fromUnit(float x) {
  if (!(x > 0.0f)) return 0;
  if (x >= 1.0f) return 0xFFFFFFFFu;
  return uint32_t(double(x) * 4294967295.0 + 0.5);
}
inline uint32_t fromBipolar(float x) {
  if (x <= -1.0f) return 0;
  if (x >= 1.0f) return 0xFFFFFFFFu;
  return uint32_t(double(x) * 2147483648.0 + 2147483648.0);
}

// MIDI 1.0 byte stream -> UMP MT 0x2 / MT 0x1 / MT 0x3 (SysEx7). One parser per input port.
class Midi1ToUmp {
 public:
  // Feeds one byte. Returns true and fills `out` when a packet is complete.
  // SysEx is emitted in 6-byte SysEx7 packets (`out` may be produced several times).
  template <typename Fn>
  void feed(uint8_t b, uint8_t group, uint16_t source, Fn&& emit) {
    if (b >= 0xF8) {  // real time, may interleave anything
      Ump p = umpSystem(b, 0, 0, group);
      p.source = source;
      emit(p);
      return;
    }
    if (b == 0xF0) {
      sysex_ = true;
      sysexCount_ = 0;
      sysexStarted_ = false;
      return;
    }
    if (b == 0xF7) {
      if (sysex_) flushSysEx(group, source, true, emit);
      sysex_ = false;
      return;
    }
    if (sysex_) {
      if (b & 0x80) {  // status byte aborts SysEx
        sysex_ = false;
      } else {
        sysexBuf_[sysexCount_++] = b;
        if (sysexCount_ == 6) flushSysEx(group, source, false, emit);
        return;
      }
    }
    if (b & 0x80) {
      running_ = b;
      count_ = 0;
      if (b >= 0xF0) {  // system common
        need_ = (b == 0xF1 || b == 0xF3) ? 1 : (b == 0xF2 ? 2 : 0);
        if (need_ == 0) {
          Ump p = umpSystem(b, 0, 0, group);
          p.source = source;
          emit(p);
          running_ = 0;
        }
        return;
      }
      const uint8_t hi = b & 0xF0;
      need_ = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
      return;
    }
    if (running_ == 0) return;
    data_[count_++] = b;
    if (count_ < need_) return;
    count_ = 0;
    Ump p;
    p.source = source;
    if (running_ >= 0xF0) {
      p = umpSystem(running_, data_[0], need_ > 1 ? data_[1] : 0, group);
      p.source = source;
      running_ = 0;
    } else {
      p.w[0] = (0x2u << 28) | (uint32_t(group & 0xF) << 24) | (uint32_t(running_) << 16) |
               (uint32_t(data_[0]) << 8) | (need_ > 1 ? data_[1] : 0);
      p.words = 1;
    }
    emit(p);
  }

 private:
  template <typename Fn>
  void flushSysEx(uint8_t group, uint16_t source, bool end, Fn&& emit) {
    if (sysexCount_ == 0 && !end) return;
    uint8_t form;
    if (!sysexStarted_) form = end ? 0 : 1;
    else form = end ? 3 : 2;
    if (!end && sysexCount_ < 6) return;
    Ump p;
    p.words = 2;
    p.source = source;
    uint8_t b[6] = {};
    for (int i = 0; i < sysexCount_; ++i) b[i] = sysexBuf_[i];
    p.w[0] = (0x3u << 28) | (uint32_t(group & 0xF) << 24) | (uint32_t(form) << 20) |
             (uint32_t(sysexCount_) << 16) | (uint32_t(b[0]) << 8) | b[1];
    p.w[1] = (uint32_t(b[2]) << 24) | (uint32_t(b[3]) << 16) | (uint32_t(b[4]) << 8) | b[5];
    emit(p);
    sysexStarted_ = !end;
    sysexCount_ = 0;
  }

  uint8_t running_ = 0, need_ = 0, count_ = 0;
  uint8_t data_[2] = {};
  bool sysex_ = false, sysexStarted_ = false;
  uint8_t sysexBuf_[6] = {};
  int sysexCount_ = 0;
};

}  // namespace alembic
