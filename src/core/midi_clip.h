#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/ump.h"

namespace alembic {

struct MidiClipEvent {
  double seconds;
  Ump packet;
};

struct MidiClipNote {
  double start, end;
  uint8_t pitch, group, channel;
  uint16_t velocity;
};

struct MidiClip {
  std::vector<MidiClipEvent> events;
  std::vector<MidiClipNote> notes;
  double duration = 0;
  double longestNote = 0;
};

// Reads the M2-116-U SMF2CLIP format. Timing includes configuration preroll
// and the End of Clip delta. On failure, the previous clip is preserved.
bool parseMidiClip(const uint8_t* data, std::size_t size, MidiClip& clip, std::string& error);

}  // namespace alembic
