#pragma once
// MIDI files <-> MidiClip. Reads Standard MIDI Files (.mid, formats 0 and 1)
// and MIDI Clip Files (.midi2, SMF2CLIP); writes both. Every parser leaves
// `clip` untouched on failure.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/midi_clip.h"

namespace alembic {

// Picks the reader from the header: "MThd" (SMF) or "SMF2CLIP".
bool parseMidiFile(const uint8_t* data, std::size_t size, MidiClip& clip, std::string& error);

// Standard MIDI File, format 0 or 1, metrical or SMPTE division. Channel
// messages become MT 0x2 packets on group 0; meta (except tempo) and SysEx are skipped.
bool parseStandardMidiFile(const uint8_t* data, std::size_t size, MidiClip& clip, std::string& error);

// SMF2CLIP (.midi2): 9600 ticks per quarter at 500 000 us per quarter. Lossless.
std::vector<uint8_t> writeMidiClip(const MidiClip& clip);

// SMF format 0 (.mid), 960 PPQ, 120 BPM. MIDI 2.0 packets are translated to
// MIDI 1.0; per-note bend, per-note controllers and groups are lost.
std::vector<uint8_t> writeStandardMidiFile(const MidiClip& clip);

}  // namespace alembic
