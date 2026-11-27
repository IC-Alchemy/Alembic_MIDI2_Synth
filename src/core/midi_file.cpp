#include "core/midi_file.h"

namespace alembic {

bool parseMidiFile(const uint8_t*, std::size_t, MidiClip&, std::string& error) {
  error = "not implemented";
  return false;
}

bool parseStandardMidiFile(const uint8_t*, std::size_t, MidiClip&, std::string& error) {
  error = "not implemented";
  return false;
}

std::vector<uint8_t> writeMidiClip(const MidiClip&) { return {}; }

std::vector<uint8_t> writeStandardMidiFile(const MidiClip&) { return {}; }

}  // namespace alembic
