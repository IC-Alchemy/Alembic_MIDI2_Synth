#include "core/midi_file.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace alembic {
namespace {

constexpr char kSmfHeader[] = "MThd";
constexpr char kSmfTrack[] = "MTrk";
constexpr char kClipHeader[] = "SMF2CLIP";
constexpr std::size_t kChunkIdSize = 4;
constexpr std::size_t kChunkHeaderSize = 8;  // id + length
constexpr std::size_t kClipHeaderSize = sizeof(kClipHeader) - 1;
constexpr uint32_t kDefaultMicrosPerQuarter = 500000;

constexpr const char* kPastTrackEnd = "Event data runs past the end of the track";

uint16_t readBigEndian16(const uint8_t* data) { return uint16_t((data[0] << 8) | data[1]); }

uint32_t readBigEndian32(const uint8_t* data) {
  return (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16) | (uint32_t(data[2]) << 8) | data[3];
}

// --- Reader -----------------------------------------------------------------

struct TrackEvent {
  uint64_t tick;
  Ump packet;
};

struct TempoChange {
  uint64_t tick;
  uint32_t microsPerQuarter;
};

struct TrackResult {
  const char* error = nullptr;  // nullptr on success
  std::size_t errorOffset = 0;  // within the track chunk body
  uint64_t endTick = 0;
};

// Variable-length quantity of at most four bytes. Returns an error message or nullptr.
const char* readVlq(const uint8_t* data, std::size_t end, std::size_t& pos, uint32_t& value) {
  value = 0;
  for (int i = 0; i < 4; ++i) {
    if (pos >= end) return kPastTrackEnd;
    const uint8_t byte = data[pos++];
    value = (value << 7) | (byte & 0x7F);
    if (!(byte & 0x80)) return nullptr;
  }
  return "Variable-length quantity longer than four bytes";
}

// Reads one MTrk body. Channel messages become MT 0x2 packets on group 0 and tempo
// changes are collected; every other meta event and SysEx is skipped by its length.
// Running status persists across meta and SysEx events.
TrackResult parseTrack(const uint8_t* data, std::size_t length, std::vector<TrackEvent>& events,
                       std::vector<TempoChange>& tempos) {
  TrackResult result;
  std::size_t pos = 0;
  std::size_t eventStart = 0;
  uint64_t tick = 0;
  uint8_t running = 0;
  const auto fail = [&](const char* message) {
    result.error = message;
    result.errorOffset = eventStart;
    return result;
  };

  while (pos < length) {
    eventStart = pos;
    uint32_t delta = 0;
    if (const char* message = readVlq(data, length, pos, delta)) return fail(message);
    tick += delta;
    if (pos >= length) return fail(kPastTrackEnd);

    uint8_t status = data[pos];
    if (status & 0x80) {
      ++pos;
      if (status < 0xF0) running = status;
    } else if (running) {
      status = running;
    } else {
      return fail("Data byte without a status byte");
    }

    if (status < 0xF0) {
      const std::size_t dataBytes = (status & 0xE0) == 0xC0 ? 1 : 2;  // program, channel pressure
      if (length - pos < dataBytes) return fail(kPastTrackEnd);
      const uint8_t data1 = data[pos];
      const uint8_t data2 = dataBytes > 1 ? data[pos + 1] : 0;
      if ((data1 | data2) & 0x80) return fail("Data byte with the high bit set");
      pos += dataBytes;
      Ump packet;
      packet.w[0] = (0x2u << 28) | (uint32_t(status) << 16) | (uint32_t(data1) << 8) | data2;
      events.push_back({tick, packet});
    } else if (status == 0xFF) {  // meta event: type, length, data
      if (pos >= length) return fail(kPastTrackEnd);
      const uint8_t type = data[pos++];
      uint32_t metaLength = 0;
      if (const char* message = readVlq(data, length, pos, metaLength)) return fail(message);
      if (length - pos < metaLength) return fail(kPastTrackEnd);
      if (type == 0x2F) {  // End of Track
        result.endTick = tick;
        return result;
      }
      if (type == 0x51 && metaLength == 3) {  // Set Tempo, microseconds per quarter note
        const uint32_t micros =
            (uint32_t(data[pos]) << 16) | (uint32_t(data[pos + 1]) << 8) | data[pos + 2];
        if (!micros) return fail("Set Tempo must be nonzero");
        tempos.push_back({tick, micros});
      }
      pos += metaLength;
    } else if (status == 0xF0 || status == 0xF7) {  // SysEx: length, data
      uint32_t sysexLength = 0;
      if (const char* message = readVlq(data, length, pos, sysexLength)) return fail(message);
      if (length - pos < sysexLength) return fail(kPastTrackEnd);
      pos += sysexLength;
    } else {
      return fail("Unsupported status byte");
    }
  }
  result.endTick = tick;  // no End of Track: the last event ends the track
  return result;
}

// Piecewise-linear tick to seconds conversion, one segment per tempo.
struct TimeSegment {
  uint64_t tick;
  double seconds;
  double secondsPerTick;
};

double ticksToSeconds(const std::vector<TimeSegment>& segments, uint64_t tick) {
  // segments[0].tick is 0, so the search never lands before the first segment.
  const auto after = std::upper_bound(
      segments.begin(), segments.end(), tick,
      [](uint64_t value, const TimeSegment& segment) { return value < segment.tick; });
  const TimeSegment& segment = *(after - 1);
  return segment.seconds + double(tick - segment.tick) * segment.secondsPerTick;
}

}  // namespace

bool parseStandardMidiFile(const uint8_t* data, std::size_t size, MidiClip& clip,
                           std::string& error) {
  if (!data || size < kChunkIdSize || std::memcmp(data, kSmfHeader, kChunkIdSize) != 0) {
    error = "Expected a Standard MIDI File";
    return false;
  }
  const auto fail = [&](const char* message, std::size_t offset) {
    error = std::string(message) + " at byte offset " + std::to_string(offset);
    return false;
  };

  if (size < kChunkHeaderSize + 6) return fail("Truncated MThd chunk", 0);
  const uint32_t headerLength = readBigEndian32(data + kChunkIdSize);
  if (headerLength < 6) return fail("MThd chunk is shorter than 6 bytes", 0);
  if (size - kChunkHeaderSize < headerLength) return fail("Truncated MThd chunk", 0);
  const uint16_t format = readBigEndian16(data + 8);
  const uint16_t division = readBigEndian16(data + 12);
  if (format == 2) {
    error = "SMF format 2 (sequential patterns) is not supported";
    return false;
  }
  if (format > 2) return fail("Unknown SMF format", 8);

  // Division: ticks per quarter note, or SMPTE frames per second x ticks per frame.
  double smpteSecondsPerTick = 0;
  uint16_t ticksPerQuarter = 0;
  if (division & 0x8000) {
    const int framesPerSecond = -int8_t(division >> 8);
    const unsigned ticksPerFrame = division & 0xFF;
    if (framesPerSecond != 24 && framesPerSecond != 25 && framesPerSecond != 29 &&
        framesPerSecond != 30) {
      return fail("Unsupported SMPTE frame rate", 12);
    }
    if (!ticksPerFrame) return fail("SMPTE ticks per frame must be nonzero", 12);
    const double fps = framesPerSecond == 29 ? 30000.0 / 1001.0 : double(framesPerSecond);
    smpteSecondsPerTick = 1.0 / (fps * ticksPerFrame);
  } else {
    ticksPerQuarter = division;
    if (!ticksPerQuarter) return fail("Ticks per quarter note must be nonzero", 12);
  }

  // Every track's events, in file order; merged by tick below.
  std::vector<TrackEvent> events;
  std::vector<TempoChange> tempos;
  uint64_t endTick = 0;
  std::size_t trackCount = 0;
  std::size_t offset = kChunkHeaderSize + headerLength;
  // Fewer than eight trailing bytes cannot hold a chunk header; they are ignored.
  while (size - offset >= kChunkHeaderSize) {
    const uint32_t length = readBigEndian32(data + offset + kChunkIdSize);
    const std::size_t body = offset + kChunkHeaderSize;
    if (size - body < length) return fail("Chunk runs past the end of the file", offset);
    if (std::memcmp(data + offset, kSmfTrack, kChunkIdSize) == 0) {
      const TrackResult track = parseTrack(data + body, length, events, tempos);
      if (track.error) return fail(track.error, body + track.errorOffset);
      endTick = std::max(endTick, track.endTick);
      ++trackCount;
    }  // unknown chunk types are skipped by length
    offset = body + length;
  }
  if (!trackCount) return fail("Standard MIDI File has no tracks", offset);

  // Ties keep track order, then file order: that is the order they were collected in.
  const auto byTick = [](const auto& a, const auto& b) { return a.tick < b.tick; };
  std::stable_sort(events.begin(), events.end(), byTick);
  std::stable_sort(tempos.begin(), tempos.end(), byTick);

  std::vector<TimeSegment> segments;
  if (ticksPerQuarter) {
    const auto perTick = [&](uint32_t micros) { return micros * 1e-6 / ticksPerQuarter; };
    segments.push_back({0, 0.0, perTick(kDefaultMicrosPerQuarter)});
    for (const auto& tempo : tempos) {
      const TimeSegment last = segments.back();
      if (tempo.tick == last.tick) {
        segments.back().secondsPerTick = perTick(tempo.microsPerQuarter);
      } else {
        segments.push_back({tempo.tick, last.seconds + double(tempo.tick - last.tick) * last.secondsPerTick,
                            perTick(tempo.microsPerQuarter)});
      }
    }
  } else {
    segments.push_back({0, 0.0, smpteSecondsPerTick});  // tempo does not apply
  }

  MidiClip parsed;
  parsed.events.reserve(events.size());
  for (const auto& event : events) {
    parsed.events.push_back({ticksToSeconds(segments, event.tick), event.packet});
  }
  finishMidiClip(parsed, ticksToSeconds(segments, endTick));
  clip = std::move(parsed);
  error.clear();
  return true;
}

bool parseMidiFile(const uint8_t* data, std::size_t size, MidiClip& clip, std::string& error) {
  if (data && size >= kChunkIdSize && std::memcmp(data, kSmfHeader, kChunkIdSize) == 0) {
    return parseStandardMidiFile(data, size, clip, error);
  }
  if (data && size >= kClipHeaderSize && std::memcmp(data, kClipHeader, kClipHeaderSize) == 0) {
    return parseMidiClip(data, size, clip, error);
  }
  error = "Not a MIDI file: expected an MThd or SMF2CLIP header";
  return false;
}

// --- Writers ----------------------------------------------------------------

namespace {

constexpr uint16_t kClipTicksPerQuarter = 9600;
constexpr double kClipTicksPerSecond = 2.0 * kClipTicksPerQuarter;  // 500 000 us per quarter
constexpr uint32_t kClipTempoUnits = 50000000;                      // the same, in 10 ns units
constexpr uint32_t kDeltaClockstamp = 0x00400000;                   // MT 0x0, status 0x4
constexpr uint32_t kMaxClockstamp = 0xFFFFF;                        // 20 bits of ticks
constexpr uint32_t kStartOfClipWord = 0xF0200000;
constexpr uint32_t kEndOfClipWord = 0xF0210000;
constexpr uint32_t kSetTempoWord = 0xD0100000;

constexpr uint16_t kSmfTicksPerQuarter = 960;
constexpr double kSmfTicksPerSecond = 2.0 * kSmfTicksPerQuarter;  // 120 BPM
constexpr uint32_t kMaxVlq = 0x0FFFFFFF;

// Seconds to ticks, rounded to nearest. Deltas are taken between these absolute
// ticks, so rounding errors never accumulate.
uint64_t toTicks(double seconds, double ticksPerSecond) {
  const double ticks = seconds * ticksPerSecond;
  if (!(ticks > 0)) return 0;  // negative or NaN
  if (ticks >= 9e15) return uint64_t(9e15);
  return uint64_t(ticks + 0.5);
}

void putWord(std::vector<uint8_t>& out, uint32_t word) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(word >> shift));
}

void putChunkHeader(std::vector<uint8_t>& out, const char* id, uint32_t length) {
  out.insert(out.end(), id, id + kChunkIdSize);
  putWord(out, length);
}

void putVlq(std::vector<uint8_t>& out, uint32_t value) {
  uint8_t bytes[4];
  int count = 0;
  bytes[count++] = value & 0x7F;
  while (value >>= 7) bytes[count++] = uint8_t(0x80 | (value & 0x7F));
  while (count) out.push_back(bytes[--count]);
}

// One MIDI 1.0 channel message: two or three bytes.
struct ChannelMessage {
  uint8_t bytes[3];
  uint8_t size;
};

// What a single packet becomes: a registered controller needs four messages.
struct ChannelMessages {
  ChannelMessage items[4];
  unsigned count = 0;

  void add(uint8_t status, uint8_t data1, uint8_t data2) {
    items[count++] = {{status, uint8_t(data1 & 0x7F), uint8_t(data2 & 0x7F)}, 3};
  }
  void add(uint8_t status, uint8_t data1) {
    items[count++] = {{status, uint8_t(data1 & 0x7F), 0}, 2};
  }
};

// MT 0x2 channel messages are written as they are; other statuses are dropped.
void collectMidi1(const Ump& p, ChannelMessages& out) {
  const uint8_t status = uint8_t(p.w[0] >> 16);
  if (status < 0x80 || status >= 0xF0) return;
  if ((status & 0xE0) == 0xC0) {  // program change, channel pressure
    out.add(status, umpByte2(p));
  } else {
    out.add(status, umpByte2(p), umpByte3(p));
  }
}

// MT 0x4 to MIDI 1.0 following the M2-104 default translation. Per-note bend,
// per-note controllers, per-note management and relative controllers have no
// MIDI 1.0 equivalent and are dropped, as are note attributes.
void collectMidi2(const Ump& p, ChannelMessages& out) {
  const uint8_t channel = umpChannel(p);
  const uint8_t index = umpByte2(p) & 0x7F;  // note number, controller or bank
  const uint32_t value = p.w[1];
  const uint8_t value7 = uint8_t(value >> 25);
  switch (umpStatus(p)) {
    case kOpNoteOff:
      out.add(uint8_t(0x80 | channel), index, value7);
      break;
    case kOpNoteOn:  // a Note On must not become a Note Off: velocity 0 turns into 1
      out.add(uint8_t(0x90 | channel), index, std::max<uint8_t>(1, value7));
      break;
    case kOpPolyPressure:
      out.add(uint8_t(0xA0 | channel), index, value7);
      break;
    case kOpControlChange:
      out.add(uint8_t(0xB0 | channel), index, value7);
      break;
    case kOpProgramChange:
      if (umpByte3(p) & 1) {  // bank valid: bank select MSB and LSB come first
        out.add(uint8_t(0xB0 | channel), 0, uint8_t(value >> 8));
        out.add(uint8_t(0xB0 | channel), 32, uint8_t(value));
      }
      out.add(uint8_t(0xC0 | channel), uint8_t(value >> 24));
      break;
    case kOpChannelPressure:
      out.add(uint8_t(0xD0 | channel), value7);
      break;
    case kOpPitchBend: {
      const uint32_t bend = value >> 18;  // 14 bits
      out.add(uint8_t(0xE0 | channel), uint8_t(bend & 0x7F), uint8_t(bend >> 7));
      break;
    }
    case kOpRegCtrl:
    case kOpAsgCtrl: {  // RPN / NRPN: select, then data entry MSB and LSB
      const bool registered = umpStatus(p) == kOpRegCtrl;
      const uint8_t status = uint8_t(0xB0 | channel);
      out.add(status, registered ? 101 : 99, index);
      out.add(status, registered ? 100 : 98, umpByte3(p));
      out.add(status, 6, value7);
      out.add(status, 38, uint8_t((value >> 18) & 0x7F));
      break;
    }
    default:
      break;
  }
}

}  // namespace

std::vector<uint8_t> writeMidiClip(const MidiClip& clip) {
  std::vector<uint8_t> out(kClipHeader, kClipHeader + kClipHeaderSize);
  putWord(out, kDeltaClockstamp);
  putWord(out, 0x00300000u | kClipTicksPerQuarter);
  putWord(out, kDeltaClockstamp);
  for (uint32_t word : {kStartOfClipWord, 0u, 0u, 0u}) putWord(out, word);
  putWord(out, kDeltaClockstamp);
  for (uint32_t word : {kSetTempoWord, kClipTempoUnits, 0u, 0u}) putWord(out, word);

  // A Delta Clockstamp holds 20 bits. A longer gap is bridged by clockstamped
  // NOOPs, which the parser accepts, before the clockstamp of the next message.
  uint64_t previousTick = 0;
  const auto putClockstamp = [&](double seconds) {
    const uint64_t tick = std::max(previousTick, toTicks(seconds, kClipTicksPerSecond));
    uint64_t delta = tick - previousTick;
    previousTick = tick;
    for (; delta > kMaxClockstamp; delta -= kMaxClockstamp) {
      putWord(out, kDeltaClockstamp | kMaxClockstamp);
      putWord(out, 0);  // NOOP
    }
    putWord(out, kDeltaClockstamp | uint32_t(delta));
  };

  for (const auto& event : clip.events) {
    const uint8_t mt = umpMt(event.packet);
    if (mt < 1 || mt > 5) continue;
    putClockstamp(event.seconds);
    for (unsigned i = 0; i < umpWordCount(mt); ++i) putWord(out, event.packet.w[i]);
  }
  putClockstamp(clip.duration);
  for (uint32_t word : {kEndOfClipWord, 0u, 0u, 0u}) putWord(out, word);
  return out;
}

std::vector<uint8_t> writeStandardMidiFile(const MidiClip& clip) {
  std::vector<uint8_t> track = {0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20};  // 500 000 us per quarter

  // A gap longer than a four-byte variable-length quantity is bridged by empty text events.
  uint64_t previousTick = 0;
  const auto putDelta = [&](uint64_t tick) {
    uint64_t delta = tick - previousTick;
    previousTick = tick;
    for (; delta > kMaxVlq; delta -= kMaxVlq) {
      putVlq(track, kMaxVlq);
      track.insert(track.end(), {0xFF, 0x01, 0x00});
    }
    putVlq(track, uint32_t(delta));
  };

  for (const auto& event : clip.events) {
    const uint8_t mt = umpMt(event.packet);
    ChannelMessages messages;
    if (mt == 0x2) {
      collectMidi1(event.packet, messages);
    } else if (mt == 0x4) {
      collectMidi2(event.packet, messages);
    }
    const uint64_t tick = std::max(previousTick, toTicks(event.seconds, kSmfTicksPerSecond));
    for (unsigned i = 0; i < messages.count; ++i) {
      putDelta(tick);  // later messages of one packet share its tick
      track.insert(track.end(), messages.items[i].bytes, messages.items[i].bytes + messages.items[i].size);
    }
  }
  putDelta(std::max(previousTick, toTicks(clip.duration, kSmfTicksPerSecond)));
  track.insert(track.end(), {0xFF, 0x2F, 0x00});  // End of Track

  std::vector<uint8_t> out;
  putChunkHeader(out, kSmfHeader, 6);
  for (uint16_t word : {uint16_t(0), uint16_t(1), kSmfTicksPerQuarter}) {  // format 0, one track
    out.push_back(uint8_t(word >> 8));
    out.push_back(uint8_t(word));
  }
  putChunkHeader(out, kSmfTrack, uint32_t(track.size()));
  out.insert(out.end(), track.begin(), track.end());
  return out;
}

}  // namespace alembic
