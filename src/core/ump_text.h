#pragma once
// Human-readable UMP decoding for the MIDI monitor (ported from MIDI2Sound's
// common/ump_text). Platform independent; allocates, so control thread only.

#include <cstdint>
#include <string>

#include "core/ump.h"

namespace alembic {

// Short type label, e.g. "M2 NoteOn", "M1 PolyPressure", "SysEx7", "Stream EndpointInfo", "Flex".
std::string umpTypeName(const Ump& p);

// Full decode of the fields, e.g.
//   "G0 Ch1 NoteOn n=60 (C4) vel=0xC000 (75.0%) attr=0/0x0000"
//   "G0 Ch3 PolyPressure n=38 (D2) 119 (93.7%)"
std::string umpDescribe(const Ump& p);

// Raw words as hex, e.g. "40903C00 C0000000".
std::string umpHex(const Ump& p);

// MIDI-CI message name for a Universal SysEx Sub-ID#2 (M2-101-UM Appendix D).
const char* ciMessageName(uint8_t subId2);

// "C4" style note name (MIDI 60 = C4).
std::string midiNoteName(uint8_t note);

// MIDI 2.0 Flex Data Set Key Signature (MT 0xD, bank 0, status 5).
struct KeySignature {
  int sharpsFlats = -8;  // -8 = unknown
  uint8_t tonic = 0;     // 0 unknown, 1..7 = A..G
  uint8_t group = 0, address = 0, channel = 0;
  uint16_t pitchClasses = 0;
  int tonicPitchClass = -1;
};
bool decodeKeySignature(const Ump& p, KeySignature& out);

}  // namespace alembic
