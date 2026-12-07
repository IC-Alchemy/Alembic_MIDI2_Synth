// Dual presets split a Launchpad between a pressure pad on MIDI channel 1
// and a velocity-sensitive subtractive lead on channel 2. In bank order the
// leads progress from one oscillator to tuned pairs, three-oscillator stacks,
// PWM, fixed hard sync, then stereo echo. Each patch carries its Launchpad settings.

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

enum class Osc { Sine, Triangle, Saw, Pulse, Sync };

struct OscSpec {
  Osc kind = Osc::Saw;
  float level = 0.f;
  float oct = 0.f, semi = 0.f;
  float shape = 0.f;  // Pulse width, or the slave offset in semitones for hard sync.
};

constexpr OscSpec sine(float level, float oct = 0.f) {
  return {Osc::Sine, level, oct};
}

constexpr OscSpec triangle(float level, float oct = 0.f) {
  return {Osc::Triangle, level, oct};
}

constexpr OscSpec saw(float level, float oct = 0.f, float semi = 0.f) {
  return {Osc::Saw, level, oct, semi};
}

constexpr OscSpec pulse(float level, float width, float oct = 0.f, float semi = 0.f) {
  return {Osc::Pulse, level, oct, semi, width};
}

constexpr OscSpec syncedSaw(float level, float slaveSemitones) {
  return {Osc::Sync, level, 0.f, 0.f, slaveSemitones};
}

struct LeadSpec {
  int voices;
  OscSpec oscillators[3];
  float cutoff, res, drive;
  float filterEnv, decay, sustain, release;
  float attack;
  float pwmRate = 0.f;
  float echoMs = 0.f;
  float echoMix = 0.f;
};

void addOscillator(B& b, const char* id, const OscSpec& osc) {
  if (osc.kind == Osc::Sync) {
    b.m(id, "osc.sync", {{"ratio", osc.shape}});
  } else if (osc.kind == Osc::Sine || osc.kind == Osc::Triangle) {
    b.m(id, "osc.basic", {{"oct", osc.oct}, {"wave", osc.kind == Osc::Triangle ? 1.f : 0.f}});
  } else {
    const bool isPulse = osc.kind == Osc::Pulse;
    b.m(id, "osc.bspline", {{"oct", osc.oct}, {"semi", osc.semi},
                            {"wave", isPulse ? 1.f : 0.f}, {"pw", isPulse ? osc.shape : 0.5f}});
  }
}

void addOscillators(B& b, const OscSpec (&oscillators)[3], bool pwm = false) {
  constexpr const char* ids[] = {"osc1", "osc2", "osc3"};
  constexpr const char* mixInputs[] = {"mix.a", "mix.b", "mix.c"};
  for (size_t i = 0; i < 3; ++i) {
    const auto& osc = oscillators[i];
    if (osc.level == 0.f) continue;
    const char* id = ids[i];
    addOscillator(b, id, osc);
    if (osc.kind == Osc::Pulse && pwm) b.c("pwm.out", (std::string(id) + ".pwm").c_str());
    b.c((std::string(id) + ".out").c_str(), mixInputs[i]);
  }
}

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
          .m("glass", "osc.dsf", {{"oct", 1.f}, {"ratio", 1.2f + s.color}, {"bright", 0.25f}})
          .c("prism.out", "src.a")
          .c("glass.out", "src.b")
          .r("pressure.out", "prism.focus", 0.5f)
          .r("pressure.out", "glass.bright", 0.35f);
      break;
    case PadKind::Choir:
      b.m("alto", "osc.formant", {{"formant", 300.f + 200.f * s.color}, {"decay", 0.9978f}})
          .m("soprano", "osc.formant", {{"formant", 1100.f + 500.f * s.color}, {"decay", 0.9972f}})
          .m("chest", "osc.basic", {{"wave", 1.f}})
          .c("pressure.out", "alto.fcv")
          .c("alto.out", "src.a")
          .c("soprano.out", "src.b")
          .c("chest.out", "src.c");
      break;
    case PadKind::Strings:
      b.m("low", "osc.bspline")
          .m("high", "osc.bspline", {{"oct", 1.f}, {"wave", 1.f}, {"pw", 0.3f + 0.15f * s.color}})
          .m("strings", "util.mix", {{"a", 0.18f}, {"b", 0.18f}})
          .m("pulse", "osc.bspline", {{"wave", 1.f}, {"oct", -1.f}, {"pw", 0.42f}})
          .m("sweep", "mod.lfo", {{"rate", 0.17f}, {"depth", 0.22f}, {"spread", 1.f}})
          .c("sweep.out", "pulse.pwm")
          .c("low.out", "strings.a")
          .c("high.out", "strings.b")
          .c("strings.out", "src.a")
          .c("pulse.out", "src.b")
          .r("pressure.out", "strings.b", 0.12f);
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
      b.m("crystal", "osc.dsf", {{"ratio", 2.f}, {"bright", 0.12f + 0.12f * s.color}})
          .m("octave", "osc.basic", {{"oct", 1.f}, {"wave", 1.f}})
          .c("crystal.out", "src.a")
          .c("octave.out", "src.b")
          .r("pressure.out", "crystal.bright", 0.19f);
      break;
    case PadKind::Ember:
      b.m("ember", "osc.pdmorph", {{"shape", 0.10f + 0.15f * s.color}})
          .m("air", "osc.basic", {{"oct", 1.f}})
          .m("root", "osc.basic", {{"oct", -1.f}})
          .c("ember.out", "src.a")
          .c("air.out", "src.b")
          .c("root.out", "src.c")
          .r("pressure.out", "ember.shape", 0.21f);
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
          .m("tide", "mod.lfo", {{"rate", 0.09f}, {"depth", 0.22f}, {"spread", 1.f}})
          .m("fifth", "osc.basic", {{"semi", 7.f}, {"wave", 1.f}})
          .c("tide.out", "voice.pan")
          .c("mirror.out", "src.a")
          .c("fifth.out", "src.b")
          .r("pressure.out", "src.b", 0.12f);
      break;
  }
  // The strongest held note blooms the shared space: wetter, longer echoes and more reverb.
  // Both stay a little drier than they first were.
  switch (s.kind) {
    case PadKind::Glass:
    case PadKind::Mirror:
      b.m("delay", "fx.delay", {{"sync", 0.f}, {"ms", s.delayMs}, {"ratio", 1.5f}, {"fb", 0.2f}, {"mix", 0.12f}});
      break;
    case PadKind::Choir:
    case PadKind::Strings:
    case PadKind::Ember:
      b.m("delay", "fx.tape", {{"ms", s.delayMs}, {"wow", 0.18f + 0.3f * s.color}, {"fb", 0.2f}, {"mix", 0.12f}});
      break;
    default:
      b.m("delay", "fx.bbd", {{"ms", s.delayMs}, {"fb", 0.23f}, {"mix", 0.12f}});
      break;
  }
  b.m("verb", "fx.dark", {{"decay", s.verbDecay * 0.8f}, {"damp", 5200.f}, {"lowcut", 160.f},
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
      .m("fenv", "env.adsr", {{"a", s.attack}, {"d", s.decay}, {"s", 0.35f}, {"r", s.release}, {"velAmt", 0.5f}})
      .m("flt", "filt.moog", {{"cutoff", s.cutoff}, {"res", s.res}, {"cvAmt", s.filterEnv}, {"track", 0.55f},
                             {"drive", s.drive}, {"comp", 0.5f}, {"quality", kMoogQuality}})
      .m("env", "env.adsr", {{"a", s.attack}, {"d", s.decay}, {"s", s.sustain}, {"r", s.release}, {"velAmt", 0.72f}})
      .m("amp", "util.vca")
      .m("voice", "io.voice", {{"level", 0.65f}, {"spread", 0.2f}})
      .c("mix.out", "flt.in")
      .c("fenv.env", "flt.cv")
      .c("flt.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      .r("note.press", "flt.cutoff", 0.08f);
  if (s.pwmRate > 0.f) b.m("pwm", "mod.lfo", {{"rate", s.pwmRate}, {"depth", 0.24f}});
  addOscillators(b, s.oscillators, s.pwmRate > 0.f);

  b.knob(0, "Lead Cutoff", 0.5f, {{"flt.cutoff", 0.3f}})
      .knob(1, "Lead Sweep", 0.5f, {{"flt.cvAmt", 0.2f}});
  if (s.echoMix > 0.f) {
    b.m("echo", "fx.delay", {{"sync", 0.f}, {"ms", s.echoMs}, {"ratio", 1.5f}, {"fb", 0.19f}, {"mix", s.echoMix}})
        .out("voice", {"echo"}, -2.f);
  } else {
    b.out("voice", {}, -2.f);
  }
  return b.done();
}

struct BareVoice {
  OscSpec oscillators[3];
  float cutoff = 0.f;
  float sweep = 0.f;
};

Patch bareSide(const std::string& name, const BareVoice& s, bool pad) {
  const bool layered = s.oscillators[1].level > 0.f;
  const bool filtered = s.cutoff > 0.f;
  const char* input = filtered ? "tone.in" : "amp.in";
  const float level = layered ? 0.48f : s.oscillators[0].level;
  B b = pad ? pressurePad(name.c_str(), filtered ? "tone.out" : (layered ? "mix.out" : "osc1.out"),
                          0.16f, 0.5f, level, 0.28f, true)
            : B(name.c_str(), "Bare Bones");
  if (!pad) {
    b.poly(6)
        .m("note", "io.note")
        .m("env", "env.adsr", {{"a", 0.008f}, {"d", 0.24f}, {"s", 0.83f}, {"r", 0.12f}, {"velAmt", 0.72f}})
        .m("amp", "util.vca")
        .m("voice", "io.voice", {{"level", level}, {"spread", 0.12f}})
        .c("env.env", "amp.cv")
        .c("amp.out", "voice.in");
    if (filtered) b.c("tone.out", "amp.in");
  }
  if (layered) {
    b.m("mix", "util.mix", {{"a", s.oscillators[0].level}, {"b", s.oscillators[1].level},
                            {"c", s.oscillators[2].level}});
    // The pressure-pad builder already connects the unfiltered mix to its VCA.
    if (filtered || !pad) b.c("mix.out", input);
    addOscillators(b, s.oscillators);
  } else {
    // The unfiltered pad already has its source cable.
    addOscillator(b, "osc1", s.oscillators[0]);
    if (filtered || !pad) b.c("osc1.out", input);
  }
  if (filtered) {
    b.m("tone", "filt.moog", {{"cutoff", s.cutoff}, {"res", 0.15f}, {"track", 0.5f},
                             {"cvAmt", s.sweep}, {"level", pad ? 1.f : 2.25f}});
    if (s.sweep > 0.f) b.c(pad ? "pressure.out" : "env.env", "tone.cv");
  }
  return b.out("voice", {}, -3.f).done();
}

void addSplit(std::vector<Patch>& bank, const char* name, const char* category, Patch pad, const Patch& lead,
              float padDb, float leadDb, bool linearOutput = false) {
  const auto problem = [&](const std::string& text) {
    problemLog().push_back(std::string(name) + ": " + text);
  };
  const int padVoices = pad.polyphony;
  const auto merged = pad.addPreset(lead);
  if (!merged.ok) {
    problem(merged.error);
    return;
  }
  for (const auto& issue : merged.problems) problem(issue);
  auto& p = pad;
  auto* final = p.finalOutput();
  if (!final || p.noteIns().size() != 2) {
    problem("expected two Note Ins and a Final Output");
    return;
  }
  p.name = name;
  p.category = category;
  p.launchpad = dualLaunchpad();
  if (linearOutput) {
    // Keep the sine reference clean all the way through both mixer stages.
    final->params["clip"] = 0.f;
    final->params["comp"] = 0.f;
  }
  struct Side {
    const char* role;
    int voices;
    VoiceMode mode;
    float db, pan;
  };
  const Side sides[] = {
      {"pad", padVoices, VoiceMode::Poly, padDb, -0.1f},
      {"lead", lead.polyphony, lead.voiceMode, leadDb, 0.1f},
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
    const std::string outputId = std::string(side.role) + "_out";
    renameModule(p, out->id, outputId);
    if (linearOutput) p.find(outputId)->params["clip"] = 0.f;
    final->params["lvl" + channel] = side.db;
    final->params["pan" + channel] = side.pan;
  }
  for (const auto& m : p.modules)
    if (&m != final) final->x = std::max(final->x, m.x + patchCardWidth(*findModule(m.type)) + 60.f);
  for (const auto& issue : p.sanitize()) problem(issue);
  p.enableConnectedAmounts();
  bank.push_back(std::move(p));
}

void addDual(std::vector<Patch>& bank, const char* name, const PadSpec& padSpec, const LeadSpec& leadSpec,
             float padDb, float leadDb) {
  addSplit(bank, name, "Dual", padSide(std::string(name) + " Pad", padSpec),
           leadSide(std::string(name) + " Lead", leadSpec), padDb, leadDb);
}

}  // namespace

void addDualPresets(std::vector<Patch>& v) {
  using P = PadKind;
  // Keep the factory program order. The lead side grows in four-preset groups.
  // The last two values are mixer trims in dB. The leads are matched by
  // K-weighted loudness, where a medium-velocity note sits above a fully
  // pressed four-note pad chord.
  // A straight saw, round square, swept triangle and narrow pulse.
  addDual(v, "Northern Arc", {P::Glass, 0.25f, 1.2f, 900, 0.2f, 0.4f, 340, 8.5f, 0.4f},
          {6, {saw(0.76f)},
           1580, 0.16f, 1.1f, 1.2f, 0.32f, 0.84f, 0.14f, 0.009f}, -10.2f, -2.3f);
  addDual(v, "Halo Runner", {P::Choir, 0.45f, 1.6f, 1400, 0.15f, 0.3f, 510, 10, 0.44f},
          {1, {pulse(0.62f, 0.50f)},
           870, 0.20f, 1.15f, 1.2f, 0.40f, 0.9f, 0.16f, 0.027f}, -14.1f, -4.9f);
  addDual(v, "Quartz Comet", {P::Ice, 0.3f, 1.4f, 1800, 0.25f, 0.5f, 600, 12, 0.46f},
          {6, {triangle(0.64f)},
           940, 0.40f, 1.2f, 3.7f, 0.14f, 0.66f, 0.11f, 0.004f}, -13.0f, 1.4f);
  addDual(v, "Saffron Drift", {P::Strings, 0.35f, 1.0f, 700, 0.3f, 0.5f, 280, 6, 0.36f},
          {6, {pulse(0.69f, 0.19f)},
           1880, 0.18f, 1.12f, 1.7f, 0.20f, 0.75f, 0.15f, 0.013f}, -8.8f, -3.8f);

  // Two oscillators: sub triangle, octave reed, octave pulse and a parallel fifth.
  addDual(v, "Ion Cathedral", {P::Metal, 0.18f, 0.9f, 2200, 0.2f, 0.4f, 440, 9, 0.44f},
          {6, {saw(0.55f), triangle(0.28f, -1.f)},
           1000, 0.25f, 1.25f, 2.6f, 0.36f, 0.82f, 0.16f, 0.006f}, -7.7f, -0.2f);
  addDual(v, "Moth and Lantern", {P::Ember, 0.55f, 1.5f, 1100, 0.25f, 0.4f, 380, 7.5f, 0.4f},
          {6, {pulse(0.55f, 0.38f), triangle(0.24f, 1.f)},
           1280, 0.27f, 1.18f, 1.8f, 0.35f, 0.83f, 0.18f, 0.039f}, -12.8f, -4.6f);
  addDual(v, "Tidal Signal", {P::Morph, 0.4f, 1.3f, 900, 0.3f, 0.6f, 520, 9, 0.42f},
          {6, {pulse(0.58f, 0.46f), pulse(0.20f, 0.28f, 1.f)},
           1190, 0.27f, 1.3f, 2.4f, 0.29f, 0.77f, 0.16f, 0.016f}, -13.4f, -4.3f);
  addDual(v, "Cinder Bloom", {P::Mirror, 0.3f, 1.2f, 1300, 0.2f, 0.4f, 470, 8, 0.42f},
          {1, {saw(0.58f), pulse(0.29f, 0.22f, 0.f, 7.f)},
           1040, 0.34f, 1.55f, 2.6f, 0.25f, 0.72f, 0.18f, 0.006f}, -13.9f, -0.4f);

  // Three VCOs: sub-octave saws, bright octave brass, hollow reeds and a driven fifth.
  addDual(v, "Polar Relay", {P::Glass, 0.3f, 1.6f, 1600, 0.15f, 0.8f, 620, 11, 0.46f},
          {6, {saw(0.46f), triangle(0.28f, 1.f), saw(0.19f, -1.f)},
           810, 0.28f, 1.45f, 2.9f, 0.39f, 0.84f, 0.18f, 0.008f}, -10.6f, -0.5f);
  addDual(v, "Silver Monsoon", {P::Metal, 0.2f, 1.1f, 1500, 0.25f, 0.8f, 360, 7, 0.4f},
          {1, {saw(0.54f), pulse(0.21f, 0.40f, 1.f), sine(0.18f, 2.f)},
           1100, 0.3f, 1.4f, 2.8f, 0.46f, 0.86f, 0.2f, 0.021f}, -7.1f, -0.3f);
  addDual(v, "Lumen Chase", {P::Strings, 0.3f, 1.2f, 1000, 0.25f, 0.2f, 420, 8, 0.4f},
          {1, {pulse(0.42f, 0.43f), pulse(0.25f, 0.28f, 1.f), triangle(0.19f, -1.f)},
           960, 0.34f, 1.35f, 2.3f, 0.24f, 0.69f, 0.15f, 0.006f}, -9.4f, -1.9f);
  addDual(v, "Basalt Choir", {P::Choir, 0.6f, 1.8f, 1000, 0.2f, 0.7f, 560, 11, 0.46f},
          {6, {saw(0.55f), saw(0.26f, 0.f, 7.f), pulse(0.20f, 0.47f, -1.f)},
           690, 0.39f, 2.1f, 3.4f, 0.34f, 0.78f, 0.24f, 0.065f}, -13.7f, 0.1f);

  // Three VCOs with pulse-width modulation, from slow ripples to animated reeds.
  addDual(v, "Orbit Whistle", {P::Ice, 0.35f, 1.7f, 2400, 0.2f, 0.2f, 700, 13, 0.48f},
          {1, {pulse(0.46f, 0.43f), sine(0.27f, 1.f), triangle(0.17f, -1.f)},
           990, 0.36f, 1.35f, 2.2f, 0.39f, 0.89f, 0.20f, 0.019f, 0.24f}, -13.1f, -3.3f);
  addDual(v, "Cobalt Nocturne", {P::Morph, 0.5f, 1.6f, 700, 0.35f, 0.2f, 480, 10, 0.44f},
          {1, {saw(0.43f), triangle(0.30f, -1.f), pulse(0.30f, 0.36f, 1.f)},
           1040, 0.26f, 1.5f, 2.4f, 0.47f, 0.85f, 0.22f, 0.036f, 0.48f}, -14.2f, -0.7f);
  addDual(v, "Mirage Engine", {P::Mirror, 0.25f, 1.0f, 1700, 0.25f, 0.8f, 330, 7, 0.38f},
          {1, {pulse(0.55f, 0.32f), pulse(0.21f, 0.49f, 1.f, 7.f), saw(0.22f, -1.f)},
           1400, 0.33f, 1.28f, 2.3f, 0.21f, 0.63f, 0.18f, 0.005f, 0.70f}, -13.6f, -2.3f);
  addDual(v, "Glacier Wire", {P::Ice, 0.25f, 1.3f, 2000, 0.3f, 0.8f, 560, 10, 0.44f},
          {6, {pulse(0.46f, 0.53f), pulse(0.22f, 0.19f, 1.f), pulse(0.21f, 0.39f, -1.f)},
           1020, 0.31f, 1.4f, 2.7f, 0.44f, 0.82f, 0.20f, 0.013f, 0.94f}, -12.1f, -3.5f);

  // Fixed hard sync with a moving pulse and a third oscillator underneath.
  addDual(v, "Static Garden", {P::Ember, 0.45f, 1.3f, 1400, 0.2f, 0.8f, 410, 8.5f, 0.42f},
          {6, {syncedSaw(0.55f, 7.f), pulse(0.24f, 0.43f, 1.f), saw(0.21f, -1.f)},
           1320, 0.3f, 1.45f, 3.2f, 0.21f, 0.78f, 0.18f, 0.004f, 0.40f}, -13.0f, -1.1f);
  addDual(v, "Amber Tether", {P::Strings, 0.4f, 1.4f, 800, 0.3f, 0.8f, 500, 9, 0.42f},
          {1, {syncedSaw(0.56f, 12.f), pulse(0.27f, 0.38f), triangle(0.22f, -1.f)},
           900, 0.32f, 1.6f, 3.2f, 0.44f, 0.81f, 0.21f, 0.016f, 0.65f}, -10.0f, -1.2f);
  addDual(v, "Night Ferry", {P::Choir, 0.5f, 1.7f, 1200, 0.2f, 0.5f, 640, 12, 0.46f},
          {6, {syncedSaw(0.48f, 5.f), pulse(0.24f, 0.41f, 1.f), sine(0.24f)},
           1500, 0.29f, 1.2f, 2.5f, 0.21f, 0.76f, 0.15f, 0.023f, 0.86f}, -14.1f, -1.1f);
  addDual(v, "Hollow Sun", {P::Glass, 0.2f, 1.0f, 1200, 0.25f, 0.1f, 300, 7, 0.38f},
          {6, {syncedSaw(0.56f, 19.f), pulse(0.28f, 0.22f), pulse(0.21f, 0.51f, -1.f)},
           1100, 0.41f, 1.65f, 2.7f, 0.52f, 0.85f, 0.20f, 0.046f, 0.53f}, -11.1f, -1.8f);

  // The widest leads add stereo echoes to the sync and PWM stack.
  addDual(v, "Fathom Call", {P::Metal, 0.25f, 1.4f, 1100, 0.3f, 0.1f, 590, 12, 0.46f},
          {6, {syncedSaw(0.48f, 9.f), pulse(0.27f, 0.42f, 1.f), sine(0.23f, -1.f)},
           1210, 0.23f, 1.45f, 2.7f, 0.45f, 0.84f, 0.24f, 0.055f, 0.48f, 410.f, 0.16f}, -7.4f, 0.8f);
  addDual(v, "Velvet Ignition", {P::Morph, 0.35f, 1.2f, 1100, 0.3f, 0.9f, 400, 8, 0.4f},
          {6, {syncedSaw(0.48f, 11.f), pulse(0.31f, 0.39f, 0.f, 7.f), saw(0.27f, -1.f)},
           760, 0.30f, 2.f, 4.1f, 0.20f, 0.71f, 0.22f, 0.005f, 0.72f, 125.f, 0.14f}, -13.2f, 0.5f);
  addDual(v, "Prism Courier", {P::Mirror, 0.35f, 1.5f, 1500, 0.2f, 0.1f, 540, 10, 0.44f},
          {6, {syncedSaw(0.56f, 15.f), pulse(0.20f, 0.32f, 1.f), saw(0.26f, 0.f, 7.f)},
           1440, 0.40f, 1.5f, 2.8f, 0.31f, 0.78f, 0.21f, 0.012f, 0.92f, 265.f, 0.21f}, -13.9f, 0.4f);
  addDual(v, "Dusk Cartographer", {P::Ember, 0.6f, 1.8f, 900, 0.3f, 0.1f, 660, 12, 0.48f},
          {6, {syncedSaw(0.53f, 4.f), pulse(0.27f, 0.51f), pulse(0.24f, 0.33f, -1.f)},
           1140, 0.32f, 1.7f, 3.0f, 0.55f, 0.86f, 0.25f, 0.082f, 0.64f, 525.f, 0.23f}, -12.9f, -0.9f);
}

void addBareBonesPresets(std::vector<Patch>& v) {
  const struct {
    const char* name;
    BareVoice pad, lead;
    float padDb, leadDb;
    bool linearOutput = false;
  } specs[] = {
      {"Bare 01 Sine", {{sine(0.42f)}}, {{sine(0.54f)}}, -18.2f, -7.3f, true},
      {"Bare 02 Triangle", {{triangle(0.44f)}}, {{triangle(0.56f)}}, -15.f, -4.0f},
      {"Bare 03 Square", {{triangle(0.44f)}}, {{pulse(0.43f, 0.5f)}}, -15.f, -7.1f},
      {"Bare 04 Saw and Pulse", {{pulse(0.34f, 0.34f)}}, {{saw(0.55f)}}, -16.f, -4.7f},
      {"Bare 05 Octaves", {{triangle(0.64f), sine(0.23f, -1.f)}},
       {{pulse(0.61f, 0.45f), triangle(0.2f, 1.f)}}, -14.f, -4.5f},
      {"Bare 06 Ladder", {{saw(0.59f), triangle(0.25f, -1.f)}, 740.f},
       {{saw(0.61f), pulse(0.23f, 0.38f, 1.f)}, 1450.f}, -11.8f, -2.7f},
      {"Bare 07 Filter Sweep", {{pulse(0.55f, 0.46f), triangle(0.28f, 1.f)}, 600.f, 1.2f},
       {{saw(0.6f), pulse(0.23f, 0.31f, -1.f)}, 850.f, 2.6f}, -15.f, -2.6f},
      {"Bare 08 Three VCOs", {{saw(0.48f), pulse(0.23f, 0.39f, 1.f), sine(0.24f, -1.f)}, 650.f, 1.5f},
       {{saw(0.48f), pulse(0.25f, 0.27f), triangle(0.25f, -1.f)}, 1020.f, 2.9f}, -10.4f, -0.3f},
  };
  for (const auto& s : specs) {
    const std::string name = s.name;
    addSplit(v, s.name, "Bare Bones", bareSide(name + " Pad", s.pad, true),
             bareSide(name + " Lead", s.lead, false), s.padDb, s.leadDb, s.linearOutput);
  }
}

}  // namespace alembic::presetdetail
