// Step sequencer: polymetric lanes, timing, keys, the arpeggiator mode, patch
// storage and the engine playing it into voices.
#include <algorithm>
#include <cmath>
#include <vector>

#include "core/engine.h"
#include "core/patch.h"
#include "core/step_sequencer.h"
#include "core/ump.h"
#include "test_main.h"

using namespace alembic;

namespace {

constexpr float kSr = 48000;

seq::Settings plainSequence() {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Sequencer;
  s.keys = seq::Keys::Play;
  return s;
}

struct Played {
  std::vector<seq::NoteEvent> events;
  int ons() const {
    int n = 0;
    for (const auto& e : events) n += e.on ? 1 : 0;
    return n;
  }
  std::vector<int> onNotes() const {
    std::vector<int> v;
    for (const auto& e : events)
      if (e.on) v.push_back(e.note);
    return v;
  }
};

// Runs the generator over [from, to) in small slices, like the engine's blocks.
Played play(seq::Generator& g, double from, double to, bool running = true, double slice = 0.01) {
  Played p;
  std::array<seq::NoteEvent, 256> buf{};
  for (double t = from; t < to - 1e-12; t += slice) {
    const double end = std::min(to, t + slice);
    const int n = g.advance(t, end, running, buf.data(), int(buf.size()));
    p.events.insert(p.events.end(), buf.begin(), buf.begin() + n);
  }
  return p;
}

Patch seqPatch() {
  Patch p;
  p.polyphony = 4;
  auto add = [&](const char* id, const char* type, std::map<std::string, float> params = {}) {
    PatchModule m;
    m.id = id;
    m.type = type;
    m.params = std::move(params);
    p.modules.push_back(std::move(m));
  };
  add("osc", "osc.basic", {{"wave", 0.f}});
  add("env", "env.adsr", {{"a", 0.002f}, {"d", 0.05f}, {"s", 1.f}, {"r", 0.03f}});
  add("vca", "util.vca");
  add("vo", "io.voice", {{"level", 1.f}, {"spread", 0.f}});
  add("out", "io.out", {{"vol", 0.f}, {"clip", 0.f}});
  add("lanes", "seq.lanes");
  p.cables.push_back(Cable{{"osc", "out"}, {"vca", "in"}});
  p.cables.push_back(Cable{{"env", "env"}, {"vca", "cv"}});
  p.cables.push_back(Cable{{"vca", "out"}, {"vo", "in"}});
  p.cables.push_back(Cable{{"vo", "l"}, {"out", "l"}});
  p.cables.push_back(Cable{{"vo", "r"}, {"out", "r"}});
  p.wireAllNoteInputs();
  return p;
}

struct Rig {
  Engine e;
  std::vector<float> l, r;
  explicit Rig(const Patch& p) {
    e.prepare(kSr, 512);
    e.loadPatch(p);
  }
  void run(float seconds) {
    const int total = int(seconds * kSr);
    l.assign(256, 0);
    r.assign(256, 0);
    for (int done = 0; done < total; done += 256) e.process(l.data(), r.data(), std::min(256, total - done));
  }
  // Notes sounding with their gate up, from the lane views.
  std::vector<int> gatedNotes() const {
    std::vector<int> v;
    for (int i = 0; i < kMaxLanes; ++i) {
      const auto lv = e.laneView(i);
      if (lv.active && lv.gate) v.push_back(lv.note);
    }
    return v;
  }
};

bool has(const std::vector<int>& v, int x) { return std::find(v.begin(), v.end(), x) != v.end(); }

}  // namespace

TEST(seq_lanes_loop_on_their_own_lengths) {
  seq::LaneData a, b, c;
  a.length = 16;
  b.length = 7;
  c.length = 8;
  c.start = 4;
  c.divide = 2;
  CHECK(seq::cursorAt(a, 20) == 4);
  CHECK(seq::cursorAt(b, 20) == 6);
  // Loop 4..7, moving every second step: steps 0,1 -> 4; 2,3 -> 5; ... 8,9 -> 4.
  CHECK(seq::cursorAt(c, 0) == 4 && seq::cursorAt(c, 1) == 4 && seq::cursorAt(c, 2) == 5);
  CHECK(seq::cursorAt(c, 8) == 4);
  CHECK(seq::cursorAt(b, -1) == 6);
}

TEST(seq_settings_round_trip_through_json) {
  seq::Settings s = seq::starter();
  s.rate = seq::Rate::EighthTriplet;
  s.swing = 0.25f;
  s.arp.pattern = arp::Pattern::Converge;
  s.arp.octaves = 3;
  s.lane(seq::Lane::ModC).divide = 3;
  s.lane(seq::Lane::ModC).start = 2;
  const seq::Settings r = seq::fromJson(Json::parse(seq::toJson(s).dump()));
  CHECK(r.mode == seq::Mode::Sequencer);
  CHECK(r.rate == seq::Rate::EighthTriplet);
  CHECK(std::fabs(r.swing - 0.25f) < 1e-6f);
  CHECK(r.arp.pattern == arp::Pattern::Converge && r.arp.octaves == 3);
  CHECK(r.lane(seq::Lane::Filter).length == 7);
  CHECK(r.lane(seq::Lane::ModC).divide == 3 && r.lane(seq::Lane::ModC).start == 2);
  for (int l = 0; l < seq::kLanes; ++l)
    for (int k = 0; k < seq::kMaxSteps; ++k)
      CHECK(std::fabs(r.lanes[size_t(l)].v[size_t(k)] - s.lanes[size_t(l)].v[size_t(k)]) < 1e-3f);
}

TEST(seq_sanitize_clamps_lanes) {
  seq::Settings s = seq::neutral();
  s.lane(seq::Lane::Note).v[0] = 99.4f;
  s.lane(seq::Lane::Octave).v[0] = -7;
  s.lane(seq::Lane::Gate).v[0] = 0.7f;
  s.lane(seq::Lane::Velocity).length = 0;
  s.lane(seq::Lane::Filter).start = 40;
  s.lane(seq::Lane::Filter).length = 8;
  const seq::Settings r = seq::sanitized(s);
  CHECK(r.lane(seq::Lane::Note).v[0] == float(seq::kNoteDegrees));
  CHECK(r.lane(seq::Lane::Octave).v[0] == -2.f);
  CHECK(r.lane(seq::Lane::Gate).v[0] == 1.f);
  CHECK(r.lane(seq::Lane::Velocity).length == 1);
  CHECK(r.lane(seq::Lane::Filter).start == 7);
}

TEST(seq_generator_plays_gated_steps_on_the_scale) {
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v[0] = 1;
  s.lane(seq::Lane::Gate).v[2] = 1;
  s.lane(seq::Lane::Note).v[2] = 2;  // third degree of the major scale: E
  s.lane(seq::Lane::Velocity).v[2] = 0.5f;
  seq::Generator g;
  g.setScale(seq::majorScale());
  g.setSettings(s);
  const Played p = play(g, 0, 1);  // four 16ths
  CHECK(p.ons() == 2);
  const auto notes = p.onNotes();
  CHECK(notes.size() == 2 && notes[0] == 48 && notes[1] == 52);  // C3, E3
  // Every note ends; the velocity lane sets the second note's velocity.
  int offs = 0;
  for (const auto& e : p.events) {
    offs += e.on ? 0 : 1;
    if (e.on && e.note == 52) CHECK(std::fabs(e.velocity - 0.5f) < 1e-6f);
  }
  CHECK(offs == 2);
}

TEST(seq_octave_lane_and_transpose_move_the_phrase) {
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v[0] = 1;
  s.lane(seq::Lane::Octave).v[0] = 1;
  s.transpose = 2;
  seq::Generator g;
  g.setSettings(s);
  const auto notes = play(g, 0, 0.2).onNotes();
  CHECK(notes.size() == 1 && notes[0] == 48 + 12 + 2);
}

TEST(seq_a_held_key_transposes_the_sequence) {
  seq::Settings s = plainSequence();
  s.keys = seq::Keys::Transpose;
  s.lane(seq::Lane::Gate).v.fill(1);
  seq::Generator g;
  g.setSettings(s);
  CHECK(g.capturesKeys());
  g.keyDown(55, 1.f);
  auto notes = play(g, 0, 0.2).onNotes();
  CHECK(notes.size() == 1 && notes[0] == 55);
  g.keyUp(55);
  notes = play(g, 0.2, 0.3).onNotes();
  CHECK(notes.size() == 1 && notes[0] == 48);
}

TEST(seq_trigger_keys_play_from_the_first_step_while_held) {
  seq::Settings s = plainSequence();
  s.keys = seq::Keys::Trigger;
  s.lane(seq::Lane::Gate).v.fill(1);
  for (int k = 0; k < 16; ++k) s.lane(seq::Lane::Note).v[size_t(k)] = float(k);
  seq::Generator g;
  g.setSettings(s);
  CHECK(play(g, 0, 2).ons() == 0);  // nothing until a key goes down
  g.keyDown(50, 1.f);
  const auto notes = play(g, 2.1, 2.8).onNotes();  // steps 9, 10, 11 of the grid
  CHECK(notes.size() == 3);
  if (notes.size() == 3) CHECK(notes[0] == 50 && notes[1] == 51 && notes[2] == 52);  // lanes start over
  g.keyUp(50);
  CHECK(play(g, 2.8, 3.5).ons() == 0);
}

TEST(seq_swing_delays_every_second_step) {
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v.fill(1);
  s.swing = 0.5f;  // half a 16th: step 1 at 0.375 instead of 0.25
  seq::Generator g;
  g.setSettings(s);
  CHECK(play(g, 0, 0.3).ons() == 1);
  CHECK(play(g, 0.3, 0.37).ons() == 0);
  CHECK(play(g, 0.37, 0.4).ons() == 1);
}

TEST(seq_stop_and_jumps_silence_what_sounds) {
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v.fill(1);
  s.gate = 1.f;
  seq::Generator g;
  g.setSettings(s);
  std::array<seq::NoteEvent, 64> buf{};
  int n = g.advance(0, 0.1, true, buf.data(), 64);
  CHECK(n == 1 && buf[0].on);
  n = g.advance(0.1, 0.2, false, buf.data(), 64);  // transport stopped
  CHECK(n == 1 && !buf[0].on && buf[0].note == 48);
  n = g.advance(0, 0.1, true, buf.data(), 64);
  CHECK(n == 1 && buf[0].on);
  n = g.advance(4.0, 4.1, true, buf.data(), 64);  // relocated: the old note ends, step 16 plays
  CHECK(n == 2 && !buf[0].on && buf[1].on);
}

TEST(seq_legato_repeats_restart_cleanly) {
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v.fill(1);
  s.gate = 1.f;
  seq::Generator g;
  g.setSettings(s);
  const Played p = play(g, 0, 1.0, true, 0.03);
  // Each step ends the last note before starting the same note again.
  int sounding = 0;
  for (const auto& e : p.events) {
    sounding += e.on ? 1 : -1;
    CHECK(sounding >= 0 && sounding <= 1);
  }
  CHECK(p.ons() == 4);
}

TEST(seq_arpeggiator_mode_plays_the_held_chord) {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  s.lane(seq::Lane::Velocity).v.fill(1);
  s.arp.pattern = arp::Pattern::Up;
  seq::Generator g;
  g.setSettings(s);
  CHECK(g.capturesKeys());
  g.keyDown(60, 1.f);
  g.keyDown(64, 1.f);
  g.keyDown(67, 1.f);
  const auto notes = play(g, 0, 1).onNotes();
  CHECK(notes.size() == 4);
  if (notes.size() == 4) CHECK(notes[0] == 60 && notes[1] == 64 && notes[2] == 67 && notes[3] == 60);
}

TEST(seq_lanes_shape_arpeggiator_notes) {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  s.lane(seq::Lane::Velocity).v.fill(1);
  s.lane(seq::Lane::Octave).v.fill(1);
  s.lane(seq::Lane::Filter).v[0] = 0.9f;
  s.lane(seq::Lane::ModB).v[0] = 0.25f;
  seq::Generator g;
  g.setSettings(s);
  g.keyDown(60, 1.f);
  const Played p = play(g, 0, 0.2);
  CHECK(p.ons() == 1);
  for (const auto& e : p.events)
    if (e.on) {
      CHECK(e.note == 72);
      CHECK(std::fabs(e.values[0] - 0.9f) < 1e-6f);
      CHECK(std::fabs(e.values[2] - 0.25f) < 1e-6f);
    }
}

TEST(seq_patch_stores_sequencers_by_note_in) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  p.sequencers[id] = seq::starter();
  p.sequencers["ghost"] = seq::starter();
  const Patch r = Patch::fromJson(Json::parse(p.toJson().dump()));
  CHECK(r.sequencers.count(id) == 1);
  CHECK(r.sequencers.count("ghost") == 0);  // no such Note In
  CHECK(r.sequencers.at(id).lane(seq::Lane::Filter).length == 7);
}

TEST(seq_engine_plays_the_sequence_into_voices) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v[0] = 1;
  s.lane(seq::Lane::Note).v[0] = 7;  // chromatic engine default: G3
  s.gate = 1.f;
  p.sequencers[id] = s;
  Rig rig(p);
  rig.run(0.05f);
  CHECK(has(rig.gatedNotes(), 55));
  CHECK(rig.e.seqCursor(0, int(seq::Lane::Gate)) == 0);
}

TEST(seq_engine_takes_live_edits_without_recompiling) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  Rig rig(p);
  rig.run(0.02f);
  CHECK(rig.gatedNotes().empty());
  CHECK(rig.e.seqCursor(0, 0) == -1);
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v.fill(1);
  s.gate = 1.f;
  rig.e.setSequencer(id, s);
  CHECK(rig.e.patch().sequencers.count(id) == 1);
  rig.run(0.3f);
  CHECK(has(rig.gatedNotes(), 48));
}

TEST(seq_engine_step_lanes_hold_the_notes_values) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v[0] = 1;
  s.lane(seq::Lane::Filter).v[0] = 1.f;  // filter fully up: +1 bipolar
  s.lane(seq::Lane::ModA).v[0] = 0.5f;
  s.gate = 1.f;
  p.sequencers[id] = s;
  // Outputs nothing is connected to start at zero amount: open them as a route would.
  p.find("lanes")->outputAmounts["filter"] = 1.f;
  p.find("lanes")->outputAmounts["moda"] = 1.f;
  Rig rig(p);
  rig.run(0.05f);
  int lane = -1;
  for (int i = 0; i < kMaxLanes; ++i)
    if (rig.e.laneView(i).active && rig.e.laneView(i).gate) lane = i;
  CHECK(lane >= 0);
  if (lane >= 0) {
    CHECK(std::fabs(rig.e.laneOutput("lanes", 0, lane) - 1.f) < 1e-4f);
    CHECK(std::fabs(rig.e.laneOutput("lanes", 1, lane) - 0.5f) < 1e-4f);
  }
}

TEST(seq_engine_arpeggiator_takes_the_keys) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  s.lane(seq::Lane::Velocity).v.fill(1);
  s.lane(seq::Lane::Octave).v.fill(1);  // every arp note an octave up: tells them from the keys
  s.gate = 0.9f;
  p.sequencers[id] = s;
  Rig rig(p);
  rig.e.sendUmp(m2NoteOn(0, 60, 0xC000));
  rig.run(0.05f);
  const auto notes = rig.gatedNotes();
  CHECK(has(notes, 72));
  CHECK(!has(notes, 60));
  rig.e.sendUmp(m2NoteOff(0, 60));
  rig.run(0.3f);
  CHECK(rig.gatedNotes().empty());
}

TEST(seq_engine_switching_to_the_arpeggiator_releases_held_keys) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  Rig rig(p);
  rig.e.sendUmp(m2NoteOn(0, 62, 0xC000));
  rig.run(0.02f);
  CHECK(has(rig.gatedNotes(), 62));
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  rig.e.setSequencer(id, s);
  rig.run(0.02f);
  CHECK(!has(rig.gatedNotes(), 62));
}

TEST(seq_swung_ratchets_stay_inside_their_step) {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  s.lane(seq::Lane::Velocity).v.fill(1);
  s.swing = 0.5f;
  s.arp.ratchet = 4;
  s.arp.ratchetChance = 1.f;
  seq::Generator g;
  g.setSettings(s);
  g.keyDown(60, 1.f);
  // Step 0 at 0 and the swung step 1 at 0.375: all eight repeats land before step 2 at 0.5.
  CHECK(play(g, 0, 0.5, true, 0.005).ons() == 8);
}

TEST(seq_flush_finishes_on_a_short_buffer) {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  s.lane(seq::Lane::Velocity).v.fill(1);
  s.arp.pattern = arp::Pattern::Chord;
  s.gate = 1.f;
  seq::Generator g;
  g.setSettings(s);
  for (int n : {60, 64, 67}) g.keyDown(uint8_t(n), 1.f);
  CHECK(play(g, 0, 0.1).ons() == 3);
  std::array<seq::NoteEvent, 2> small{};
  CHECK(g.advance(0.1, 0.2, false, small.data(), 2) == 2);
  std::array<seq::NoteEvent, 8> rest{};
  const int n = g.advance(0.2, 0.3, false, rest.data(), 8);
  CHECK(n == 1 && !rest[0].on);
}

TEST(seq_arp_octaves_follow_the_tuning_period) {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  s.lane(seq::Lane::Velocity).v.fill(1);
  s.arp.octaves = 2;
  seq::Generator g;
  seq::ScaleMap edo19 = seq::chromaticScale();
  edo19.period = 19;
  edo19.count = 19;
  for (int i = 0; i < 19; ++i) edo19.steps[size_t(i)] = int16_t(i);
  g.setScale(edo19);
  g.setSettings(s);
  g.keyDown(60, 1.f);
  const auto notes = play(g, 0, 0.5).onNotes();
  CHECK(notes.size() == 2 && notes[0] == 60 && notes[1] == 79);
}

TEST(seq_engine_sustain_pedal_does_not_hold_sequencer_notes) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v[0] = 1;
  s.gate = 0.25f;
  p.sequencers[id] = s;
  Rig rig(p);
  rig.e.sendUmp(m2ControlChange(0, 64, 0xFFFFFFFFu));
  rig.run(0.01f);
  CHECK(has(rig.gatedNotes(), 48));
  rig.run(0.08f);  // the step's gate (a quarter of a 16th) has ended
  CHECK(rig.gatedNotes().empty());
}

TEST(seq_engine_a_new_patch_drops_queued_edits) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  Rig rig(p);
  rig.run(0.01f);
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  rig.e.setSequencer(id, s);  // posted, not yet taken by the audio thread
  rig.e.loadPatch(seqPatch());  // same Note In id, no sequencer
  rig.e.sendUmp(m2NoteOn(0, 60, 0xC000));
  rig.run(0.02f);
  CHECK(has(rig.gatedNotes(), 60));  // keys play voices: the stale arp edit was dropped
}

TEST(seq_engine_recompiles_keep_the_lanes_moving) {
  Patch p = seqPatch();
  const std::string id = p.noteIns().at(0);
  seq::Settings s = plainSequence();
  s.lane(seq::Lane::Gate).v.fill(1);
  p.sequencers[id] = s;
  Rig rig(p);
  rig.run(0.7f);  // 120 BPM: about step 5
  const int before = rig.e.seqCursor(0, int(seq::Lane::Gate));
  CHECK(before >= 4);
  PatchModule extra;
  extra.id = "extra";
  extra.type = "util.vca";
  rig.e.edit().modules.push_back(extra);
  rig.e.commit();
  rig.run(0.01f);
  CHECK(rig.e.seqCursor(0, int(seq::Lane::Gate)) >= before);
}
