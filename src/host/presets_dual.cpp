// Dual presets split a Launchpad between a pressure pad on MIDI channel 1
// and a velocity-sensitive subtractive lead on channel 2. In bank order the
// leads progress from one oscillator to detuned pairs, three-oscillator stacks,
// PWM, swept hard sync, then chorus. Each patch carries its Launchpad settings.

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

enum class Osc { Saw, Pulse, Sync };

struct OscSpec {
  Osc kind = Osc::Saw;
  float level = 0.f;
  float fine = 0.f, oct = 0.f, semi = 0.f;
  float shape = 0.f;  // Pulse width, or the slave offset in semitones for hard sync.
};

constexpr OscSpec saw(float level, float fine = 0.f, float oct = 0.f, float semi = 0.f) {
  return {Osc::Saw, level, fine, oct, semi};
}

constexpr OscSpec pulse(float level, float width, float fine = 0.f, float oct = 0.f, float semi = 0.f) {
  return {Osc::Pulse, level, fine, oct, semi, width};
}

constexpr OscSpec syncedSaw(float level, float slaveSemitones, float fine = 0.f) {
  return {Osc::Sync, level, fine, 0.f, 0.f, slaveSemitones};
}

struct LeadSpec {
  int voices;
  OscSpec oscillators[3];
  float cutoff, res, drive;
  float filterEnv, decay, sustain, release;
  float vibrato = 0.f;   // Pitch depth in octaves at full aftertouch.
  float pwmRate = 0.f;
  float syncSweep = 0.f;  // Normalized filter-envelope modulation of slave pitch.
  float chorusMix = 0.f;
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
  if (s.voices == 1) b.mode(VoiceMode::Mono);
  b.poly(s.voices)
      .m("note", "io.note")
      .m("mix", "util.mix", {{"a", s.oscillators[0].level}, {"b", s.oscillators[1].level},
                            {"c", s.oscillators[2].level}})
      .m("fenv", "env.adsr", {{"a", 0.003f}, {"d", s.decay}, {"s", 0.35f}, {"r", s.release}, {"velAmt", 0.5f}})
      .m("flt", "filt.moog", {{"cutoff", s.cutoff}, {"res", s.res}, {"cvAmt", s.filterEnv}, {"track", 0.55f},
                             {"drive", s.drive}, {"comp", 0.5f}, {"quality", kMoogQuality}})
      .m("env", "env.adsr", {{"a", 0.006f}, {"d", s.decay}, {"s", s.sustain}, {"r", s.release}, {"velAmt", 0.72f}})
      .m("amp", "util.vca")
      .m("voice", "io.voice", {{"level", 0.65f}, {"spread", 0.2f}})
      .c("mix.out", "flt.in")
      .c("fenv.env", "flt.cv")
      .c("flt.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      .r("note.press", "flt.cutoff", 0.08f);
  if (s.vibrato > 0.f) {
    b.m("vib", "mod.lfo", {{"rate", 5.3f}, {"depth", 0.f}})
        .r("note.press", "vib.depth", s.vibrato);
  }
  if (s.pwmRate > 0.f) b.m("pwm", "mod.lfo", {{"rate", s.pwmRate}, {"depth", 0.24f}});

  const char* ids[] = {"osc1", "osc2", "osc3"};
  const char* mixInputs[] = {"mix.a", "mix.b", "mix.c"};
  for (size_t i = 0; i < 3; ++i) {
    const auto& osc = s.oscillators[i];
    if (osc.level == 0.f) continue;
    const std::string id = ids[i];
    if (osc.kind == Osc::Sync) {
      b.m(ids[i], "osc.sync", {{"fine", osc.fine}, {"ratio", osc.shape}})
          .r("fenv.env", (id + ".ratio").c_str(), s.syncSweep);
    } else {
      const bool isPulse = osc.kind == Osc::Pulse;
      b.m(ids[i], "osc.bspline", {{"oct", osc.oct}, {"semi", osc.semi}, {"fine", osc.fine},
                                 {"wave", isPulse ? 1.f : 0.f}, {"pw", isPulse ? osc.shape : 0.5f}});
      if (isPulse && s.pwmRate > 0.f) b.c("pwm.out", (id + ".pwm").c_str());
    }
    if (s.vibrato > 0.f) b.c("vib.out", (id + ".fm").c_str());
    b.c((id + ".out").c_str(), mixInputs[i]);
  }

  b.knob(0, "Lead Cutoff", 0.5f, {{"flt.cutoff", 0.3f}})
      .knob(1, "Lead Sweep", 0.5f, {{"flt.cvAmt", 0.2f}});
  if (s.chorusMix > 0.f) {
    b.m("chorus", "fx.chorus", {{"rate", 0.35f}, {"depth", 2.5f}, {"mix", s.chorusMix}})
        .m("echo", "fx.delay", {{"sync", 0.f}, {"ms", 310.f}, {"ratio", 1.5f}, {"fb", 0.19f}, {"mix", 0.13f}})
        .out("voice", {"chorus", "echo"}, -2.f);
  } else {
    b.out("voice", {}, -2.f);
  }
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
  // Keep the factory program order. The lead side grows in four-preset groups.
  // The last two values are mixer trims in dB. The leads are matched by
  // K-weighted loudness, where a medium-velocity note sits above a fully
  // pressed four-note pad chord.
  // A straight saw, round square, swept saw and narrow pulse.
  addDual(v, "Northern Arc", {P::Glass, 0.25f, 1.2f, 900, 0.2f, 0.4f, 340, 8.5f, 0.4f},
          {6, {saw(0.76f)},
           1350, 0.18f, 1.1f, 1.8f, 0.32f, 0.84f, 0.14f}, -10.2f, -2.6f);
  addDual(v, "Halo Runner", {P::Choir, 0.45f, 1.6f, 1400, 0.15f, 0.3f, 510, 10, 0.44f},
          {1, {pulse(0.62f, 0.50f)},
           905, 0.24f, 1.15f, 1.5f, 0.40f, 0.86f, 0.16f}, -13.4f, -5.0f);
  addDual(v, "Quartz Comet", {P::Ice, 0.3f, 1.4f, 1800, 0.25f, 0.5f, 600, 12, 0.46f},
          {6, {saw(0.78f)},
           820, 0.36f, 1.2f, 3.4f, 0.23f, 0.73f, 0.11f}, -13.0f, -1.7f);
  addDual(v, "Saffron Drift", {P::Strings, 0.35f, 1.0f, 700, 0.3f, 0.5f, 280, 6, 0.36f},
          {6, {pulse(0.69f, 0.24f)},
           1720, 0.24f, 1.12f, 1.7f, 0.29f, 0.85f, 0.15f}, -6.3f, -4.9f);

  // Two oscillators: beating saws, reed and saw, octave pulse and a parallel fifth.
  addDual(v, "Ion Cathedral", {P::Metal, 0.18f, 0.9f, 2200, 0.2f, 0.4f, 440, 9, 0.44f},
          {6, {saw(0.47f, -6.f), saw(0.40f, 6.f)},
           1000, 0.25f, 1.25f, 2.6f, 0.36f, 0.82f, 0.16f, 0.016f}, -7.7f, -0.8f);
  addDual(v, "Moth and Lantern", {P::Ember, 0.55f, 1.5f, 1100, 0.25f, 0.4f, 380, 7.5f, 0.4f},
          {6, {pulse(0.55f, 0.38f, -4.f), saw(0.26f, 5.f)},
           1280, 0.27f, 1.18f, 1.8f, 0.35f, 0.83f, 0.18f, 0.019f}, -11.5f, -4.5f);
  addDual(v, "Tidal Signal", {P::Morph, 0.4f, 1.3f, 900, 0.3f, 0.6f, 520, 9, 0.42f},
          {6, {pulse(0.58f, 0.46f), pulse(0.20f, 0.28f, 3.f, 1.f)},
           1190, 0.27f, 1.3f, 2.4f, 0.38f, 0.83f, 0.16f, 0.022f}, -13.4f, -4.6f);
  addDual(v, "Cinder Bloom", {P::Mirror, 0.3f, 1.2f, 1300, 0.2f, 0.4f, 470, 8, 0.42f},
          {1, {saw(0.58f, -3.f), saw(0.29f, 5.f, 0.f, 7.f)},
           1040, 0.34f, 1.45f, 2.6f, 0.39f, 0.82f, 0.18f, 0.024f}, -13.4f, -1.2f);

  // Three VCOs: sub-octave saws, bright octave brass, hollow reeds and a driven fifth.
  addDual(v, "Polar Relay", {P::Glass, 0.3f, 1.6f, 1600, 0.15f, 0.8f, 620, 11, 0.46f},
          {6, {saw(0.42f, -7.f), saw(0.34f, 7.f), saw(0.19f, 1.f, -1.f)},
           810, 0.28f, 1.45f, 2.9f, 0.39f, 0.84f, 0.18f, 0.019f}, -10.6f, -0.3f);
  addDual(v, "Silver Monsoon", {P::Metal, 0.2f, 1.1f, 1500, 0.25f, 0.8f, 360, 7, 0.4f},
          {1, {saw(0.54f, -5.f), pulse(0.21f, 0.40f, 5.f, 1.f), saw(0.25f, 4.f)},
           1100, 0.3f, 1.4f, 2.8f, 0.46f, 0.86f, 0.2f, 0.025f}, -7.1f, -1.8f);
  addDual(v, "Lumen Chase", {P::Strings, 0.3f, 1.2f, 1000, 0.25f, 0.2f, 420, 8, 0.4f},
          {1, {pulse(0.42f, 0.43f, -5.f), pulse(0.25f, 0.28f, 5.f), saw(0.19f, 1.f, -1.f)},
           960, 0.34f, 1.35f, 2.3f, 0.33f, 0.79f, 0.15f, 0.022f}, -7.3f, -2.7f);
  addDual(v, "Basalt Choir", {P::Choir, 0.6f, 1.8f, 1000, 0.2f, 0.7f, 560, 11, 0.46f},
          {6, {saw(0.55f, -5.f), saw(0.26f, 4.f, 0.f, 7.f), pulse(0.20f, 0.47f, 0.f, -1.f)},
           690, 0.39f, 2.1f, 3.4f, 0.34f, 0.78f, 0.17f, 0.024f}, -13.7f, -0.4f);

  // Three VCOs with pulse-width modulation, from slow chorusing to animated reeds.
  addDual(v, "Orbit Whistle", {P::Ice, 0.35f, 1.7f, 2400, 0.2f, 0.2f, 700, 13, 0.48f},
          {1, {pulse(0.49f, 0.43f, -5.f), pulse(0.27f, 0.58f, 6.f), saw(0.17f, 0.f, -1.f)},
           990, 0.27f, 1.35f, 2.2f, 0.39f, 0.89f, 0.20f, 0.026f, 0.31f}, -13.1f, -4.6f);
  addDual(v, "Cobalt Nocturne", {P::Morph, 0.5f, 1.6f, 700, 0.35f, 0.2f, 480, 10, 0.44f},
          {1, {saw(0.43f, -7.f), saw(0.30f, 7.f), pulse(0.30f, 0.36f, 2.f, 1.f)},
           1040, 0.26f, 1.5f, 2.4f, 0.47f, 0.85f, 0.22f, 0.021f, 0.48f}, -14.2f, -2.4f);
  addDual(v, "Mirage Engine", {P::Mirror, 0.25f, 1.0f, 1700, 0.25f, 0.8f, 330, 7, 0.38f},
          {1, {pulse(0.55f, 0.32f, -4.f), pulse(0.21f, 0.49f, 4.f, 1.f), saw(0.22f, 3.f)},
           1400, 0.33f, 1.28f, 2.3f, 0.31f, 0.78f, 0.18f, 0.027f, 0.70f}, -13.6f, -4.0f);
  addDual(v, "Glacier Wire", {P::Ice, 0.25f, 1.3f, 2000, 0.3f, 0.8f, 560, 10, 0.44f},
          {6, {pulse(0.46f, 0.53f, -5.f), pulse(0.30f, 0.29f, 7.f), pulse(0.21f, 0.39f, 0.f, -1.f)},
           1020, 0.31f, 1.4f, 2.7f, 0.44f, 0.82f, 0.20f, 0.019f, 0.94f}, -12.1f, -3.7f);

  // Swept hard sync with a moving pulse and a third oscillator underneath.
  addDual(v, "Static Garden", {P::Ember, 0.45f, 1.3f, 1400, 0.2f, 0.8f, 410, 8.5f, 0.42f},
          {6, {syncedSaw(0.55f, 7.f), pulse(0.24f, 0.43f, -5.f), saw(0.21f, 0.f, -1.f)},
           1320, 0.3f, 1.45f, 2.4f, 0.30f, 0.80f, 0.18f, 0.022f, 0.40f, 0.19f}, -12.0f, -2.5f);
  addDual(v, "Amber Tether", {P::Strings, 0.4f, 1.4f, 800, 0.3f, 0.8f, 500, 9, 0.42f},
          {1, {syncedSaw(0.56f, 12.f, -3.f), pulse(0.27f, 0.38f, 5.f), saw(0.22f)},
           900, 0.32f, 1.6f, 3.2f, 0.44f, 0.81f, 0.21f, 0.028f, 0.65f, 0.24f}, -6.5f, -2.5f);
  addDual(v, "Night Ferry", {P::Choir, 0.5f, 1.7f, 1200, 0.2f, 0.5f, 640, 12, 0.46f},
          {6, {syncedSaw(0.48f, 7.f), pulse(0.24f, 0.41f, 4.f, 1.f), saw(0.30f, -6.f)},
           1500, 0.29f, 1.2f, 2.5f, 0.21f, 0.76f, 0.15f, 0.021f, 0.86f, 0.21f}, -14.1f, -1.4f);
  addDual(v, "Hollow Sun", {P::Glass, 0.2f, 1.0f, 1200, 0.25f, 0.1f, 300, 7, 0.38f},
          {6, {syncedSaw(0.56f, 14.f, 3.f), pulse(0.28f, 0.36f, -5.f), pulse(0.21f, 0.51f, 0.f, -1.f)},
           1100, 0.41f, 1.65f, 2.7f, 0.52f, 0.85f, 0.20f, 0.024f, 0.53f, 0.25f}, -11.1f, -3.2f);

  // The widest leads add stereo chorus and a short echo to the sync and PWM stack.
  addDual(v, "Fathom Call", {P::Metal, 0.25f, 1.4f, 1100, 0.3f, 0.1f, 590, 12, 0.46f},
          {6, {syncedSaw(0.48f, 7.f, 3.f), pulse(0.27f, 0.42f, 4.f, 1.f), saw(0.29f, -6.f)},
           1210, 0.23f, 1.45f, 2.7f, 0.45f, 0.84f, 0.24f, 0.026f, 0.48f, 0.20f, 0.20f}, -7.4f, 0.6f);
  addDual(v, "Velvet Ignition", {P::Morph, 0.35f, 1.2f, 1100, 0.3f, 0.9f, 400, 8, 0.4f},
          {6, {syncedSaw(0.48f, 11.f, -3.f), pulse(0.31f, 0.39f, 5.f), saw(0.27f, 0.f, -1.f)},
           760, 0.30f, 2.f, 3.3f, 0.38f, 0.78f, 0.22f, 0.023f, 0.72f, 0.28f, 0.25f}, -13.2f, 1.0f);
  addDual(v, "Prism Courier", {P::Mirror, 0.35f, 1.5f, 1500, 0.2f, 0.1f, 540, 10, 0.44f},
          {6, {syncedSaw(0.56f, 15.f), pulse(0.20f, 0.32f, 6.f), saw(0.26f, -5.f, 0.f, 7.f)},
           1440, 0.40f, 1.5f, 2.8f, 0.31f, 0.78f, 0.21f, 0.028f, 0.92f, 0.24f, 0.23f}, -13.9f, 0.1f);
  addDual(v, "Dusk Cartographer", {P::Ember, 0.6f, 1.8f, 900, 0.3f, 0.1f, 660, 12, 0.48f},
          {6, {syncedSaw(0.53f, 9.f, 4.f), pulse(0.27f, 0.51f, -7.f), pulse(0.24f, 0.33f, 2.f, -1.f)},
           1140, 0.32f, 1.7f, 3.0f, 0.55f, 0.86f, 0.25f, 0.029f, 0.64f, 0.28f, 0.30f}, -11.8f, -0.6f);
}

}  // namespace alembic::presetdetail
