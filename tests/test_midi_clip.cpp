#include <cmath>
#include <initializer_list>

#include "core/midi_clip.h"
#include "test_main.h"

using namespace alembic;

namespace {

struct ClipBytes {
  std::vector<uint8_t> data{'S', 'M', 'F', '2', 'C', 'L', 'I', 'P'};

  ClipBytes& words(std::initializer_list<uint32_t> values) {
    for (uint32_t word : values) {
      for (int shift = 24; shift >= 0; shift -= 8) data.push_back(uint8_t(word >> shift));
    }
    return *this;
  }
  ClipBytes& resolution(uint16_t tpq) { return words({0x00400000, 0x00300000u | tpq}); }
  ClipBytes& delta(uint32_t ticks) { return words({0x00400000u | ticks}); }
  ClipBytes& start() { return words({0xF0200000, 0, 0, 0}); }
  ClipBytes& end() { return words({0xF0210000, 0, 0, 0}); }
  ClipBytes& tempo(uint32_t units) { return words({0xD0100000, units, 0, 0}); }
  bool parse(MidiClip& clip, std::string& error) const {
    return parseMidiClip(data.data(), data.size(), clip, error);
  }
};

bool closeTo(double actual, double expected) {
  return std::abs(actual - expected) < 1e-9;
}

}  // namespace

TEST(midi_clip_preserves_timed_ump_order_and_tempo_changes) {
  ClipBytes file;
  file.resolution(480)
      .tempo(50000000)
      .words({0xD0100001, 0x04021800, 0, 0})
      .words({0x21C20500})
      .delta(240).start()
      .words({0x42923C03, 0xABCD7920, 0x42B20700, 0xF1234567})
      .delta(480).tempo(100000000)
      .words({0x42823C03, 0x43217920})
      .delta(480).end();

  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.size() == 4);
  CHECK(clip.notes.size() == 1);
  if (clip.events.size() == 4 && clip.notes.size() == 1) {
    CHECK(closeTo(clip.events[0].seconds, 0));
    CHECK(closeTo(clip.events[1].seconds, 0.25));
    CHECK(closeTo(clip.events[2].seconds, 0.25));
    CHECK(closeTo(clip.events[3].seconds, 0.75));
    CHECK(clip.events[0].packet.words == 1);
    CHECK(clip.events[1].packet.words == 2);
    CHECK(clip.events[1].packet.w[1] == 0xABCD7920);
    CHECK(clip.events[2].packet.w[0] == 0x42B20700);
    CHECK(clip.events[2].packet.w[1] == 0xF1234567);
    const auto& note = clip.notes[0];
    CHECK(note.pitch == 60 && note.group == 2 && note.channel == 2);
    CHECK(note.velocity == 0xABCD);
    CHECK(closeTo(note.start, 0.25));
    CHECK(closeTo(note.end, 0.75));
  }
  CHECK(closeTo(clip.duration, 1.75));
}

TEST(midi_clip_pairs_notes_by_group_channel_and_pitch) {
  ClipBytes file;
  file.resolution(100).delta(0).start()
      .words({0x24913C7F, 0x25913C55, 0x45923C00, 0})
      .delta(100).words({0x24913C20})
      .delta(100).words({0x24913C00, 0x25B17800})
      .delta(100).words({0x24813C00})
      .delta(100).end();

  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.notes.size() == 4);
  if (clip.notes.size() == 4) {
    CHECK(clip.notes[0].velocity == 65535 && closeTo(clip.notes[0].end, 1));
    CHECK(clip.notes[1].group == 5 && closeTo(clip.notes[1].end, 1));
    CHECK(clip.notes[2].channel == 2 && clip.notes[2].velocity == 0);
    CHECK(closeTo(clip.notes[2].end, 2));
    CHECK(closeTo(clip.notes[3].start, 0.5) && closeTo(clip.notes[3].end, 1.5));
  }
}

TEST(midi_clip_accepts_profile_tags_and_timed_noop) {
  ClipBytes file;
  file.words({0x30167E7F, 0x0D22017F, 0x30267F7F, 0x7F7F7F7F, 0x30367F7E, 0x00010000})
      .resolution(100).delta(0).start()
      .delta(0xFFFFF).words({0})
      .delta(5).words({0x60913C7F})  // Reserved message type with one word.
      .delta(100).end();
  MidiClip clip;
  std::string error;
  CHECK_MSG(file.parse(clip, error), "%s", error.c_str());
  CHECK(clip.events.empty() && clip.notes.empty());
  CHECK(closeTo(clip.duration, double(0xFFFFF + 5 + 100) / 200));
}

TEST(midi_clip_rejects_malformed_data_without_replacing_clip) {
  MidiClip clip;
  clip.duration = 42;
  std::string error;
  CHECK(!ClipBytes().parse(clip, error));
  CHECK(!ClipBytes().delta(1).words({0x003001E0}).parse(clip, error));
  CHECK(!ClipBytes().resolution(0).delta(0).start().delta(0).end().parse(clip, error));
  CHECK(!ClipBytes().resolution(480).start().delta(0).end().parse(clip, error));
  CHECK(!ClipBytes().resolution(480).delta(0).end().parse(clip, error));
  CHECK(!ClipBytes().resolution(480).delta(0).start().end().parse(clip, error));
  CHECK(!ClipBytes().resolution(480).delta(0).start().tempo(0).delta(0).end().parse(clip, error));
  CHECK(!ClipBytes().resolution(480).delta(0).start().words({0xD0100000, 0}).parse(clip, error));
  CHECK(!ClipBytes().resolution(480).delta(0).start().delta(0).end().words({0}).parse(clip, error));
  CHECK(!parseMidiClip(nullptr, 1024, clip, error));
  CHECK(!error.empty());
  CHECK(clip.duration == 42);
  CHECK_MSG(ClipBytes().resolution(480).delta(0).start().delta(0).end().parse(clip, error),
            "%s", error.c_str());
  CHECK(clip.duration == 0);
  CHECK(error.empty());
}

TEST(midi_clip_finish_rebuilds_notes_from_events) {
  MidiClip clip;
  clip.events = {{0.0, m2NoteOn(0, 60, 0x8000)}, {0.5, m2NoteOn(1, 62, 0x4000, 0, 0, 3)},
                 {1.0, m2NoteOff(0, 60)}};
  clip.notes.push_back({9, 9, 1, 0, 0, 0});  // stale, must be replaced
  finishMidiClip(clip, 2.0);
  CHECK(clip.notes.size() == 2);
  if (clip.notes.size() == 2) {
    CHECK(clip.notes[0].pitch == 60 && closeTo(clip.notes[0].end, 1.0));
    CHECK(clip.notes[1].group == 3 && closeTo(clip.notes[1].end, 2.0));
  }
  CHECK(closeTo(clip.duration, 2.0) && closeTo(clip.longestNote, 1.5));
}
