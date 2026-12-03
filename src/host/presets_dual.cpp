// Dual presets: a pressure pad and a plucked lead on two sides of a split
// Launchpad. The pad plays on MIDI channel 1 (the lower half) and stays silent
// until a note's pressure passes a quarter, then blooms into a wide space. The
// lead plays on channel 2 (the upper half): a rich Karplus string through the
// Moog ladder, and each preset makes velocity matter in its own way (pick
// hardness, pick position, sympathetic strings, body, stiffness, an octave
// string, drive or the pluck's length, with a second target per preset).
// Pressure keeps the string ringing and opens it. Neither side uses a noise
// oscillator. Each preset carries the Launchpad settings for both halves, which
// Alembic sends to a linked Launchpad when the preset loads (the pressure and
// velocity settings themselves come from finishDefaultList()).

#include "host/preset_builder.h"

#include <algorithm>

#include "core/patch_layout.h"

namespace alembic::presetdetail {
namespace {

enum class PadKind { Glass, Choir, Strings, Metal, Ice, Ember, Morph, Mirror };

struct PadSpec {
  PadKind kind;
  float attack, release;
  float cutoff, res;  // the pad's Moog ladder; pressure opens it from here
  float color;        // each kind's main timbre control, 0..1
  float delayMs, verbDecay, verbMix;
  float level = 0.6f;
};

// The lead's string, and the way velocity shapes it first.
enum class LeadKind {
  Course,  // two-string course plus a quiet octave string; velocity hardens the pick
  Bridge,  // two-string course over a low string; velocity moves the pick toward the bridge
  Sitar,   // plucked string with sympathetic strings;       velocity wakes the sympathetics
  Koto,    // plucked string in a wooden body;         velocity drives the body
  Wire,    // stiff piano-wire course; velocity adds stiffness, a bell-like bite
  Twin,    // two Karplus strings an interval apart; velocity brings in the upper one
  Drive,   // course into a waveshaper; velocity pushes the drive
  Harp,    // plucked string with a soft pick; velocity opens the pluck, brighter
};
// A second velocity target, different for each preset of a kind.
enum class VelTwist {
  Cutoff,     // the Moog ladder opens
  Resonance,  // the ladder's resonance rises
  Heat,       // the ladder's drive rises
  Sustain,    // the string rings longer
  Shine,      // the string's loop stays brighter
};

struct LeadSpec {
  LeadKind kind;
  VelTwist twist;
  int voices;  // 1 plays mono (each note plucks again)
  float cutoff, res, drive;
  float ring;   // how long a plucked note rings, in seconds
  float color;  // each kind's main timbre control, 0..1
  float delayMs, delayMix;
  float level = 1.6f;
};

// The Launchpad settings every dual preset starts with: split across the X
// axis, the lower half on channel 1 with instant poly aftertouch for the pad,
// the upper half on channel 2 for the lead. finishDefaultList() adds the
// velocity and pressure settings for both halves.
Json dualLaunchpad() {
  Json surface = Json::object();
  surface.set("splitMode", "x");
  surface.set("upperChannel", 2);
  Json play = Json::object();
  play.set("channel", 1);
  Json j = Json::object();
  j.set("X-SurfaceSettings", std::move(surface));
  j.set("X-PlayOptions", std::move(play));
  return j;
}

Patch padSide(const std::string& name, const PadSpec& s) {
  auto b = pressurePad(name.c_str(), "tone.out", s.attack, s.release, s.level, 0.5f, true);
  b.m("tone", "filt.moog", {{"cutoff", s.cutoff}, {"res", s.res}, {"cvAmt", 3.f}, {"track", 0.5f},
                            {"drive", 1.2f}, {"comp", 0.5f}, {"quality", 0.f}})
      .m("src", "util.mix", {{"a", 0.7f}, {"b", 0.25f}, {"c", 0.2f}})
      .c("src.out", "tone.in")
      .c("pressure.out", "tone.cv");
  switch (s.kind) {
    case PadKind::Glass:
      b.m("prism", "osc.prism", {{"focus", 0.08f}, {"spread", 0.3f + 0.3f * s.color}})
          .m("glass", "osc.dsf", {{"oct", 1.f}, {"fine", 6.f}, {"ratio", 1.2f + s.color}, {"bright", 0.25f}})
          .m("drift", "mod.randcubic", {{"rate", 0.4f}, {"depth", 0.004f}})
          .c("drift.out", "glass.fm")
          .c("prism.out", "src.a")
          .c("glass.out", "src.b")
          .r("pressure.out", "prism.focus", 0.5f)
          .r("pressure.out", "glass.bright", 0.35f);
      break;
    case PadKind::Choir:
      b.m("alto", "osc.formant", {{"formant", 300.f + 200.f * s.color}, {"decay", 0.9978f}, {"fine", -6.f}})
          .m("soprano", "osc.formant", {{"formant", 1100.f + 500.f * s.color}, {"decay", 0.9972f}, {"fine", 6.f}})
          .m("chest", "osc.basic", {{"wave", 1.f}})
          .m("breath", "mod.randcubic", {{"rate", 0.55f}, {"depth", 0.008f}})
          .c("breath.out", "alto.fm")
          .c("pressure.out", "alto.fcv")
          .c("alto.out", "src.a")
          .c("soprano.out", "src.b")
          .c("chest.out", "src.c");
      break;
    case PadKind::Strings:
      b.m("low", "osc.bspline", {{"fine", -5.f - 5.f * s.color}})
          .m("high", "osc.bspline", {{"fine", 5.f + 5.f * s.color}})
          .m("strings", "util.mix", {{"a", 0.18f}, {"b", 0.18f}})
          .m("pulse", "osc.bspline", {{"wave", 1.f}, {"oct", -1.f}, {"pw", 0.42f}})
          .m("sweep", "mod.lfo", {{"rate", 0.17f}, {"depth", 0.22f}, {"spread", 1.f}})
          .c("sweep.out", "pulse.pwm")
          .c("low.out", "strings.a")
          .c("high.out", "strings.b")
          .c("strings.out", "src.a")
          .c("pulse.out", "src.b")
          .r("pressure.out", "high.fine", 0.04f);
      break;
    case PadKind::Metal:
      // A thin band-limited pulse two octaves up rings the coupled modes (no noise).
      b.m("rain", "osc.bspline", {{"wave", 1.f}, {"oct", 2.f}, {"pw", 0.08f + 0.1f * s.color}})
          .m("rainLevel", "util.vca", {{"level", 0.15f}})
          .m("braid", "phys.braid", {{"ratio", 2.2f + s.color}, {"t60", 1.1f}, {"couple", 0.018f}, {"level", 1.f},
                                     {"strike", 0.f}})
          .m("pitch", "osc.basic")
          .c("rain.out", "rainLevel.in")
          .c("rainLevel.out", "braid.in")
          .c("braid.out", "src.a")
          .c("pitch.out", "src.b")
          .r("pressure.out", "braid.couple", 0.22f)
          .r("pressure.out", "braid.t60", 0.15f);
      break;
    case PadKind::Ice:
      b.m("modulator", "osc.basic", {{"oct", 1.f}, {"semi", 7.f}, {"fine", -8.f}})
          .m("carrier", "osc.tzfm", {{"index", 0.1f + 0.15f * s.color}})
          .m("octave", "osc.basic", {{"oct", 1.f}})
          .m("shift", "shape.shift", {{"hz", -2.5f}, {"mix", 1.f}})
          .c("modulator.out", "carrier.tzfm")
          .c("octave.out", "shift.in")
          .c("carrier.out", "src.a")
          .c("shift.out", "src.b")
          .r("pressure.out", "carrier.index", 0.22f);
      break;
    case PadKind::Ember:
      b.m("ember", "osc.chaos", {{"chaos", 0.15f + 0.15f * s.color}})
          .m("air", "osc.basic", {{"oct", 1.f}, {"fine", 3.f}})
          .m("root", "osc.basic")
          .c("ember.out", "src.a")
          .c("air.out", "src.b")
          .c("root.out", "src.c")
          .r("pressure.out", "ember.chaos", 0.25f);
      break;
    case PadKind::Morph:
      b.m("morph", "osc.morph", {{"skew", -0.4f + 0.8f * s.color}, {"drive", 1.2f}})
          .m("lean", "mod.lfo", {{"rate", 0.11f}, {"depth", 0.3f}, {"spread", 1.f}})
          .m("sub", "osc.basic", {{"oct", -1.f}})
          .c("lean.out", "morph.skew")
          .c("morph.out", "src.a")
          .c("sub.out", "src.b")
          .r("pressure.out", "morph.drive", 0.25f);
      break;
    case PadKind::Mirror:
      b.m("mirror", "osc.revsync", {{"ratio", 1.5f + s.color}})
          .m("tide", "mod.lfo", {{"rate", 0.09f}, {"depth", 0.25f}, {"spread", 1.f}})
          .m("fifth", "osc.basic", {{"semi", 7.f}, {"fine", 4.f}, {"wave", 1.f}})
          .c("tide.out", "mirror.ratio")
          .c("mirror.out", "src.a")
          .c("fifth.out", "src.b")
          .r("pressure.out", "mirror.ratio", 0.12f);
      break;
  }
  // The strongest held note blooms the shared space: wetter, longer echoes and more reverb.
  // Both stay a little drier than they first were.
  b.m("delay", "fx.delay", {{"sync", 0.f}, {"ms", s.delayMs}, {"ratio", 1.5f}, {"fb", 0.2f}, {"mix", 0.12f}})
      .m("verb", "fx.dark", {{"decay", s.verbDecay * 0.8f}, {"damp", 5200.f}, {"lowcut", 160.f},
                             {"mix", s.verbMix * 0.75f},
                             {"width", 1.35f}})
      .m("held", "io.lastnote", {}, true)
      .m("bloomPress", "util.cv", {{"scale", kPadScale}, {"offset", kPadOffset}, {"mode", 2.f}}, true)
      .m("bloom", "util.slew", {{"time", 0.4f}, {"mode", 1.f}}, true)
      .c("held.press", "bloomPress.in")
      .c("bloomPress.out", "bloom.in")
      .r("bloom.out", "delay.fb", 0.15f)
      .r("bloom.out", "delay.mix", 0.15f)
      .r("bloom.out", "verb.mix", 0.2f)
      .knob(0, "Pad Tone", 0.5f, {{"tone.cutoff", 0.3f}})
      .knob(1, "Pad Space", 0.5f, {{"verb.decay", 0.25f}})
      .out("voice", {"delay", "verb"}, -2.f);
  return b.done();
}

Patch leadSide(const std::string& name, const LeadSpec& s) {
  B b(name.c_str(), "Dual");
  // Mono, not legato: a string only plucks on a new gate.
  if (s.voices == 1) b.mode(VoiceMode::Mono);
  // The second string's level: full for the courses, nearly silent for the twin
  // until velocity brings it in.
  const float second = s.kind == LeadKind::Course || s.kind == LeadKind::Bridge ? 1.f
                       : s.kind == LeadKind::Twin                               ? 0.05f
                                                                                : 0.f;
  b.poly(s.voices)
      .m("note", "io.note")
      .m("src", "util.mix", {{"a", 1.f}, {"b", second}, {"c", 0.f}})
      .m("fenv", "env.adsr", {{"a", 0.001f}, {"d", 0.25f + 0.2f * s.color}, {"s", 0.15f}, {"r", 0.3f},
                              {"velAmt", 0.f}})
      .m("flt", "filt.moog", {{"cutoff", s.cutoff}, {"res", s.res}, {"cvAmt", 2.5f}, {"track", 0.6f},
                              {"drive", s.drive}, {"comp", 0.5f}, {"quality", 0.f}})
      .m("voice", "io.voice", {{"level", s.level}, {"spread", 0.2f}})
      .c("src.out", "flt.in")
      .c("fenv.env", "flt.cv")
      .c("flt.out", "voice.in")
      // Pressure holds the string open: a longer ring (set below) and a brighter ladder.
      .r("note.press", "flt.cutoff", 0.12f);
  // Each kind names the parameter that sets how long its string rings, so pressure
  // and the Sustain twist can lengthen it while the note sounds.
  const char* sustain = "str.t60";
  float sustainPress = 0.18f, sustainVel = 0.12f;
  const char* shine = "str.bright";
  const float ksDecay = std::clamp(1.f - 6.9f / (s.ring * 220.f), 0.9f, 0.9995f);  // ring time at A3
  switch (s.kind) {
    case LeadKind::Course:
      b.m("str", "phys.string", {{"t60", s.ring}, {"bright", 0.4f + 0.2f * s.color}, {"pick", 0.16f},
                                 {"hard", 0.1f}, {"stiff", 0.05f}, {"detune", 4.f + 6.f * s.color}, {"level", 1.f},
                                 {"mute", 0.5f}})
          .m("oct", "phys.ks", {{"decay", ksDecay}, {"tune", 12.f}, {"level", 0.25f}, {"mute", 0.5f}})
          .c("str.out", "src.a")
          .c("oct.out", "src.b")
          .r("note.vel", "str.hard", 0.8f);
      break;
    case LeadKind::Bridge:
      b.m("str", "phys.string", {{"t60", s.ring}, {"bright", 0.5f}, {"pick", 0.42f}, {"hard", 0.45f},
                                 {"stiff", 0.08f}, {"detune", 3.f + 5.f * s.color}, {"level", 1.f}, {"mute", 0.5f}})
          .m("low", "phys.ks", {{"decay", ksDecay}, {"tune", -12.f}, {"level", 0.35f}, {"mute", 0.5f}})
          .c("str.out", "src.a")
          .c("low.out", "src.b")
          .r("note.vel", "str.pick", -0.6f);
      break;
    case LeadKind::Sitar:
      b.m("str", "phys.eks", {{"decay", ksDecay}, {"bright", 0.55f}, {"pick", 0.12f}, {"excite", 1.f},
                              {"tone", 0.55f}, {"symDetune", 0.25f + 0.4f * s.color}, {"symLevel", 0.05f},
                              {"bodyHz", 260.f}, {"body", 0.2f}, {"level", 1.f}, {"mute", 0.5f}})
          .c("str.out", "src.a")
          .r("note.vel", "str.symLevel", 0.65f);
      sustain = "str.decay";
      sustainPress = 0.03f;
      sustainVel = 0.02f;
      break;
    case LeadKind::Koto:
      b.m("str", "phys.eks", {{"decay", ksDecay}, {"bright", 0.45f}, {"pick", 0.22f}, {"excite", 1.f},
                              {"tone", 0.6f}, {"symDetune", 0.1f}, {"symLevel", 0.08f},
                              {"bodyHz", 160.f + 220.f * s.color}, {"body", 0.1f}, {"level", 1.f}, {"mute", 0.5f}})
          .c("str.out", "src.a")
          .r("note.vel", "str.body", 0.7f);
      sustain = "str.decay";
      sustainPress = 0.03f;
      sustainVel = 0.02f;
      break;
    case LeadKind::Wire:
      b.m("str", "phys.string", {{"t60", s.ring}, {"bright", 0.55f}, {"pick", 0.12f}, {"hard", 0.65f},
                                 {"stiff", 0.02f}, {"detune", 2.f + 4.f * s.color}, {"level", 1.f}, {"mute", 0.5f}})
          .c("str.out", "src.a")
          .r("note.vel", "str.stiff", 0.55f);
      break;
    case LeadKind::Twin:
      // The upper string sits an octave up, or a fifth above that on the brighter presets.
      b.m("str", "phys.ks", {{"decay", ksDecay}, {"level", 0.8f}, {"mute", 0.5f}})
          .m("upper", "phys.ks", {{"decay", ksDecay}, {"tune", s.color > 0.5f ? 19.f : 12.f}, {"level", 0.8f},
                                  {"mute", 0.5f}})
          .c("str.out", "src.a")
          .c("upper.out", "src.b")
          .r("note.vel", "src.b", 0.4f);
      sustain = "str.decay";
      sustainPress = 0.03f;
      sustainVel = 0.02f;
      shine = nullptr;
      break;
    case LeadKind::Drive:
      b.m("str", "phys.string", {{"t60", s.ring}, {"bright", 0.5f}, {"pick", 0.2f}, {"hard", 0.5f},
                                 {"stiff", 0.06f}, {"detune", 5.f + 5.f * s.color}, {"level", 1.f}, {"mute", 0.5f}})
          .m("hot", "shape.drive", {{"drive", 1.2f + 1.5f * s.color}, {"gain", 0.55f}})
          .c("str.out", "hot.in")
          .c("hot.out", "src.a")
          .r("note.vel", "hot.drive", 0.35f);
      break;
    case LeadKind::Harp:
      b.m("str", "phys.eks", {{"decay", ksDecay}, {"bright", 0.5f}, {"pick", 0.3f}, {"excite", 1.f},
                              {"tone", 0.15f}, {"symDetune", 0.15f}, {"symLevel", 0.06f}, {"bodyHz", 140.f},
                              {"body", 0.25f}, {"level", 1.f}, {"mute", 0.5f}})
          .c("str.out", "src.a")
          .r("note.vel", "str.tone", 0.7f);
      sustain = "str.decay";
      sustainPress = 0.03f;
      sustainVel = 0.02f;
      break;
  }
  b.r("note.press", sustain, sustainPress);
  if (shine) b.r("note.press", shine, 0.15f);
  switch (s.twist) {
    case VelTwist::Cutoff: b.r("note.vel", "flt.cutoff", 0.15f); break;
    case VelTwist::Resonance: b.r("note.vel", "flt.res", 0.25f); break;
    case VelTwist::Heat: b.r("note.vel", "flt.drive", 0.2f); break;
    case VelTwist::Sustain: b.r("note.vel", sustain, sustainVel); break;
    case VelTwist::Shine: b.r("note.vel", shine ? shine : "flt.cutoff", 0.3f); break;
  }
  b.m("echo", "fx.delay", {{"sync", 0.f}, {"ms", s.delayMs}, {"ratio", 1.5f}, {"fb", 0.22f}, {"mix", s.delayMix * 0.7f}})
      .knob(0, "Lead Cutoff", 0.5f, {{"flt.cutoff", 0.3f}})
      .knob(1, "Lead Ring", 0.5f, {{sustain, sustainPress}})
      .out("voice", {"echo"}, -2.f);
  return b.done();
}

void addDual(std::vector<Patch>& bank, const char* name, const PadSpec& padSpec, const LeadSpec& leadSpec,
             float padDb, float leadDb) {
  const auto problem = [&](const std::string& text) {
    problemLog().push_back(std::string(name) + ": " + text);
  };
  Patch p = padSide(std::string(name) + " Pad", padSpec);
  const auto merged = p.addPreset(leadSide(std::string(name) + " Lead", leadSpec));
  if (!merged.ok) {
    problem(merged.error);
    return;
  }
  for (const auto& issue : merged.problems) problem(issue);
  auto* final = p.finalOutput();
  if (!final || p.noteIns().size() != 2) {
    problem("expected two Note Ins and a Final Output");
    return;
  }
  p.name = name;
  p.category = "Dual";
  p.launchpad = dualLaunchpad();
  struct Side {
    const char* role;
    int voices;
    VoiceMode mode;
    float db, pan;
  };
  const Side sides[] = {
      {"pad", 8, VoiceMode::Poly, padDb, -0.1f},
      {"lead", leadSpec.voices, leadSpec.voices == 1 ? VoiceMode::Mono : VoiceMode::Poly, leadDb, 0.1f},
  };
  for (size_t i = 0; i < 2; ++i) {
    const Side& side = sides[i];
    renameModule(p, p.noteIns()[i], side.role);
    auto& note = *p.find(side.role);
    note.params["channel"] = float(i + 1);
    note.params["voices"] = float(side.voices);
    note.params["mode"] = float(int(side.mode) + 1);
    const auto* out = partModule(p, "io.out", side.role);
    if (!out || p.finalChannelOf(out->id) < 0) {
      problem(std::string("no mixer channel for ") + side.role);
      return;
    }
    const auto channel = std::to_string(p.finalChannelOf(out->id) + 1);
    renameModule(p, out->id, std::string(side.role) + "_out");
    final->params["lvl" + channel] = side.db;
    final->params["pan" + channel] = side.pan;
  }
  for (const auto& m : p.modules)
    if (&m != final) final->x = std::max(final->x, m.x + patchCardWidth(*findModule(m.type)) + 60.f);
  for (const auto& issue : p.sanitize()) problem(issue);
  p.enableConnectedAmounts();
  bank.push_back(std::move(p));
}

}  // namespace

void addDualPresets(std::vector<Patch>& v) {
  using P = PadKind;
  using L = LeadKind;
  using T = VelTwist;
  // name, pad {kind, attack, release, cutoff, res, color, delay ms, verb decay, verb mix},
  // lead {kind, velocity twist, voices, cutoff, res, drive, ring seconds, color, delay ms, delay mix},
  // pad dB, lead dB. The levels are set from measurements so a medium-velocity
  // lead note stays above the pad held at four notes and full pressure. Every lead pairs its kind with a different twist, so no two
  // presets answer velocity the same way.
  addDual(v, "Northern Arc", {P::Glass, 0.25f, 1.2f, 900, 0.2f, 0.4f, 340, 8.5f, 0.4f},
          {L::Course, T::Cutoff, 6, 2200, 0.2f, 1.3f, 3.f, 0.4f, 375, 0.18f}, -10.2f, 8.2f);
  addDual(v, "Halo Runner", {P::Choir, 0.45f, 1.6f, 1400, 0.15f, 0.3f, 510, 10, 0.44f},
          {L::Bridge, T::Resonance, 1, 1800, 0.3f, 1.2f, 2.5f, 0.3f, 330, 0.16f}, -13.4f, 4.8f);
  addDual(v, "Quartz Comet", {P::Ice, 0.3f, 1.4f, 1800, 0.25f, 0.5f, 600, 12, 0.46f},
          {L::Sitar, T::Heat, 6, 2600, 0.15f, 1.3f, 3.5f, 0.5f, 290, 0.2f}, -13.0f, 11.6f);
  addDual(v, "Saffron Drift", {P::Strings, 0.35f, 1.0f, 700, 0.3f, 0.5f, 280, 6, 0.36f},
          {L::Koto, T::Sustain, 6, 2400, 0.2f, 1.2f, 2.f, 0.4f, 410, 0.15f}, -6.3f, 12.0f);
  addDual(v, "Ion Cathedral", {P::Metal, 0.18f, 0.9f, 2200, 0.2f, 0.4f, 440, 9, 0.44f},
          {L::Wire, T::Shine, 6, 3000, 0.15f, 1.1f, 3.5f, 0.5f, 360, 0.18f}, -7.7f, 2.8f);
  addDual(v, "Moth and Lantern", {P::Ember, 0.55f, 1.5f, 1100, 0.25f, 0.4f, 380, 7.5f, 0.4f},
          {L::Twin, T::Cutoff, 6, 2000, 0.25f, 1.3f, 2.5f, 0.3f, 300, 0.16f}, -11.5f, 1.0f);
  addDual(v, "Tidal Signal", {P::Morph, 0.4f, 1.3f, 900, 0.3f, 0.6f, 520, 9, 0.42f},
          {L::Drive, T::Resonance, 6, 1600, 0.3f, 1.4f, 3.f, 0.5f, 350, 0.18f}, -13.4f, 3.0f);
  addDual(v, "Cinder Bloom", {P::Mirror, 0.3f, 1.2f, 1300, 0.2f, 0.4f, 470, 8, 0.42f},
          {L::Harp, T::Shine, 1, 2800, 0.15f, 1.2f, 3.f, 0.4f, 315, 0.15f}, -13.4f, 9.9f);
  addDual(v, "Polar Relay", {P::Glass, 0.3f, 1.6f, 1600, 0.15f, 0.8f, 620, 11, 0.46f},
          {L::Course, T::Sustain, 6, 2600, 0.15f, 1.2f, 2.5f, 0.8f, 270, 0.2f}, -10.6f, 6.8f);
  addDual(v, "Silver Monsoon", {P::Metal, 0.2f, 1.1f, 1500, 0.25f, 0.8f, 360, 7, 0.4f},
          {L::Wire, T::Heat, 1, 2400, 0.2f, 1.3f, 4.f, 0.8f, 400, 0.16f}, -7.1f, 8.7f);
  addDual(v, "Lumen Chase", {P::Strings, 0.3f, 1.2f, 1000, 0.25f, 0.2f, 420, 8, 0.4f},
          {L::Bridge, T::Shine, 1, 2000, 0.25f, 1.2f, 2.f, 0.7f, 250, 0.2f}, -7.3f, 1.8f);
  addDual(v, "Basalt Choir", {P::Choir, 0.6f, 1.8f, 1000, 0.2f, 0.7f, 560, 11, 0.46f},
          {L::Drive, T::Sustain, 6, 1500, 0.25f, 1.5f, 3.5f, 0.3f, 345, 0.14f}, -13.7f, 3.0f);
  addDual(v, "Orbit Whistle", {P::Ice, 0.35f, 1.7f, 2400, 0.2f, 0.2f, 700, 13, 0.48f},
          {L::Twin, T::Resonance, 1, 2600, 0.2f, 1.2f, 3.f, 0.8f, 380, 0.18f}, -13.1f, 1.4f);
  addDual(v, "Cobalt Nocturne", {P::Morph, 0.5f, 1.6f, 700, 0.35f, 0.2f, 480, 10, 0.44f},
          {L::Koto, T::Resonance, 1, 2200, 0.25f, 1.2f, 2.5f, 0.7f, 430, 0.16f}, -14.2f, 12.0f);
  addDual(v, "Mirage Engine", {P::Mirror, 0.25f, 1.0f, 1700, 0.25f, 0.8f, 330, 7, 0.38f},
          {L::Sitar, T::Cutoff, 1, 2000, 0.2f, 1.3f, 3.f, 0.2f, 300, 0.17f}, -13.6f, 12.0f);
  addDual(v, "Glacier Wire", {P::Ice, 0.25f, 1.3f, 2000, 0.3f, 0.8f, 560, 10, 0.44f},
          {L::Harp, T::Sustain, 6, 3200, 0.1f, 1.1f, 2.5f, 0.2f, 320, 0.18f}, -12.1f, 12.0f);
  addDual(v, "Static Garden", {P::Ember, 0.45f, 1.3f, 1400, 0.2f, 0.8f, 410, 8.5f, 0.42f},
          {L::Course, T::Heat, 6, 2000, 0.2f, 1.3f, 3.f, 0.9f, 290, 0.17f}, -12.0f, 7.4f);
  addDual(v, "Amber Tether", {P::Strings, 0.4f, 1.4f, 800, 0.3f, 0.8f, 500, 9, 0.42f},
          {L::Koto, T::Heat, 1, 1800, 0.2f, 1.3f, 2.f, 0.8f, 360, 0.16f}, -6.5f, 12.0f);
  addDual(v, "Night Ferry", {P::Choir, 0.5f, 1.7f, 1200, 0.2f, 0.5f, 640, 12, 0.46f},
          {L::Drive, T::Shine, 6, 1700, 0.3f, 1.4f, 3.f, 0.8f, 390, 0.16f}, -14.1f, -4.0f);
  addDual(v, "Hollow Sun", {P::Glass, 0.2f, 1.0f, 1200, 0.25f, 0.1f, 300, 7, 0.38f},
          {L::Twin, T::Sustain, 6, 2400, 0.15f, 1.2f, 2.5f, 0.1f, 280, 0.18f}, -11.1f, 0.6f);
  addDual(v, "Fathom Call", {P::Metal, 0.25f, 1.4f, 1100, 0.3f, 0.1f, 590, 12, 0.46f},
          {L::Harp, T::Cutoff, 6, 2600, 0.2f, 1.2f, 3.5f, 0.1f, 410, 0.17f}, -7.4f, 11.9f);
  addDual(v, "Velvet Ignition", {P::Morph, 0.35f, 1.2f, 1100, 0.3f, 0.9f, 400, 8, 0.4f},
          {L::Wire, T::Resonance, 6, 2200, 0.25f, 1.3f, 3.f, 0.9f, 300, 0.15f}, -13.2f, 9.8f);
  addDual(v, "Prism Courier", {P::Mirror, 0.35f, 1.5f, 1500, 0.2f, 0.1f, 540, 10, 0.44f},
          {L::Bridge, T::Cutoff, 6, 2400, 0.2f, 1.2f, 2.5f, 0.1f, 330, 0.18f}, -13.9f, 4.4f);
  addDual(v, "Dusk Cartographer", {P::Ember, 0.6f, 1.8f, 900, 0.3f, 0.1f, 660, 12, 0.48f},
          {L::Sitar, T::Shine, 6, 2200, 0.2f, 1.3f, 3.5f, 0.1f, 440, 0.16f}, -11.8f, 10.2f);
}

}  // namespace alembic::presetdetail
