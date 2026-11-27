#include <cmath>
#include <cstring>
#include <initializer_list>

#include "core/midi_file.h"
#include "test_main.h"

using namespace alembic;

namespace {

// Builds Standard MIDI File bytes: header(...) then track({...}) / chunk(...).
struct SmfBytes {
  std::vector<uint8_t> data;

  SmfBytes& bytes(std::initializer_list<uint8_t> values) {
    data.insert(data.end(), values.begin(), values.end());
    return *this;
  }
  SmfBytes& u16(uint16_t v) { return bytes({uint8_t(v >> 8), uint8_t(v)}); }
  SmfBytes& u32(uint32_t v) {
    return bytes({uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)});
  }
  SmfBytes& header(uint16_t format, uint16_t ntrks, uint16_t division) {
    bytes({'M', 'T', 'h', 'd'}).u32(6);
    return u16(format).u16(ntrks).u16(division);
  }
  SmfBytes& chunk(const char* id, std::initializer_list<uint8_t> body) {
    bytes({uint8_t(id[0]), uint8_t(id[1]), uint8_t(id[2]), uint8_t(id[3])});
    u32(uint32_t(body.size()));
    return bytes(body);
  }
  SmfBytes& track(std::initializer_list<uint8_t> body) { return chunk("MTrk", body); }

  bool parse(MidiClip& clip, std::string& error) const {
    return parseStandardMidiFile(data.data(), data.size(), clip, error);
  }
};

bool closeTo(double actual, double expected, double tolerance = 1e-6) {
  return std::abs(actual - expected) < tolerance;
}

}  // namespace

TEST(smf_format0_plays_channel_messages) {
  SmfBytes file;
  file.header(0, 1, 480)
      .track({0x00, 0x90, 0x3C, 0x64, 0x83, 0x60, 0x80, 0x3C, 0x00, 0x00, 0xFF, 0x2F, 0x00});
  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.size() == 2);
  CHECK(clip.notes.size() == 1);
  if (clip.events.size() == 2 && clip.notes.size() == 1) {
    CHECK(umpMt(clip.events[0].packet) == 0x2 && umpGroup(clip.events[0].packet) == 0);
    CHECK(clip.events[0].packet.w[0] == 0x20903C64);
    CHECK(clip.events[1].packet.w[0] == 0x20803C00);
    CHECK(closeTo(clip.events[0].seconds, 0.0));
    CHECK(closeTo(clip.events[1].seconds, 0.5));
    CHECK(clip.notes[0].pitch == 60 && clip.notes[0].group == 0 && clip.notes[0].channel == 0);
    CHECK(closeTo(clip.notes[0].start, 0.0) && closeTo(clip.notes[0].end, 0.5));
  }
  CHECK(closeTo(clip.duration, 0.5));
}

TEST(smf_running_status_and_velocity_zero_off) {
  SmfBytes file;
  file.header(0, 1, 480)
      .track({0x00, 0x90, 0x3C, 0x64,   // note on
              0x60, 0x3C, 0x00,         // running status, velocity 0 = note off
              0x00, 0xFF, 0x2F, 0x00});
  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.size() == 2);
  CHECK(clip.notes.size() == 1);
  if (clip.events.size() == 2 && clip.notes.size() == 1) {
    CHECK(clip.events[1].packet.w[0] == 0x20903C00);
    CHECK(closeTo(clip.notes[0].end, 96.0 / 480.0 * 0.5));
  }
  CHECK(closeTo(clip.duration, 96.0 / 480.0 * 0.5));
}

TEST(smf_running_status_survives_meta) {
  SmfBytes file;
  file.header(0, 1, 480)
      .track({0x00, 0x90, 0x3C, 0x64,
              0x00, 0xFF, 0x01, 0x01, 0x41,  // text meta between channel messages
              0x60, 0x3C, 0x00,              // still running status 0x90
              0x00, 0xFF, 0x2F, 0x00});
  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.size() == 2);
  CHECK(clip.notes.size() == 1);
}

TEST(smf_tempo_map_across_tracks) {
  SmfBytes file;
  file.header(1, 2, 480)
      .track({0x00, 0xFF, 0x51, 0x03, 0x0F, 0x42, 0x40,        // 1 000 000 us at tick 0
              0x83, 0x60, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20,  // 500 000 us at tick 480
              0x00, 0xFF, 0x2F, 0x00})
      .track({0x00, 0x90, 0x3C, 0x64,
              0x87, 0x40, 0x80, 0x3C, 0x00,  // off at tick 960
              0x00, 0xFF, 0x2F, 0x00});
  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.notes.size() == 1);
  if (clip.notes.size() == 1) CHECK(closeTo(clip.notes[0].end, 1.5));
  CHECK(closeTo(clip.duration, 1.5));
}

TEST(smf_pairs_notes_across_tracks) {
  SmfBytes file;
  file.header(1, 2, 480)
      .track({0x00, 0x90, 0x3C, 0x64, 0x00, 0xFF, 0x2F, 0x00})
      .track({0x83, 0x60, 0x80, 0x3C, 0x40, 0x00, 0xFF, 0x2F, 0x00});
  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.size() == 2);
  CHECK(clip.notes.size() == 1);
  if (clip.notes.size() == 1) {
    CHECK(closeTo(clip.notes[0].start, 0.0));
    CHECK(closeTo(clip.notes[0].end, 0.5));
  }
}

TEST(smf_smpte_division) {
  {
    // -25 frames per second x 40 ticks per frame = 1000 ticks per second.
    SmfBytes file;
    file.header(0, 1, 0xE728).track({0x83, 0x74, 0x90, 0x3C, 0x64, 0x00, 0xFF, 0x2F, 0x00});
    MidiClip clip;
    std::string error;
    CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
    CHECK(clip.events.size() == 1);
    if (clip.events.size() == 1) CHECK(closeTo(clip.events[0].seconds, 0.5));
  }
  {
    // -29 means 29.97 (30000/1001) frames per second x 80 ticks per frame.
    SmfBytes file;
    file.header(0, 1, 0xE350).track({0x92, 0x5E, 0x90, 0x3C, 0x64, 0x00, 0xFF, 0x2F, 0x00});
    MidiClip clip;
    std::string error;
    CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
    CHECK(clip.events.size() == 1);
    if (clip.events.size() == 1) {
      CHECK(closeTo(clip.events[0].seconds, 2398.0 / (80.0 * 30000.0 / 1001.0), 1e-9));
    }
  }
}

TEST(smf_skips_sysex_meta_and_unknown_chunks) {
  SmfBytes file;
  file.header(1, 1, 480)
      .chunk("XFIR", {0x01, 0x02, 0x03})
      .track({0x00, 0xFF, 0x03, 0x02, 'A', 'B',        // track name
              0x00, 0xF0, 0x03, 0x7E, 0x01, 0xF7,      // SysEx
              0x00, 0x90, 0x3C, 0x64,
              0x00, 0xF7, 0x02, 0x01, 0x02,            // SysEx continuation / escape
              0x60, 0x3C, 0x00,                        // running status after SysEx
              0x00, 0xFF, 0x58, 0x04, 0x04, 0x02, 0x18, 0x08,  // time signature
              0x00, 0xFF, 0x2F, 0x00})
      .chunk("ZZZZ", {});
  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.size() == 2);
  CHECK(clip.notes.size() == 1);
  CHECK(closeTo(clip.duration, 96.0 / 480.0 * 0.5));
}

TEST(smf_missing_end_of_track_is_tolerated) {
  SmfBytes file;
  file.header(0, 1, 480).track({0x00, 0x90, 0x3C, 0x64, 0x60, 0x80, 0x3C, 0x40});
  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.size() == 2);
  CHECK(clip.notes.size() == 1);
  CHECK(closeTo(clip.duration, 96.0 / 480.0 * 0.5));
}

TEST(smf_rejects_bad_files_without_touching_clip) {
  MidiClip clip;
  clip.duration = 42;
  std::string error;
  const auto rejected = [&](const SmfBytes& file) {
    error.clear();
    const bool ok = file.parse(clip, error);
    return !ok && !error.empty() && clip.duration == 42 && clip.events.empty();
  };

  const std::initializer_list<uint8_t> note = {0x00, 0x90, 0x3C, 0x64, 0x00, 0xFF, 0x2F, 0x00};
  CHECK(rejected(SmfBytes().header(2, 1, 480).track(note)));  // format 2
  CHECK(rejected(SmfBytes().header(3, 1, 480).track(note)));  // unknown format
  CHECK(rejected(SmfBytes().bytes({'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1})));  // truncated MThd
  CHECK(rejected(SmfBytes().bytes({'M', 'T', 'h', 'd'})));
  CHECK(rejected(SmfBytes().bytes({'M', 'T', 'h', 'd', 0, 0, 0, 2, 0, 1})));  // MThd too short
  CHECK(rejected(SmfBytes().header(0, 1, 0).track(note)));                   // zero PPQ
  CHECK(rejected(SmfBytes().header(0, 1, 0xE700).track(note)));              // zero ticks/frame
  CHECK(rejected(SmfBytes().header(0, 1, 0xE640).track(note)));              // -26 fps is not SMPTE
  CHECK(rejected(SmfBytes().header(0, 1, 480)));                             // no tracks
  CHECK(rejected(SmfBytes().header(0, 1, 480).track(
      {0x81, 0x81, 0x81, 0x81, 0x01, 0x90, 0x3C, 0x64})));                   // 5-byte VLQ
  CHECK(rejected(SmfBytes().header(0, 1, 480).track({0x00, 0x90, 0x3C})));   // data past chunk
  CHECK(rejected(SmfBytes().header(0, 1, 480).track({0x00, 0x90, 0x3C, 0x64, 0x10})));  // dangling delta
  CHECK(rejected(SmfBytes().header(0, 1, 480).track({0x00, 0xFF, 0x01, 0x05, 0x41})));  // meta past end
  CHECK(rejected(SmfBytes().header(0, 1, 480).track({0x00, 0xF0, 0x05, 0x7E})));        // SysEx past end
  CHECK(rejected(SmfBytes().header(0, 1, 480).track({0x00, 0x3C, 0x64})));   // no running status
  CHECK(rejected(SmfBytes().header(0, 1, 480).track({0x00, 0x90, 0x3C, 0x90})));  // bad data byte
  CHECK(rejected(SmfBytes().header(0, 1, 480).track({0x00, 0xF8})));         // real time in a file
  CHECK(rejected(SmfBytes().header(0, 1, 480).track(
      {0x00, 0xFF, 0x51, 0x03, 0x00, 0x00, 0x00})));                         // zero tempo
  {
    SmfBytes truncated;  // MTrk claims more bytes than the file holds
    truncated.header(0, 1, 480).bytes({'M', 'T', 'r', 'k', 0, 0, 0, 20, 0x00, 0x90, 0x3C, 0x64});
    CHECK(rejected(truncated));
  }
  CHECK(rejected(SmfBytes().bytes({'R', 'I', 'F', 'F', 0, 0, 0, 0, 'R', 'M', 'I', 'D'})));
  CHECK(rejected(SmfBytes()));  // empty
  CHECK(!parseStandardMidiFile(nullptr, 1024, clip, error));
  CHECK(!error.empty());
  CHECK(clip.duration == 42);

  CHECK_MSG(SmfBytes().header(0, 1, 480).track(note).parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.size() == 1 && clip.notes.size() == 1);  // note held to the end
  CHECK(closeTo(clip.duration, 0.0));
  CHECK(error.empty());
}

TEST(midi_file_detects_format) {
  SmfBytes smf;
  smf.header(0, 1, 480).track({0x00, 0x90, 0x3C, 0x64, 0x60, 0x80, 0x3C, 0x00});
  MidiClip clip;
  std::string error;
  CHECK_MSG(parseMidiFile(smf.data.data(), smf.data.size(), clip, error), "%s", error.c_str());
  CHECK(clip.notes.size() == 1);

  MidiClip source;
  source.events = {{0.0, m2NoteOn(0, 64, 0x8000)}, {0.5, m2NoteOff(0, 64)}};
  finishMidiClip(source, 1.0);
  const auto clipFile = writeMidiClip(source);
  CHECK(clipFile.size() > 8);
  MidiClip fromClip;
  CHECK_MSG(parseMidiFile(clipFile.data(), clipFile.size(), fromClip, error), "%s", error.c_str());
  CHECK(fromClip.events.size() == 2 && fromClip.notes.size() == 1);

  const uint8_t junk[] = {'R', 'I', 'F', 'F', 0, 0, 0, 0};
  MidiClip untouched;
  untouched.duration = 7;
  CHECK(!parseMidiFile(junk, sizeof(junk), untouched, error));
  CHECK(!error.empty() && untouched.duration == 7);
  CHECK(!parseMidiFile(nullptr, 0, untouched, error));
}

namespace {

// A MIDI 1.0 channel message as an MT 0x2 packet.
Ump midi1(uint8_t status, uint8_t data1, uint8_t data2 = 0, uint8_t group = 0) {
  Ump p;
  p.w[0] = (0x2u << 28) | (uint32_t(group) << 24) | (uint32_t(status) << 16) |
           (uint32_t(data1) << 8) | data2;
  return p;
}

}  // namespace

TEST(midi2_writer_round_trips) {
  MidiClip clip;
  clip.events = {{0.0, m2NoteOn(2, 60, 0x1234, 0, 0, 5)},
                 {0.1, m2PerNoteBend(2, 60, 0x90000000, 5)},
                 {0.2, m2NoteOff(2, 60, 0, 5)},
                 {0.25, midi1(0xB0, 1, 99)},
                 {100.0, m2NoteOn(0, 72, 0xFFFF)}};  // gap longer than one 20-bit clockstamp
  finishMidiClip(clip, 101.0);

  const auto bytes = writeMidiClip(clip);
  CHECK(bytes.size() > 8 && std::memcmp(bytes.data(), "SMF2CLIP", 8) == 0);
  MidiClip back;
  std::string error;
  CHECK_MSG(parseMidiClip(bytes.data(), bytes.size(), back, error), "%s", error.c_str());
  CHECK(back.events.size() == clip.events.size());
  if (back.events.size() == clip.events.size()) {
    for (std::size_t i = 0; i < clip.events.size(); ++i) {
      const auto& want = clip.events[i];
      const auto& got = back.events[i];
      CHECK(got.packet.words == umpWordCount(umpMt(want.packet)));
      for (unsigned w = 0; w < got.packet.words; ++w) CHECK(got.packet.w[w] == want.packet.w[w]);
      CHECK(closeTo(got.seconds, want.seconds, 1.0 / 19200.0));
    }
  }
  CHECK(closeTo(back.duration, 101.0, 1.0 / 19200.0));
  CHECK(back.notes.size() == 2);
  if (back.notes.size() == 2) {
    CHECK(back.notes[0].group == 5 && back.notes[0].channel == 2 && back.notes[0].velocity == 0x1234);
    CHECK(closeTo(back.notes[0].end, 0.2, 1.0 / 19200.0));
    CHECK(closeTo(back.notes[1].end, 101.0, 1.0 / 19200.0));
  }
}

TEST(midi2_writer_splits_very_long_gaps) {
  MidiClip clip;
  clip.events = {{0.0, m2NoteOn(0, 60, 0x8000)}, {0.5, m2NoteOff(0, 60)}};
  finishMidiClip(clip, 300.0);  // 200 s of silence at the end: several NOOP-bridged clockstamps
  const auto bytes = writeMidiClip(clip);
  MidiClip back;
  std::string error;
  CHECK_MSG(parseMidiClip(bytes.data(), bytes.size(), back, error), "%s", error.c_str());
  CHECK(closeTo(back.duration, 300.0, 1.0 / 19200.0));
  CHECK(back.events.size() == 2);

  MidiClip empty;
  const auto emptyBytes = writeMidiClip(empty);
  CHECK_MSG(parseMidiClip(emptyBytes.data(), emptyBytes.size(), back, error), "%s", error.c_str());
  CHECK(back.events.empty() && closeTo(back.duration, 0.0));
}

TEST(midi2_writer_does_not_drift_over_many_events) {
  MidiClip clip;
  for (int i = 0; i < 2000; ++i) {
    // Spacing is not a whole number of ticks; per-event rounding would accumulate.
    clip.events.push_back({i * 0.0123457, midi1(0xB0, 1, uint8_t(i & 0x7F))});
  }
  finishMidiClip(clip, 2000 * 0.0123457);
  const auto bytes = writeMidiClip(clip);
  MidiClip back;
  std::string error;
  CHECK_MSG(parseMidiClip(bytes.data(), bytes.size(), back, error), "%s", error.c_str());
  CHECK(back.events.size() == clip.events.size());
  if (back.events.size() == clip.events.size()) {
    for (std::size_t i = 0; i < clip.events.size(); ++i) {
      CHECK(closeTo(back.events[i].seconds, clip.events[i].seconds, 1.0 / 19200.0));
    }
  }
}

TEST(smf_writer_round_trips_midi1) {
  MidiClip clip;
  clip.events = {{0.0, midi1(0x90, 60, 100)},    {0.0123, midi1(0xB0, 7, 64)},
                 {0.3337, midi1(0xE0, 0, 0x40)}, {0.5, midi1(0xC1, 5)},
                 {0.75, midi1(0xD0, 33)},        {1.0, midi1(0x80, 60, 0)}};
  finishMidiClip(clip, 1.25);

  const auto bytes = writeStandardMidiFile(clip);
  CHECK(bytes.size() > 14 && std::memcmp(bytes.data(), "MThd", 4) == 0);
  MidiClip back;
  std::string error;
  CHECK_MSG(parseStandardMidiFile(bytes.data(), bytes.size(), back, error), "%s", error.c_str());
  CHECK(back.events.size() == clip.events.size());
  if (back.events.size() == clip.events.size()) {
    for (std::size_t i = 0; i < clip.events.size(); ++i) {
      CHECK(back.events[i].packet.w[0] == clip.events[i].packet.w[0]);
      CHECK(closeTo(back.events[i].seconds, clip.events[i].seconds, 1.0 / 1920.0));
    }
  }
  CHECK(closeTo(back.duration, 1.25, 1.0 / 1920.0));
  CHECK(back.notes.size() == 1);
}

TEST(smf_writer_translates_midi2) {
  struct Case {
    Ump packet;
    std::vector<uint32_t> expected;  // MIDI 1.0 messages it becomes
  };
  const std::vector<Case> cases = {
      {m2NoteOn(0, 60, 0x0001), {0x20903C01}},  // never velocity 0
      {m2NoteOn(0, 60, 0xFFFF), {0x20903C7F}},
      {m2NoteOn(0, 60, 0x0000), {0x20903C01}},  // a MIDI 2.0 Note On is never a Note Off
      {m2NoteOff(0, 60, 0xFFFF), {0x20803C7F}},
      {m2PolyPressure(0, 60, 0x80000000), {0x20A03C40}},
      {m2ChannelPressure(1, 0xFE000000), {0x20D17F00}},
      {m2ControlChange(0, 74, 0x80000000), {0x20B04A40}},
      {m2PitchBend(0, 0x80000000), {0x20E00040}},
      {m2PitchBend(0, 0xFFFFFFFF), {0x20E07F7F}},
      {m2ProgramChange(0, 5, true, 1, 2), {0x20B00001, 0x20B02002, 0x20C00500}},
      {m2ProgramChange(0, 6), {0x20C00600}},
      {m2Controller(true, 0, 0, 0, 0x0C000000), {0x20B06500, 0x20B06400, 0x20B00606, 0x20B02600}},
      {m2Controller(false, 2, 1, 2, 0x80000000), {0x20B26301, 0x20B26202, 0x20B20640, 0x20B22600}},
      {m2PerNoteBend(0, 60, 0x80000000), {}},
      {m2PerNoteCtrl(true, 0, 60, 1, 0x80000000), {}},
      {m2PerNoteMgmt(0, 60, true, false), {}},
      {umpSystem(0xF8), {}},
      {m2NoteOn(0, 61, 0x8000, 0, 0, 3), {0x20903D40}},  // group is flattened
  };

  MidiClip clip;
  std::vector<uint32_t> expected;
  std::vector<double> expectedTimes;
  for (std::size_t i = 0; i < cases.size(); ++i) {
    clip.events.push_back({0.01 * double(i), cases[i].packet});
    for (uint32_t word : cases[i].expected) {
      expected.push_back(word);
      expectedTimes.push_back(0.01 * double(i));
    }
  }
  finishMidiClip(clip, 1.0);

  const auto bytes = writeStandardMidiFile(clip);
  MidiClip back;
  std::string error;
  CHECK_MSG(parseStandardMidiFile(bytes.data(), bytes.size(), back, error), "%s", error.c_str());
  CHECK(back.events.size() == expected.size());
  if (back.events.size() == expected.size()) {
    for (std::size_t i = 0; i < expected.size(); ++i) {
      CHECK_MSG(back.events[i].packet.w[0] == expected[i], "message %zu: got %08X want %08X", i,
                (unsigned)back.events[i].packet.w[0], (unsigned)expected[i]);
      CHECK(closeTo(back.events[i].seconds, expectedTimes[i], 1.0 / 1920.0));
    }
  }
}

TEST(smf_writer_header_and_empty_clip) {
  MidiClip clip;
  const auto bytes = writeStandardMidiFile(clip);
  const std::vector<uint8_t> expected = {
      'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x03, 0xC0,  // format 0, 1 track, 960 PPQ
      'M', 'T', 'r', 'k', 0, 0, 0, 11,
      0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20,                 // tempo 500 000 at tick 0
      0x00, 0xFF, 0x2F, 0x00};                                  // End of Track at duration 0
  CHECK(bytes == expected);

  clip.events = {{0.0, midi1(0x90, 60, 100)}};
  finishMidiClip(clip, 200000.0);  // 384 000 000 ticks: more than a 4-byte VLQ holds
  const auto longBytes = writeStandardMidiFile(clip);
  MidiClip back;
  std::string error;
  CHECK_MSG(parseStandardMidiFile(longBytes.data(), longBytes.size(), back, error), "%s",
            error.c_str());
  CHECK(closeTo(back.duration, 200000.0, 1.0 / 1920.0));
}
