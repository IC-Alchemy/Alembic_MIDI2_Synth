#include "core/midi_clip.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <utility>

namespace alembic {
namespace {

constexpr char kFileHeader[] = "SMF2CLIP";
constexpr std::size_t kHeaderSize = sizeof(kFileHeader) - 1;
constexpr uint8_t kTicksPerQuarterStatus = 0x3;
constexpr uint8_t kDeltaClockstampStatus = 0x4;
constexpr uint16_t kStartOfClip = 0x20;
constexpr uint16_t kEndOfClip = 0x21;
constexpr double kDefaultQuarterSeconds = 0.5;

uint32_t readBigEndianWord(const uint8_t* data) {
  return (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16) |
         (uint32_t(data[2]) << 8) | data[3];
}

// The optional pre-DCTPQ configuration uses MIDI-CI Set Profile On SysEx7.
// These tags describe target profiles and require a destination negotiation.
bool isProfileOnStart(const Ump& packet) {
  return umpMt(packet) == 0x3 && umpStatus(packet) == 1 && umpChannel(packet) == 6 &&
         umpByte2(packet) == 0x7E && uint8_t(packet.w[1] >> 24) == 0x0D &&
         uint8_t(packet.w[1] >> 16) == 0x22;
}

using OpenNotes = std::map<unsigned, std::deque<std::size_t>>;

void collectNotes(const Ump& packet, double seconds, MidiClip& clip, OpenNotes& openNotes) {
  const auto mt = umpMt(packet);
  if (mt != 0x2 && mt != 0x4) return;

  const auto group = umpGroup(packet);
  const auto channel = umpChannel(packet);
  const auto status = umpStatus(packet);
  const auto pitch = umpByte2(packet);
  const unsigned lane = unsigned(group) * 16 + channel;
  if (status == kOpControlChange && (pitch == 120 || pitch == 123)) {
    auto it = openNotes.lower_bound(lane * 128);
    while (it != openNotes.end() && it->first < (lane + 1) * 128) {
      for (auto index : it->second) clip.notes[index].end = seconds;
      it = openNotes.erase(it);
    }
    return;
  }
  if (pitch >= 128 || (status != kOpNoteOn && status != kOpNoteOff)) return;

  const auto velocity = mt == 0x2 ? scale7To16(umpByte3(packet)) : uint16_t(packet.w[1] >> 16);
  const unsigned key = lane * 128 + pitch;
  if (status == kOpNoteOn && (mt == 0x4 || velocity != 0)) {
    openNotes[key].push_back(clip.notes.size());
    clip.notes.push_back({seconds, seconds, pitch, group, channel, velocity});
    return;
  }

  auto it = openNotes.find(key);
  if (it == openNotes.end()) return;
  clip.notes[it->second.front()].end = seconds;
  it->second.pop_front();
  if (it->second.empty()) openNotes.erase(it);
}

}  // namespace

bool parseMidiClip(const uint8_t* data, std::size_t size, MidiClip& clip, std::string& error) {
  if (!data || size < kHeaderSize || std::memcmp(data, kFileHeader, kHeaderSize) != 0) {
    error = "Expected an SMF2CLIP MIDI Clip File";
    return false;
  }

  MidiClip parsed;
  uint16_t ticksPerQuarter = 0;
  double quarterSeconds = kDefaultQuarterSeconds;
  double seconds = 0;
  uint32_t deltaTicks = 0;
  bool pendingDelta = false;
  bool inSequence = false;
  int profileGroup = -1;

  std::size_t offset = kHeaderSize;
  const auto fail = [&](const char* message) {
    error = std::string(message) + " at byte offset " + std::to_string(offset);
    return false;
  };

  while (offset < size) {
    if (size - offset < 4) return fail("Truncated UMP word");
    Ump packet;
    packet.w[0] = readBigEndianWord(data + offset);
    const auto mt = umpMt(packet);
    packet.words = umpWordCount(mt);
    const std::size_t packetBytes = 4u * packet.words;
    if (size - offset < packetBytes) return fail("Truncated UMP packet");
    for (unsigned i = 1; i < packet.words; ++i) {
      packet.w[i] = readBigEndianWord(data + offset + 4u * i);
    }

    const auto status = umpStatus(packet);
    const auto streamStatus = (packet.w[0] >> 16) & 0x3FF;
    const bool startsClip = mt == 0xF && streamStatus == kStartOfClip;
    const bool endsClip = mt == 0xF && streamStatus == kEndOfClip;
    if (profileGroup >= 0) {
      if (mt != 0x3 || umpGroup(packet) != profileGroup ||
          (status != 2 && status != 3)) {
        return fail("Invalid Set Profile On packet sequence");
      }
      if (status == 3) profileGroup = -1;
    } else if (!ticksPerQuarter && !pendingDelta && isProfileOnStart(packet)) {
      profileGroup = umpGroup(packet);
    } else if (mt == 0 && status == kDeltaClockstampStatus) {
      if (pendingDelta) return fail("Delta Clockstamp without an event");
      deltaTicks = packet.w[0] & 0xFFFFF;
      pendingDelta = true;
    } else if (!ticksPerQuarter) {
      if (mt != 0 || status != kTicksPerQuarterStatus || !pendingDelta || deltaTicks != 0) {
        return fail("Expected initial zero Delta Clockstamp and Ticks Per Quarter Note");
      }
      ticksPerQuarter = uint16_t(packet.w[0]);
      if (!ticksPerQuarter) return fail("Ticks Per Quarter Note must be nonzero");
      pendingDelta = false;
    } else {
      if (mt == 0 && status == kTicksPerQuarterStatus) return fail("Duplicate Ticks Per Quarter Note");
      if (startsClip || endsClip) {
        if (!pendingDelta) return fail("Clip boundary requires a Delta Clockstamp");
        if (startsClip == inSequence) return fail("Unexpected clip boundary");
      }
      if (pendingDelta) {
        seconds += double(deltaTicks) * quarterSeconds / ticksPerQuarter;
        pendingDelta = false;
      }

      if (startsClip) {
        inSequence = true;
      } else if (endsClip) {
        if (size - offset != packetBytes) return fail("Data follows End of Clip");
        finishMidiClip(parsed, seconds);
        clip = std::move(parsed);
        error.clear();
        return true;
      } else if (mt == 0xD && (packet.w[0] & 0x00C0FFFF) == 0) {
        if (!packet.w[1]) return fail("Set Tempo must be nonzero");
        quarterSeconds = packet.w[1] * 1e-8;  // 10-nanosecond units
      } else if (mt >= 1 && mt <= 5) {
        parsed.events.push_back({seconds, packet});
      }
    }
    offset += packetBytes;
  }

  if (profileGroup >= 0) return fail("Incomplete Set Profile On");
  return fail(inSequence ? "Missing End of Clip" : "Missing Start of Clip");
}

void finishMidiClip(MidiClip& clip, double duration) {
  clip.notes.clear();
  clip.longestNote = 0;
  OpenNotes openNotes;
  for (const auto& event : clip.events) collectNotes(event.packet, event.seconds, clip, openNotes);
  for (const auto& entry : openNotes) {
    for (auto index : entry.second) clip.notes[index].end = duration;
  }
  for (const auto& note : clip.notes) clip.longestNote = std::max(clip.longestNote, note.end - note.start);
  clip.duration = duration;
}

}  // namespace alembic
