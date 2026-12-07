// The default preset list's own sets and its finishing pass.
//
// Mono Leads: classic subtractive solo voices. Three band-limited oscillators
// (B-spline saws and pulses, or the band-limited hard-sync saw) into the
// Desktop Moog ladder at 4x oversampling, legato with a little glide.
// Pressure brings in vibrato and opens the ladder; velocity opens the filter
// envelope and a little of the level.
//
// Keys & Poly: playable, dry keyboard and poly-synth sounds with no reverb or
// delay. Velocity shapes brightness and level; pressure opens the filter.
//
// finishDefaultList() then gives every preset in the default list a key and
// the Launchpad settings that go with it.

#include <cstddef>
#include <string>

#include "core/intonation.h"
#include "host/preset_builder.h"
#include "host/remote_devices.h"

namespace alembic::presetdetail {
namespace {

// Three oscillators of the lead, each one of these.
enum class Osc { Saw, Pulse, Sync };

struct OscSpec {
  Osc kind;
  int oct;
  float semi, fine;
  float pw = 0.5f;  // pulses only
  float level = 0.33f;
};

struct MonoSpec {
  const char* name;
  OscSpec osc[3];
  float cutoff, res, drive;
  float envAmt;              // filter envelope depth, in octaves
  float fd, fs;              // filter envelope decay and sustain
  float attack, release;     // amp envelope
  float glide;
  float pwmRate = 0.f;       // > 0: an LFO sweeps the pulses' width
  float syncSweep = 0.f;     // > 0: the filter envelope sweeps the sync ratio
  float echoMix = 0.1f;
};

Patch monoLead(const MonoSpec& s) {
  B b(s.name, "Mono Leads");
  b.mode(VoiceMode::Legato)
      .glide(s.glide)
      .poly(1)
      .m("note", "io.note")
      .m("mix", "util.mix", {{"a", s.osc[0].level}, {"b", s.osc[1].level}, {"c", s.osc[2].level}})
      .m("fenv", "env.adsr", {{"a", 0.002f}, {"d", s.fd}, {"s", s.fs}, {"r", s.release}, {"velAmt", 0.6f}})
      .m("flt", "filt.moog", {{"cutoff", s.cutoff}, {"res", s.res}, {"cvAmt", s.envAmt}, {"track", 0.5f},
                              {"drive", s.drive}, {"comp", 0.6f}, {"quality", 1.f}})
      .m("env", "env.adsr", {{"a", s.attack}, {"d", 0.5f}, {"s", 0.85f}, {"r", s.release}, {"velAmt", 0.35f}})
      .m("amp", "util.vca")
      // Delayed vibrato for pressure to bring in.
      .m("vib", "mod.lfo", {{"rate", 5.3f}, {"depth", 0.f}})
      .m("voice", "io.voice", {{"level", 0.65f}, {"spread", 0.f}})
      .c("mix.out", "flt.in")
      .c("fenv.env", "flt.cv")
      .c("flt.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      .r("note.press", "vib.depth", 0.004f)
      .r("note.press", "flt.cutoff", 0.15f);
  if (s.pwmRate > 0.f) b.m("pwm", "mod.lfo", {{"rate", s.pwmRate}, {"depth", 0.25f}});
  const char* ids[3] = {"osc1", "osc2", "osc3"};
  const char* mixIns[3] = {"mix.a", "mix.b", "mix.c"};
  for (int i = 0; i < 3; ++i) {
    const OscSpec& o = s.osc[i];
    const std::string id = ids[i];
    if (o.kind == Osc::Sync) {
      b.m(ids[i], "osc.sync", {{"oct", float(o.oct)}, {"semi", o.semi}, {"fine", o.fine}, {"ratio", o.pw}});
      if (s.syncSweep > 0.f) b.r("fenv.env", (id + ".ratio").c_str(), s.syncSweep);
    } else {
      b.m(ids[i], "osc.bspline", {{"wave", o.kind == Osc::Pulse ? 1.f : 0.f}, {"oct", float(o.oct)},
                                  {"semi", o.semi}, {"fine", o.fine}, {"pw", o.pw}});
      if (o.kind == Osc::Pulse && s.pwmRate > 0.f) b.c("pwm.out", (id + ".pwm").c_str());
    }
    b.c("vib.out", (id + ".fm").c_str()).c((id + ".out").c_str(), mixIns[i]);
  }
  if (s.pwmRate > 0.f || s.attack >= 0.025f)
    b.m("echo", "fx.tape", {{"ms", 390.f}, {"wow", 0.19f}, {"fb", 0.23f}, {"mix", s.echoMix}});
  else if (s.syncSweep == 0.f && s.drive < 3.5f)
    b.m("echo", "fx.bbd", {{"ms", 265.f}, {"fb", 0.24f}, {"mix", s.echoMix}});
  else
    b.m("echo", "fx.delay", {{"sync", 0.f}, {"ms", 330.f}, {"ratio", 1.5f}, {"fb", 0.2f}, {"mix", s.echoMix}});
  b.knob(0, "Cutoff", 0.5f, {{"flt.cutoff", 0.3f}})
      .knob(1, "Resonance", 0.5f, {{"flt.res", 0.25f}})
      .knob(2, "Drive", 0.5f, {{"flt.drive", 0.25f}})
      .out("voice", {"echo"}, -3.f);
  return b.done();
}

// Keys keep their close-miked sound, with only a short reverb after the voice.
enum class KeysKind { Brass, Stab, Felt, Tine, Chord, Clav, Organ, SyncKeys };

struct KeysSpec {
  const char* name;
  KeysKind kind;
  float cutoff, res, envAmt;
  float fd, fs;                     // filter envelope
  float a, d, sustain, release;     // amp envelope
  float velFilter, velLevel;        // how much velocity opens the filter envelope and the level
  float level = 0.4f;
};

Patch keys(const KeysSpec& s) {
  B b(s.name, "Keys & Poly");
  b.poly(8)
      .m("note", "io.note")
      .m("mix", "util.mix", {{"a", 0.5f}, {"b", 0.4f}, {"c", 0.3f}})
      .m("fenv", "env.adsr", {{"a", 0.002f}, {"d", s.fd}, {"s", s.fs}, {"r", s.release}, {"velAmt", s.velFilter}})
      .m("flt", "filt.moog", {{"cutoff", s.cutoff}, {"res", s.res}, {"cvAmt", s.envAmt}, {"track", 0.7f},
                              {"drive", 1.1f}, {"comp", 0.5f}, {"quality", 0.f}})
      .m("env", "env.adsr", {{"a", s.a}, {"d", s.d}, {"s", s.sustain}, {"r", s.release}, {"velAmt", s.velLevel}})
      .m("amp", "util.vca")
      .m("voice", "io.voice", {{"level", s.level}, {"spread", 0.35f}})
      .c("mix.out", "flt.in")
      .c("fenv.env", "flt.cv")
      .c("flt.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      .r("note.press", "flt.cutoff", 0.12f);
  switch (s.kind) {
    case KeysKind::Brass:
      b.m("saw1", "osc.bspline", {{"fine", -7.f}})
          .m("saw2", "osc.bspline", {{"fine", 7.f}})
          .m("sub", "osc.bspline", {{"oct", -1.f}, {"wave", 1.f}, {"pw", 0.45f}})
          .c("saw1.out", "mix.a")
          .c("saw2.out", "mix.b")
          .c("sub.out", "mix.c");
      break;
    case KeysKind::Stab:
      b.m("saw1", "osc.bspline", {{"fine", -9.f}})
          .m("saw2", "osc.bspline", {{"fine", 9.f}})
          .m("sub", "osc.bspline", {{"oct", -1.f}})
          .c("saw1.out", "mix.a")
          .c("saw2.out", "mix.b")
          .c("sub.out", "mix.c");
      break;
    case KeysKind::Felt:
      b.m("body", "osc.bspline", {{"wave", 1.f}, {"pw", 0.5f}})
          .m("sine", "osc.basic", {{"oct", 1.f}})
          .m("low", "osc.basic", {{"oct", -1.f}, {"wave", 1.f}})
          .c("body.out", "mix.a")
          .c("sine.out", "mix.b")
          .c("low.out", "mix.c");
      break;
    case KeysKind::Tine:
      // Two-operator FM: a sine an octave up rings the carrier, its depth falling
      // away after the strike. Velocity strikes harder.
      b.m("tine", "osc.basic", {{"oct", 2.f}, {"semi", 0.f}})
          .m("mod", "osc.fbfm", {{"fbk", 0.1f}, {"index", 0.15f}})
          .m("menv", "env.adsr", {{"a", 0.001f}, {"d", 0.7f}, {"s", 0.05f}, {"r", 0.3f}})
          .c("tine.out", "mod.mod")
          .c("mod.out", "mix.a")
          .r("menv.env", "mod.index", 0.25f)
          .r("note.vel", "mod.index", 0.15f);
      break;
    case KeysKind::Chord:
      b.m("saw1", "osc.bspline", {{"fine", -4.f}})
          .m("saw2", "osc.bspline", {{"semi", 12.f}, {"fine", 5.f}})
          .m("sub", "osc.basic", {{"oct", -1.f}})
          .c("saw1.out", "mix.a")
          .c("saw2.out", "mix.b")
          .c("sub.out", "mix.c");
      break;
    case KeysKind::Clav:
      b.m("pulse", "osc.bspline", {{"wave", 1.f}, {"pw", 0.18f}})
          .m("saw", "osc.bspline", {{"oct", 1.f}, {"fine", 3.f}})
          .c("pulse.out", "mix.a")
          .c("saw.out", "mix.b");
      break;
    case KeysKind::Organ:
      // Three drawbars: the fundamental, the octave and the twelfth.
      b.m("bar8", "osc.basic")
          .m("bar4", "osc.basic", {{"oct", 1.f}})
          .m("bar2", "osc.basic", {{"oct", 1.f}, {"semi", 7.f}})
          .c("bar8.out", "mix.a")
          .c("bar4.out", "mix.b")
          .c("bar2.out", "mix.c");
      break;
    case KeysKind::SyncKeys:
      b.m("sync", "osc.sync", {{"ratio", 7.f}})
          .m("saw", "osc.bspline", {{"fine", 6.f}})
          .r("fenv.env", "sync.ratio", 0.01f)
          .c("sync.out", "mix.a")
          .c("saw.out", "mix.b");
      break;
  }
  b.knob(0, "Brightness", 0.5f, {{"flt.cutoff", 0.3f}}).out("voice", {}, -3.f);
  return b.done();
}

void setMember(Json& section, const char* key, Json value) { section.set(key, std::move(value)); }

}  // namespace

bool isPadCategory(const std::string& category) { return category == "Pressure Pads" || category == "Pads"; }
bool isSplitCategory(const std::string& category) { return category == "Dual" || category == "Bare Bones"; }

void addMonoLeadPresets(std::vector<Patch>& v) {
  using O = Osc;
  // name, three oscillators {kind, oct, semi, fine, pw (ratio for sync), level},
  // cutoff, res, drive, filter env octaves, filter decay, filter sustain, attack,
  // release, glide, pwm rate, sync sweep, echo mix
  const MonoSpec specs[] = {
      {"Copper Ladder",
       {{O::Saw, 0, 0, -7}, {O::Saw, 0, 0, 7}, {O::Saw, -1, 0, 0}},
       650, 0.35f, 2.f, 3.5f, 0.35f, 0.3f, 0.003f, 0.25f, 0.05f},
      {"Hollow Reed",
       {{O::Pulse, 0, 0, -4, 0.32f}, {O::Pulse, 0, 0, 4, 0.5f}, {O::Pulse, -1, 0, 0, 0.4f}},
       900, 0.25f, 1.5f, 2.5f, 0.5f, 0.45f, 0.03f, 0.3f, 0.06f},
      {"Fifth Column",
       {{O::Saw, 0, 0, -3}, {O::Saw, 0, 7, 3}, {O::Saw, -1, 0, 0, 0.5f, 0.28f}},
       800, 0.3f, 2.f, 3.f, 0.4f, 0.35f, 0.003f, 0.25f, 0.04f},
      {"Whistle Ladder",
       {{O::Saw, 0, 0, 0}, {O::Pulse, 0, 0, 5, 0.25f}, {O::Saw, 1, 0, -5, 0.5f, 0.2f}},
       1100, 0.85f, 1.4f, 2.5f, 0.5f, 0.4f, 0.01f, 0.3f, 0.07f},
      {"Sync Shriek",
       {{O::Sync, 0, 0, 0, 12.f, 0.45f}, {O::Saw, 0, 0, 6}, {O::Pulse, -1, 0, 0, 0.5f, 0.25f}},
       1600, 0.3f, 2.2f, 2.f, 0.6f, 0.3f, 0.003f, 0.25f, 0.04f, 0.f, 0.01f},
      {"PWM Singer",
       {{O::Pulse, 0, 0, -5, 0.4f}, {O::Pulse, 0, 0, 5, 0.6f}, {O::Saw, -1, 0, 0, 0.5f, 0.22f}},
       950, 0.3f, 1.6f, 2.5f, 0.6f, 0.5f, 0.04f, 0.35f, 0.07f, 0.7f},
      {"Overdrive Solo",
       {{O::Saw, 0, 0, -9}, {O::Saw, 0, 0, 9}, {O::Pulse, -1, 0, 0, 0.35f}},
       700, 0.5f, 5.f, 3.f, 0.4f, 0.4f, 0.003f, 0.2f, 0.04f},
      {"Velvet Solo",
       {{O::Saw, 0, 0, -3}, {O::Pulse, 0, 0, 3, 0.45f}, {O::Saw, -1, 0, 7, 0.5f, 0.3f}},
       600, 0.2f, 1.3f, 2.5f, 0.8f, 0.5f, 0.05f, 0.5f, 0.09f},
  };
  for (const auto& s : specs) v.push_back(monoLead(s));
}

void addKeysPresets(std::vector<Patch>& v) {
  using K = KeysKind;
  // name, kind, cutoff, res, filter env octaves, filter decay, filter sustain,
  // attack, decay, sustain, release, velocity -> filter env, velocity -> level
  const KeysSpec specs[] = {
      {"Poly Brass Bloom", K::Brass, 550, 0.2f, 3.5f, 0.6f, 0.45f, 0.035f, 0.6f, 0.8f, 0.3f, 0.7f, 0.4f},
      {"Poly Stab", K::Stab, 700, 0.25f, 4.f, 0.2f, 0.f, 0.002f, 0.45f, 0.25f, 0.2f, 0.8f, 0.5f, 0.25f},
      {"Felt Keys", K::Felt, 700, 0.1f, 2.5f, 0.9f, 0.1f, 0.002f, 1.6f, 0.f, 0.35f, 0.8f, 0.7f},
      {"Struck Tines", K::Tine, 4000, 0.05f, 1.f, 1.f, 0.4f, 0.001f, 2.5f, 0.f, 0.45f, 0.5f, 0.7f},
      {"Chord Saws", K::Chord, 1400, 0.2f, 2.f, 0.8f, 0.5f, 0.005f, 0.9f, 0.6f, 0.3f, 0.5f, 0.4f},
      {"Pluck Clav", K::Clav, 900, 0.3f, 4.f, 0.12f, 0.f, 0.001f, 0.35f, 0.f, 0.12f, 0.8f, 0.6f},
      {"Three Drawbars", K::Organ, 6000, 0.f, 0.f, 0.1f, 1.f, 0.003f, 0.1f, 1.f, 0.06f, 0.f, 0.f, 0.35f},
      {"Sync Keys", K::SyncKeys, 1800, 0.2f, 2.f, 0.5f, 0.3f, 0.002f, 0.7f, 0.5f, 0.3f, 0.6f, 0.4f},
  };
  for (const auto& s : specs) v.push_back(keys(s));
}

void finishDefaultList(std::vector<Patch>& v) {
  static constexpr int kTonics[4] = {2, 9, 4, 7};  // D, A, E, G
  for (size_t i = 0; i < v.size(); ++i) {
    Patch& p = v[i];
    const bool baroque = p.category == "Moog Baroque";
    p.keyScale = baroque ? intonation::kChromatic : kDefaultScales[i % 3];
    p.keyTonic = baroque ? 0 : kTonics[i % 4];

    const bool dual = isSplitCategory(p.category);
    const bool pad = isPadCategory(p.category);
    Json lp = p.launchpad.isObject() ? p.launchpad : Json::object();
    Json surface = lp["X-SurfaceSettings"].isObject() ? lp["X-SurfaceSettings"] : Json::object();
    Json play = lp[RemoteDevices::kPlay].isObject() ? lp[RemoteDevices::kPlay] : Json::object();
    if (!dual) setMember(surface, "splitMode", "off");
    setMember(play, "channel", 1);
    // The pads (and the pad half of a dual) keep the light-touch velocity they had
    // and wake on the first touch of pressure; everything else uses two-stage
    // velocity with the hard curve.
    setMember(play, "velocityMode", pad || dual ? "peakWindow" : "twoStage");
    setMember(play, "velocityCurve", pad || dual ? "linear" : "hard");
    setMember(play, "pressureMode", "poly");
    setMember(play, "pressureThreshold", pad || dual ? "instant" : "med");
    setMember(play, "pressureSmoothing", "heavy");
    setMember(play, "pressureResponse", "heavy");
    if (dual) {
      // The lead half (needs the Launchpad firmware with per-half settings).
      setMember(play, "upperVelocityMode", "twoStage");
      setMember(play, "upperVelocityCurve", "hard");
      setMember(play, "upperPressureMode", "poly");
      setMember(play, "upperPressureThreshold", "med");
      setMember(play, "upperPressureSmoothing", "heavy");
      setMember(play, "upperPressureResponse", "heavy");
    }
    lp.set("X-SurfaceSettings", std::move(surface));
    lp.set(RemoteDevices::kPlay, std::move(play));
    p.launchpad = std::move(lp);
  }
}

}  // namespace alembic::presetdetail
