// MIDI 2.0 per-note controllers: the values one note received, and what the
// registered numbers mean (M2-104, after the CC numbers they share).
#pragma once

#include <array>
#include <bitset>

namespace alembic {

// Registered controllers take slots 0..255, assignable ones 256..511.
inline constexpr int kPerNoteSlots = 512;
inline constexpr int kPerNoteBendSlot = kPerNoteSlots;  // "received" flag for note bend

inline constexpr int perNoteSlot(bool registered, int index) { return (registered ? 0 : 256) + (index & 0xFF); }

struct PerNoteValues {
  std::array<float, kPerNoteSlots> value{};  // 0..1, valid where `received` is set
  std::bitset<kPerNoteSlots> received;
  void set(int slot, float v) {
    value[size_t(slot)] = v;
    received.set(size_t(slot));
  }
  void clear() { received.reset(); }
};

// Controllers that rest at the center and move both ways.
inline constexpr bool perNoteCentered(bool registered, int index) {
  return registered && (index == 8 || index == 10 || (index >= 70 && index <= 79));
}

// The name of a registered per-note controller, or nullptr if it has none.
inline constexpr const char* perNoteName(int index) {
  switch (index) {
    case 1: return "Modulation";
    case 2: return "Breath";
    case 3: return "Pitch";
    case 7: return "Volume";
    case 8: return "Balance";
    case 10: return "Pan";
    case 11: return "Expression";
    case 70: return "Sound variation";
    case 71: return "Harmonics";
    case 72: return "Release time";
    case 73: return "Attack time";
    case 74: return "Timbre";
    case 75: return "Decay";
    case 76: return "Vibrato rate";
    case 77: return "Vibrato depth";
    case 78: return "Vibrato delay";
    case 91: return "Reverb send";
    case 92: return "Tremolo depth";
    case 93: return "Chorus send";
    case 94: return "Detune depth";
    case 95: return "Phaser depth";
    default: return nullptr;
  }
}

}  // namespace alembic
