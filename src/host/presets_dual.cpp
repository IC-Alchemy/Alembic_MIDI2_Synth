// Dual presets: a pressure pad and a velocity lead on two sides of a split
// Launchpad. The pad plays on MIDI channel 1 (the lower half) and stays silent
// until a note's pressure passes a quarter, then blooms into a wide space. The
// lead plays on channel 2 (the upper half): velocity opens its Moog ladder and
// level hard, and pressure adds vibrato and a little brightness. Each preset
// carries the Launchpad settings for both halves, which Alembic sends to a
// linked Launchpad when the preset loads.

#include "host/preset_builder.h"

#include "core/patch_layout.h"

namespace alembic::presetdetail {
namespace {

constexpr float kBloomScale = 4.f / 3.f;
constexpr float kBloomOffset = -1.f / 3.f;

enum class PadKind { Glass, Choir, Strings, Metal, Ice, Ember, Morph, Mirror };

struct PadSpec {
  PadKind kind;
  float attack, release;
  float cutoff, res;  // the pad's Moog ladder; pressure opens it from here
  float color;        // each kind's main timbre control, 0..1
  float delayMs, verbDecay, verbMix;
  float level = 0.6f;
};

enum class LeadKind { Saws, Sync, Pulse, Fm, Hyper, Phase, Square, Drive };

struct LeadSpec {
  LeadKind kind;
  int voices;  // 1 plays legato with glide
  float cutoff, res, cvAmt, drive;
  float filterDecay, filterSustain;
  float ampDecay, ampSustain, release;
  float color;  // each kind's main timbre control, 0..1
  float delayMs, delayMix;
  float level = 0.75f;
};

// The Launchpad settings every dual preset sends: split across the X axis,
// the lower half on channel 1 with instant poly aftertouch for the pad, the
// upper half on channel 2 with standard aftertouch and the hard velocity
// curve for the lead.
Json dualLaunchpad() {
  Json surface = Json::object();
  surface.set("splitMode", "x");
  surface.set("upperChannel", 2);
  Json play = Json::object();
  play.set("channel", 1);
  play.set("velocityMode", "peakWindow");
  play.set("velocityCurve", "linear");
  play.set("pressureMode", "poly");
  play.set("pressureThreshold", "instant");
  play.set("pressureSmoothing", "light");
  play.set("pressureResponse", "linear");
  play.set("upperVelocityMode", "peakWindow");
  play.set("upperVelocityCurve", "hard");
  play.set("upperPressureMode", "poly");
  play.set("upperPressureThreshold", "med");
  play.set("upperPressureSmoothing", "light");
  play.set("upperPressureResponse", "linear");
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
      b.m("strings", "osc.hypersaw", {{"detune", 0.15f + 0.15f * s.color}, {"mix", 0.55f}})
          .m("pulse", "osc.bspline", {{"wave", 1.f}, {"oct", -1.f}, {"pw", 0.42f}})
          .m("sweep", "mod.lfo", {{"rate", 0.17f}, {"depth", 0.22f}, {"spread", 1.f}})
          .c("sweep.out", "pulse.pwm")
          .c("strings.out", "src.a")
          .c("pulse.out", "src.b")
          .r("pressure.out", "strings.detune", 0.2f);
      break;
    case PadKind::Metal:
      b.m("rain", "osc.noise", {{"tone", 2600.f + 2000.f * s.color}, {"level", 0.3f}})
          .m("braid", "phys.braid", {{"ratio", 2.2f + s.color}, {"t60", 1.1f}, {"couple", 0.018f}, {"level", 1.f},
                                     {"strike", 0.f}})
          .m("pitch", "osc.basic")
          .c("rain.dark", "braid.in")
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
          .m("air", "osc.noise", {{"tone", 2400.f}, {"level", 0.5f}})
          .m("root", "osc.basic")
          .c("ember.out", "src.a")
          .c("air.dark", "src.b")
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
  b.m("delay", "fx.delay", {{"sync", 0.f}, {"ms", s.delayMs}, {"ratio", 1.5f}, {"fb", 0.25f}, {"mix", 0.18f}})
      .m("verb", "fx.dark", {{"decay", s.verbDecay}, {"damp", 5200.f}, {"lowcut", 160.f}, {"mix", s.verbMix},
                             {"width", 1.35f}})
      .m("held", "io.lastnote", {}, true)
      .m("bloomPress", "util.cv", {{"scale", kBloomScale}, {"offset", kBloomOffset}, {"mode", 2.f}}, true)
      .m("bloom", "util.slew", {{"time", 0.4f}, {"mode", 1.f}}, true)
      .c("held.press", "bloomPress.in")
      .c("bloomPress.out", "bloom.in")
      .r("bloom.out", "delay.fb", 0.2f)
      .r("bloom.out", "delay.mix", 0.22f)
      .r("bloom.out", "verb.mix", 0.3f)
      .knob(0, "Pad Tone", 0.5f, {{"tone.cutoff", 0.3f}})
      .knob(1, "Pad Space", 0.5f, {{"verb.decay", 0.25f}})
      .out("voice", {"delay", "verb"}, -2.f);
  return b.done();
}

Patch leadSide(const std::string& name, const LeadSpec& s) {
  B b(name.c_str(), "Dual");
  if (s.voices == 1) b.mode(VoiceMode::Legato).glide(0.05f);
  b.poly(s.voices)
      .m("note", "io.note")
      .m("osc", "util.mix", {{"a", 0.55f}, {"b", 0.45f}})
      .m("fenv", "env.adsr", {{"a", 0.002f}, {"d", s.filterDecay}, {"s", s.filterSustain}, {"r", s.release},
                              {"velAmt", 1.f}})
      .m("flt", "filt.moog", {{"cutoff", s.cutoff}, {"res", s.res}, {"cvAmt", s.cvAmt}, {"track", 0.5f},
                              {"drive", s.drive}, {"comp", 0.5f}, {"quality", 0.f}})
      .m("env", "env.adsr", {{"a", 0.002f}, {"d", s.ampDecay}, {"s", s.ampSustain}, {"r", s.release},
                             {"velAmt", 0.9f}})
      .m("amp", "util.vca")
      .m("vib", "mod.lfo", {{"rate", 5.4f}, {"depth", 0.f}})
      .m("voice", "io.voice", {{"level", s.level}, {"spread", 0.2f}})
      .c("fenv.env", "flt.cv")
      .c("flt.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      // Standard aftertouch: pressure brings in vibrato and lifts the cutoff.
      .r("note.press", "vib.depth", 0.02f)
      .r("note.press", "flt.cutoff", 0.1f);
  switch (s.kind) {
    case LeadKind::Saws:
      b.m("saw1", "osc.bspline", {{"fine", -6.f - 6.f * s.color}})
          .m("saw2", "osc.bspline", {{"fine", 6.f + 6.f * s.color}})
          .c("vib.out", "saw1.fm")
          .c("vib.out", "saw2.fm")
          .c("saw1.out", "osc.a")
          .c("saw2.out", "osc.b");
      break;
    case LeadKind::Sync:
      b.m("sync", "osc.sync", {{"ratio", 4.f + 8.f * s.color}})
          .m("sub", "osc.basic", {{"oct", -1.f}, {"wave", 3.f}})
          .c("vib.out", "sync.fm")
          .c("vib.out", "sub.fm")
          .c("fenv.env", "sync.sweep")
          .c("sync.out", "osc.a")
          .c("sub.out", "osc.b");
      break;
    case LeadKind::Pulse:
      b.m("pulse", "osc.bspline", {{"wave", 1.f}, {"pw", 0.3f + 0.15f * s.color}})
          .m("saw", "osc.bspline", {{"fine", 9.f}})
          .m("pwm", "mod.lfo", {{"rate", 0.6f + s.color}, {"depth", 0.2f}})
          .c("pwm.out", "pulse.pwm")
          .c("vib.out", "pulse.fm")
          .c("vib.out", "saw.fm")
          .c("pulse.out", "osc.a")
          .c("saw.out", "osc.b");
      break;
    case LeadKind::Fm:
      b.m("fm", "osc.fbfm", {{"fbk", 0.2f + 0.4f * s.color}, {"index", 0.6f}})
          .m("body", "osc.basic", {{"wave", 2.f}, {"fine", 5.f}})
          .c("vib.out", "fm.fm")
          .c("vib.out", "body.fm")
          .c("fm.out", "osc.a")
          .c("body.out", "osc.b")
          // Velocity adds FM index on top of the filter and level.
          .r("note.vel", "fm.index", 0.3f);
      break;
    case LeadKind::Hyper:
      b.m("hyper", "osc.hypersaw", {{"detune", 0.15f + 0.2f * s.color}, {"mix", 0.7f}})
          .m("sub", "osc.basic", {{"oct", -1.f}})
          .c("vib.out", "hyper.fm")
          .c("vib.out", "sub.fm")
          .c("hyper.out", "osc.a")
          .c("sub.out", "osc.b");
      break;
    case LeadKind::Phase:
      b.m("pd", "osc.pdmorph", {{"shape", 0.15f + 0.2f * s.color}})
          .m("saw", "osc.bspline", {{"oct", -1.f}, {"fine", 4.f}})
          .c("vib.out", "pd.fm")
          .c("vib.out", "saw.fm")
          .c("fenv.env", "pd.shape")
          .c("pd.out", "osc.a")
          .c("saw.out", "osc.b");
      break;
    case LeadKind::Square:
      b.m("square", "osc.basic", {{"wave", 3.f}, {"pw", 0.5f - 0.2f * s.color}})
          .m("sub", "osc.basic", {{"oct", -1.f}})
          .c("vib.out", "square.fm")
          .c("vib.out", "sub.fm")
          .c("square.out", "osc.a")
          .c("sub.out", "osc.b");
      break;
    case LeadKind::Drive:
      b.m("saw1", "osc.bspline", {{"fine", -5.f}})
          .m("saw2", "osc.bspline", {{"oct", -1.f}, {"fine", 5.f}})
          .m("hot", "shape.drive", {{"drive", 2.f + 4.f * s.color}, {"gain", 0.6f}})
          .c("vib.out", "saw1.fm")
          .c("vib.out", "saw2.fm")
          .c("saw1.out", "osc.a")
          .c("saw2.out", "osc.b")
          .c("osc.out", "hot.in")
          .c("hot.out", "flt.in");
      break;
  }
  if (s.kind != LeadKind::Drive) b.c("osc.out", "flt.in");
  b.m("echo", "fx.delay", {{"sync", 0.f}, {"ms", s.delayMs}, {"ratio", 1.5f}, {"fb", 0.3f}, {"mix", s.delayMix}})
      .knob(0, "Lead Cutoff", 0.5f, {{"flt.cutoff", 0.3f}})
      .knob(1, "Lead Resonance", 0.5f, {{"flt.res", 0.25f}})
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
      {"lead", leadSpec.voices, leadSpec.voices == 1 ? VoiceMode::Legato : VoiceMode::Poly, leadDb, 0.1f},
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
  // name, pad {kind, attack, release, cutoff, res, color, delay ms, verb decay, verb mix},
  // lead {kind, voices, cutoff, res, cvAmt, drive, filter decay, filter sustain, amp decay,
  //       amp sustain, release, color, delay ms, delay mix}, pad dB, lead dB
  addDual(v, "Northern Arc", {P::Glass, 0.25f, 1.2f, 900, 0.2f, 0.4f, 340, 8.5f, 0.4f},
          {L::Saws, 6, 380, 0.45f, 5, 1.6f, 0.35f, 0.25f, 0.6f, 0.7f, 0.25f, 0.5f, 375, 0.18f}, -2, -4);
  addDual(v, "Halo Runner", {P::Choir, 0.45f, 1.6f, 1400, 0.15f, 0.3f, 510, 10, 0.44f},
          {L::Sync, 1, 450, 0.3f, 4.5f, 1.4f, 0.4f, 0.3f, 0.8f, 0.75f, 0.2f, 0.4f, 330, 0.16f}, -2, -5);
  addDual(v, "Quartz Comet", {P::Ice, 0.3f, 1.4f, 1800, 0.25f, 0.5f, 600, 12, 0.46f},
          {L::Pulse, 6, 420, 0.5f, 5, 1.3f, 0.3f, 0.2f, 0.5f, 0.6f, 0.22f, 0.3f, 290, 0.2f}, -3, -4);
  addDual(v, "Saffron Drift", {P::Strings, 0.35f, 1.0f, 700, 0.3f, 0.5f, 280, 6, 0.36f},
          {L::Fm, 6, 520, 0.35f, 4, 1.2f, 0.3f, 0.3f, 0.7f, 0.65f, 0.25f, 0.4f, 410, 0.15f}, -2, -5);
  addDual(v, "Ion Cathedral", {P::Metal, 0.18f, 0.9f, 2200, 0.2f, 0.4f, 440, 9, 0.44f},
          {L::Hyper, 6, 360, 0.4f, 5, 1.5f, 0.45f, 0.35f, 0.9f, 0.7f, 0.3f, 0.5f, 360, 0.18f}, -3, -6);
  addDual(v, "Moth and Lantern", {P::Ember, 0.55f, 1.5f, 1100, 0.25f, 0.4f, 380, 7.5f, 0.4f},
          {L::Phase, 6, 480, 0.4f, 4.5f, 1.3f, 0.3f, 0.25f, 0.6f, 0.6f, 0.22f, 0.4f, 300, 0.16f}, -2, -4);
  addDual(v, "Tidal Signal", {P::Morph, 0.4f, 1.3f, 900, 0.3f, 0.6f, 520, 9, 0.42f},
          {L::Square, 6, 400, 0.45f, 5, 1.4f, 0.35f, 0.3f, 0.7f, 0.7f, 0.2f, 0.3f, 350, 0.18f}, -2, -4);
  addDual(v, "Cinder Bloom", {P::Mirror, 0.3f, 1.2f, 1300, 0.2f, 0.4f, 470, 8, 0.42f},
          {L::Drive, 1, 340, 0.55f, 5.5f, 1.8f, 0.4f, 0.25f, 0.8f, 0.75f, 0.2f, 0.5f, 315, 0.15f}, -2, -6);
  addDual(v, "Polar Relay", {P::Glass, 0.3f, 1.6f, 1600, 0.15f, 0.8f, 620, 11, 0.46f},
          {L::Sync, 6, 500, 0.35f, 4.5f, 1.2f, 0.3f, 0.2f, 0.5f, 0.6f, 0.2f, 0.7f, 270, 0.2f}, -3, -5);
  addDual(v, "Silver Monsoon", {P::Metal, 0.2f, 1.1f, 1500, 0.25f, 0.8f, 360, 7, 0.4f},
          {L::Saws, 1, 420, 0.5f, 5, 1.7f, 0.5f, 0.35f, 1.0f, 0.8f, 0.25f, 0.8f, 400, 0.16f}, -3, -5);
  addDual(v, "Lumen Chase", {P::Strings, 0.3f, 1.2f, 1000, 0.25f, 0.2f, 420, 8, 0.4f},
          {L::Pulse, 1, 380, 0.45f, 5, 1.4f, 0.4f, 0.3f, 0.8f, 0.7f, 0.18f, 0.7f, 250, 0.2f}, -2, -5);
  addDual(v, "Basalt Choir", {P::Choir, 0.6f, 1.8f, 1000, 0.2f, 0.7f, 560, 11, 0.46f},
          {L::Drive, 6, 300, 0.5f, 5.5f, 1.6f, 0.35f, 0.2f, 0.6f, 0.65f, 0.25f, 0.3f, 345, 0.14f}, -2, -6);
  addDual(v, "Orbit Whistle", {P::Ice, 0.35f, 1.7f, 2400, 0.2f, 0.2f, 700, 13, 0.48f},
          {L::Square, 1, 560, 0.3f, 4, 1.2f, 0.3f, 0.3f, 0.8f, 0.8f, 0.2f, 0.8f, 380, 0.18f}, -3, -5);
  addDual(v, "Cobalt Nocturne", {P::Morph, 0.5f, 1.6f, 700, 0.35f, 0.2f, 480, 10, 0.44f},
          {L::Fm, 1, 460, 0.4f, 4.5f, 1.3f, 0.4f, 0.3f, 0.9f, 0.75f, 0.25f, 0.7f, 430, 0.16f}, -2, -5);
  addDual(v, "Mirage Engine", {P::Mirror, 0.25f, 1.0f, 1700, 0.25f, 0.8f, 330, 7, 0.38f},
          {L::Hyper, 1, 400, 0.45f, 5, 1.6f, 0.4f, 0.3f, 0.8f, 0.75f, 0.2f, 0.3f, 300, 0.17f}, -2, -6);
  addDual(v, "Glacier Wire", {P::Ice, 0.25f, 1.3f, 2000, 0.3f, 0.8f, 560, 10, 0.44f},
          {L::Saws, 6, 340, 0.6f, 5.5f, 1.5f, 0.3f, 0.2f, 0.5f, 0.6f, 0.2f, 0.2f, 320, 0.18f}, -3, -4);
  addDual(v, "Static Garden", {P::Ember, 0.45f, 1.3f, 1400, 0.2f, 0.8f, 410, 8.5f, 0.42f},
          {L::Pulse, 6, 460, 0.5f, 4.5f, 1.3f, 0.35f, 0.25f, 0.6f, 0.65f, 0.22f, 0.9f, 290, 0.17f}, -2, -4);
  addDual(v, "Amber Tether", {P::Strings, 0.4f, 1.4f, 800, 0.3f, 0.8f, 500, 9, 0.42f},
          {L::Phase, 1, 440, 0.45f, 5, 1.4f, 0.4f, 0.3f, 0.8f, 0.75f, 0.2f, 0.8f, 360, 0.16f}, -2, -5);
  addDual(v, "Night Ferry", {P::Choir, 0.5f, 1.7f, 1200, 0.2f, 0.5f, 640, 12, 0.46f},
          {L::Hyper, 6, 380, 0.4f, 5, 1.4f, 0.35f, 0.3f, 0.7f, 0.7f, 0.25f, 0.8f, 390, 0.16f}, -2, -6);
  addDual(v, "Hollow Sun", {P::Glass, 0.2f, 1.0f, 1200, 0.25f, 0.1f, 300, 7, 0.38f},
          {L::Fm, 6, 480, 0.4f, 4.5f, 1.2f, 0.35f, 0.25f, 0.6f, 0.6f, 0.2f, 0.1f, 280, 0.18f}, -2, -5);
  addDual(v, "Fathom Call", {P::Metal, 0.25f, 1.4f, 1100, 0.3f, 0.1f, 590, 12, 0.46f},
          {L::Phase, 6, 400, 0.45f, 5, 1.4f, 0.35f, 0.25f, 0.7f, 0.65f, 0.22f, 0.1f, 410, 0.17f}, -3, -4);
  addDual(v, "Velvet Ignition", {P::Morph, 0.35f, 1.2f, 1100, 0.3f, 0.9f, 400, 8, 0.4f},
          {L::Drive, 6, 360, 0.55f, 5.5f, 1.7f, 0.3f, 0.2f, 0.5f, 0.6f, 0.2f, 0.9f, 300, 0.15f}, -2, -6);
  addDual(v, "Prism Courier", {P::Mirror, 0.35f, 1.5f, 1500, 0.2f, 0.1f, 540, 10, 0.44f},
          {L::Sync, 6, 420, 0.4f, 5, 1.3f, 0.35f, 0.25f, 0.6f, 0.65f, 0.2f, 0.1f, 330, 0.18f}, -2, -5);
  addDual(v, "Dusk Cartographer", {P::Ember, 0.6f, 1.8f, 900, 0.3f, 0.1f, 660, 12, 0.48f},
          {L::Square, 6, 420, 0.45f, 5, 1.4f, 0.4f, 0.3f, 0.8f, 0.7f, 0.25f, 0.1f, 440, 0.16f}, -2, -5);
}

}  // namespace alembic::presetdetail
