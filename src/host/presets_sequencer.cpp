// The Sequencer group: patches that start with their part's step sequencer or
// arpeggiator running. Each routes the Filter lane (through Step Lanes) into
// its filter cutoff, and the modulation lanes into a tone or effect control,
// with lanes of different lengths so the tone drifts against the phrase.
#include "host/preset_builder.h"

namespace alembic::presetdetail {

namespace {

using seq::Lane;

void fill(seq::Settings& s, Lane lane, std::initializer_list<float> steps) {
  auto& l = s.lane(lane);
  int k = 0;
  for (float v : steps) l.v[size_t(k++)] = v;
  l.length = uint8_t(k);
}

// A squelchy bass line: 16 steps of notes against a 7-step filter lane, a
// 5-step resonance lane and an octave lane of 12.
Patch polymeterAcid() {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Sequencer;
  s.keys = seq::Keys::Trigger;  // silent until a key is held; the key sets the root
  s.gate = 0.55f;
  s.swing = 0.12f;
  fill(s, Lane::Gate, {1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1});
  fill(s, Lane::Note, {0, 0, 7, 0, 3, 0, 5, 0, 0, 7, 10, 0, 3, 0, 4, 2});
  fill(s, Lane::Velocity, {1, .5f, .8f, .6f, .5f, .9f, .6f, .5f, 1, .5f, .85f, .6f, .5f, .9f, .5f, .7f});
  fill(s, Lane::Octave, {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, -1});
  fill(s, Lane::Filter, {0.35f, 0.8f, 0.5f, 1.f, 0.2f, 0.65f, 0.45f});
  fill(s, Lane::ModA, {0.1f, 0.5f, 0.9f, 0.3f, 0.7f});
  B b("Polymeter Acid", "Sequencer");
  b.poly(2)
      .tempo(124)
      .m("note", "io.note")
      .m("lanes", "seq.lanes")
      .m("saw", "osc.bspline", {{"oct", -1.f}})
      .m("fenv", "env.adsr", {{"a", 0.001f}, {"d", 0.18f}, {"s", 0.05f}, {"r", 0.1f}, {"velAmt", 0.7f}})
      .m("flt", "filt.moog", {{"cutoff", 380.f}, {"res", 0.7f}, {"cvAmt", 4.f}, {"track", 0.4f}, {"drive", 2.2f},
                              {"comp", 0.6f}})
      .m("env", "env.adsr", {{"a", 0.002f}, {"d", 0.3f}, {"s", 0.6f}, {"r", 0.08f}, {"velAmt", 0.6f}})
      .m("amp", "util.vca")
      .m("voice", "io.voice", {{"level", 0.8f}, {"spread", 0.f}})
      .m("echo", "fx.delay", {{"sync", 0.f}, {"ms", 360.f}, {"ratio", 1.5f}, {"fb", 0.35f}, {"mix", 0.18f}})
      .c("saw.out", "flt.in")
      .c("fenv.env", "flt.cv")
      .c("flt.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      .r("lanes.filter", "flt.cutoff", 0.3f)
      .r("lanes.moda", "flt.res", 0.2f)
      .knob(0, "Cutoff", 0.5f, {{"flt.cutoff", 0.4f}})
      .knob(1, "Resonance", 0.5f, {{"flt.res", 0.25f}})
      .out("voice", {"echo"}, -3.f);
  b.sequencer("note", s);
  return b.done();
}

// Hold a chord: it climbs and falls over two octaves on a 5-in-8 rhythm, the
// filter lane loops every 7 and Mod A (6 steps) opens the echo.
Patch arpCascade() {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  s.gate = 0.45f;
  s.arp.pattern = arp::Pattern::UpDown;
  s.arp.octaves = 2;
  s.arp.hits = 5;
  s.arp.length = 8;
  s.arp.accent = 0.35f;
  s.arp.ratchet = 2;
  s.arp.ratchetChance = 0.2f;
  fill(s, Lane::Velocity, {1, .8f, .9f, .75f});
  fill(s, Lane::Filter, {0.4f, 0.6f, 0.9f, 0.5f, 0.3f, 0.75f, 0.55f});
  fill(s, Lane::ModA, {0, 0.2f, 0.5f, 0.9f, 0.5f, 0.2f});
  B b("Arp Cascade", "Sequencer");
  b.poly(6)
      .tempo(118)
      .m("note", "io.note")
      .m("lanes", "seq.lanes")
      .m("fx", "seq.lanes", {}, true)
      .m("saw1", "osc.bspline", {{"fine", -7.f}})
      .m("saw2", "osc.bspline", {{"fine", 7.f}})
      .m("mix", "util.mix", {{"a", 0.5f}, {"b", 0.5f}})
      .m("fenv", "env.adsr", {{"a", 0.001f}, {"d", 0.25f}, {"s", 0.1f}, {"r", 0.2f}, {"velAmt", 0.8f}})
      .m("flt", "filt.moog", {{"cutoff", 900.f}, {"res", 0.45f}, {"cvAmt", 3.f}, {"track", 0.6f}, {"drive", 1.2f},
                              {"comp", 0.5f}})
      .m("env", "env.adsr", {{"a", 0.002f}, {"d", 0.35f}, {"s", 0.3f}, {"r", 0.25f}, {"velAmt", 0.8f}})
      .m("amp", "util.vca")
      .m("voice", "io.voice", {{"level", 0.65f}, {"spread", 0.5f}})
      .m("echo", "fx.delay", {{"sync", 0.f}, {"ms", 380.f}, {"ratio", 1.5f}, {"fb", 0.45f}, {"mix", 0.15f}})
      .c("saw1.out", "mix.a")
      .c("saw2.out", "mix.b")
      .c("mix.out", "flt.in")
      .c("fenv.env", "flt.cv")
      .c("flt.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      .r("lanes.filter", "flt.cutoff", 0.25f)
      .r("fx.moda", "echo.mix", 0.3f)
      .knob(0, "Cutoff", 0.5f, {{"flt.cutoff", 0.35f}})
      .knob(1, "Echo", 0.5f, {{"echo.fb", 0.3f}})
      .out("voice", {"echo"}, -3.f);
  b.sequencer("note", s);
  return b.done();
}

// Converging glass plucks: a 7-in-12 rhythm that sometimes skips a hit and
// sometimes rolls, with the filter lane and Mod B (resonance) out of step.
Patch euclidGlass() {
  seq::Settings s = seq::neutral();
  s.mode = seq::Mode::Arpeggiator;
  s.rate = seq::Rate::SixteenthTriplet;
  s.gate = 0.35f;
  s.arp.pattern = arp::Pattern::Converge;
  s.arp.octaves = 3;
  s.arp.hits = 7;
  s.arp.length = 12;
  s.arp.chance = 0.85f;
  s.arp.ratchet = 3;
  s.arp.ratchetChance = 0.15f;
  s.arp.accent = 0.25f;
  fill(s, Lane::Velocity, {1, .7f, .85f});
  fill(s, Lane::Octave, {0, 0, 0, 0, 0, 0, 0, 1, 0});
  fill(s, Lane::Filter, {0.3f, 0.7f, 0.5f, 0.95f, 0.4f});
  fill(s, Lane::ModB, {0.2f, 0.6f, 0.9f, 0.4f, 0.1f, 0.5f, 0.8f, 0.3f, 0.6f, 0.0f, 0.7f});
  B b("Euclid Glass", "Sequencer");
  b.poly(8)
      .tempo(96)
      .m("note", "io.note")
      .m("lanes", "seq.lanes")
      .m("tri", "osc.basic", {{"wave", 1.f}})
      .m("sq", "osc.basic", {{"oct", 1.f}, {"wave", 3.f}, {"pw", 0.3f}})
      .m("mix", "util.mix", {{"a", 0.7f}, {"b", 0.3f}})
      .m("fenv", "env.adsr", {{"a", 0.001f}, {"d", 0.12f}, {"s", 0.f}, {"r", 0.3f}, {"velAmt", 0.9f}})
      .m("flt", "filt.moog", {{"cutoff", 1400.f}, {"res", 0.35f}, {"cvAmt", 3.5f}, {"track", 0.8f}, {"drive", 1.f},
                              {"comp", 0.5f}})
      .m("env", "env.adsr", {{"a", 0.001f}, {"d", 0.5f}, {"s", 0.f}, {"r", 0.5f}, {"velAmt", 0.9f}})
      .m("amp", "util.vca")
      .m("voice", "io.voice", {{"level", 0.7f}, {"spread", 0.6f}})
      .m("echo", "fx.delay", {{"sync", 0.f}, {"ms", 470.f}, {"ratio", 1.33f}, {"fb", 0.5f}, {"mix", 0.25f}})
      .c("tri.out", "mix.a")
      .c("sq.out", "mix.b")
      .c("mix.out", "flt.in")
      .c("fenv.env", "flt.cv")
      .c("flt.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      .r("lanes.filter", "flt.cutoff", 0.3f)
      .r("lanes.modb", "flt.res", 0.3f)
      .knob(0, "Cutoff", 0.5f, {{"flt.cutoff", 0.35f}})
      .knob(1, "Echo", 0.5f, {{"echo.mix", 0.3f}})
      .out("voice", {"echo"}, -3.f);
  b.sequencer("note", s);
  return b.done();
}

}  // namespace

void addSequencerPresets(std::vector<Patch>& v) {
  v.push_back(polymeterAcid());
  v.push_back(arpCascade());
  v.push_back(euclidGlass());
}

}  // namespace alembic::presetdetail
