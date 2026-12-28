#include "host/preset_builder.h"

#include "rpdspx86/transport.h"

namespace alembic::presetdetail {
namespace {

using rpdspx86::transport::Division;

constexpr float kSine = 0.f;
constexpr float kTriangle = 1.f;

// Keep the fundamental centered and outside the moving midrange signal path.
B bass(const char* name, float subWave, const char* mid, float midLevel, float glide,
       float pressureTime, float outDb = -5.f) {
  constexpr float deadZone = 0.08f * 0.08f;  // 8% of the physical pressure, before the Firm curve
  B b(name, "Future Bass");
  b.poly(1).mode(VoiceMode::Mono).glide(glide).tempo(140.f)
      .m("note", "io.note")
      .m("sub", "osc.basic", {{"wave", subWave}})
      .m("subLP", "filt.moog", {{"cutoff", 245.f}, {"res", 0.30f}, {"comp", 0.25f}, {"quality", kMoogQuality}, {"level", 1.f}})
      .m("lowCut", "filt.svf", {{"cutoff", 145.f}, {"res", 0.30f}})
      .m("midHP", "filt.svf", {{"cutoff", 175.f}, {"res", 0.30f}})
      .m("sum", "util.mix", {{"a", 0.80f}, {"b", midLevel}})
      .m("env", "env.adsr", {{"a", 0.009f}, {"d", 0.18f}, {"s", 0.90f}, {"r", 0.13f}})
      .m("voice", "io.voice", {{"level", 0.88f}, {"spread", 0.f}})
      .m("pressure", "util.cv", {{"scale", 1.f / (1.f - deadZone)},
                                {"offset", -deadZone / (1.f - deadZone)}, {"mode", 2.f}})
      .m("aftertouch", "util.slew", {{"time", pressureTime}, {"mode", 1.f}})
      .m("out", "io.out", {{"vol", outDb}, {"clip", 0.f}})
      .c("note.press", "pressure.in")
      .c("pressure.out", "aftertouch.in")
      .c(mid, "lowCut.in")
      .c("lowCut.hp", "midHP.in")
      .c("midHP.hp", "sum.b")
      .c("sub.out", "subLP.in")
      .c("subLP.out", "sum.a")
      .c("sum.out", "voice.in")
      .c("env.env", "voice.level")
      .c("voice.l", "out.l")
      .c("voice.r", "out.r");
  return b;
}

B& lfo(B& b, const char* id, Division div, float shape, float depth, float phase = 0.f) {
  return b.m(id, "mod.lfo", {{"sync", 1.f}, {"div", float(div)}, {"shape", shape},
                             {"depth", depth}, {"phase", phase}});
}

B& rhythm(B& b, const char* id, Division div, float steps, float mask, float gateLength) {
  return b.m(id, "seq.gates", {{"div", float(div)}, {"steps", steps}, {"mask", mask},
                              {"custom", 1.f}, {"len", gateLength}});
}

}  // namespace

void addFutureBassPresets(std::vector<Patch>& v) {
  // Two quarter-note mouths, four interlocking sixteenths, and a final quarter.
  auto jaw = bass("Antimatter Jaw", kTriangle, "bite.out", 0.68f, 0.034f, 0.072f);
  rhythm(jaw, "womps", Division::Quarter, 4.f, 0xB, 0.82f);
  rhythm(jaw, "chatter", Division::Sixteenth, 16.f, 0x0F00, 0.70f);
  jaw.m("phrase", "util.mix")
      .m("jawMotion", "util.slew", {{"time", 0.043f}, {"mode", 1.f}})
      .m("pulse", "osc.bspline", {{"oct", 2.f}, {"wave", 1.f}, {"pw", 0.38f}})
      .m("tongue", "osc.pdmorph", {{"oct", 1.f}, {"shape", 0.56f}})
      .m("throat", "util.mix", {{"a", 0.52f}, {"b", 0.62f}})
      .m("teeth", "shape.fold", {{"drive", 1.55f}, {"memory", 0.18f}, {"tau", 0.016f}})
      .m("mouth", "filt.vowel", {{"vowel", 0.42f}, {"gain", 0.82f}})
      .m("limiter", "shape.drive", {{"drive", 1.2f}, {"gain", 0.78f}})
      .m("accent", "util.cv", {{"scale", 0.68f}, {"offset", 0.37f}})
      .m("bite", "util.vca")
      .c("womps.gate", "phrase.a")
      .c("chatter.gate", "phrase.b")
      .c("phrase.out", "jawMotion.in")
      .c("pulse.out", "throat.a")
      .c("tongue.out", "throat.b")
      .c("throat.out", "teeth.in")
      .c("teeth.out", "mouth.in")
      .c("jawMotion.out", "accent.in")
      .c("accent.out", "bite.cv")
      .c("mouth.out", "limiter.in")
      .c("limiter.out", "bite.in")
      .r("jawMotion.out", "mouth.vowel", 0.51f)
      .r("note.vel", "mouth.vowel", 0.31f)
      .r("aftertouch.out", "teeth.drive", 0.35f)
      .knob(0, "Jaw Snap", 0.5f, {{"jawMotion.time", -0.17f}, {"accent.scale", 0.10f}})
      .knob(1, "Mid Level", 0.5f, {{"sum.b", 0.35f}});
  v.push_back(jaw.done());

  // Long FM sweeps articulate against a faster, triplet-clocked formant.
  auto maw = bass("Slipstream Maw", kSine, "mouth.out", 0.85f, 0.057f, 0.096f);
  lfo(maw, "womp", Division::Quarter, 0.f, 0.92f, 0.75f);
  lfo(maw, "tremor", Division::EighthTrip, 1.f, 0.83f, 0.25f);
  maw.m("operator", "osc.basic", {{"oct", 2.f}, {"semi", 7.f}})
      .m("carrier", "osc.tzfm", {{"oct", 2.f}, {"index", 0.65f}})
      .m("whistle", "osc.formant", {{"oct", 1.f}, {"formant", 700.f}, {"decay", 0.9962f}, {"track", 0.30f}})
      .m("spectrum", "util.mix", {{"a", 0.53f}, {"b", 0.55f}})
      .m("mouth", "filt.moog", {{"cutoff", 875}, {"cvAmt", 2.4f}, {"track", 0.22f}, {"res", 0.326f}, {"drive", 1.55f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.507f}})
      .c("operator.out", "carrier.tzfm")
      .c("carrier.out", "spectrum.a")
      .c("whistle.out", "spectrum.b")
      .c("spectrum.out", "mouth.in")
      .c("womp.out", "mouth.cv")
      .c("tremor.out", "whistle.fcv")
      .r("tremor.uni", "spectrum.b", 0.23f)
      .r("note.vel", "carrier.index", 0.36f)
      .r("aftertouch.out", "whistle.formant", 0.33f)
      .knob(0, "Womp Range", 0.5f, {{"mouth.cvAmt", 0.20f}})
      .knob(1, "Mid Level", 0.5f, {{"sum.b", 0.36f}});
  v.push_back(maw.done());

  // The ladder does the slow wah while narrow sixteenth-note pulses cut across it.
  auto lock = bass("Pressure Lock", kTriangle, "punch.out", 1.05f, 0.024f, 0.060f);
  lfo(lock, "sweep", Division::QuarterTrip, 0.f, 0.55f, 0.75f);
  rhythm(lock, "cuts", Division::Sixteenth, 8.f, 0x6D, 0.53f);
  lock.m("sync", "osc.sync", {{"oct", 2.f}, {"ratio", 17.f}})
      .m("pd", "osc.pdmorph", {{"oct", 1.f}, {"shape", 0.61f}, {"fine", -6.f}})
      .m("metal", "util.mix", {{"a", 0.51f}, {"b", 0.53f}})
      .m("ladder", "filt.moog", {{"cutoff", 740.f}, {"cvAmt", 2.75f}, {"res", 0.45f},
                                {"drive", 1.5f}, {"comp", 0.4f}, {"quality", kMoogQuality}, {"level", 1.513f}})
      .m("edges", "util.slew", {{"time", 0.024f}, {"mode", 1.f}})
      .m("accent", "util.cv", {{"scale", 0.69f}, {"offset", 0.32f}})
      .m("punch", "util.vca")
      .c("sync.out", "metal.a")
      .c("pd.out", "metal.b")
      .c("metal.out", "ladder.in")
      .c("sweep.out", "ladder.cv")
      .c("cuts.gate", "edges.in")
      .c("edges.out", "accent.in")
      .c("accent.out", "punch.cv")
      .c("ladder.out", "punch.in")
      .r("edges.out", "sync.ratio", 0.008f)
      .r("note.vel", "ladder.res", 0.87f)
      .r("aftertouch.out", "sweep.depth", 0.42f)
      .knob(0, "Ladder Drive", 0.5f, {{"ladder.drive", 0.272f}})
      .knob(1, "Mid Level", 0.5f, {{"sum.b", 0.46f}});
  v.push_back(lock.done());

  // Snap the level of a fixed reverse-sync oscillator to eight points in each bar's rising scan.
  auto shards = bass("Lattice Shards", kSine, "limiter.out", 0.76f, 0.018f, 0.082f);
  lfo(shards, "scan", Division::Whole, 2.f, 0.86f);
  rhythm(shards, "sampleGrid", Division::Sixteenth, 16.f, 0xA92D, 0.67f);
  shards.m("sample", "util.sh")
      .m("edges", "util.slew", {{"time", 0.016f}, {"mode", 1.f}})
      .m("reverse", "osc.revsync", {{"oct", 2.f}, {"ratio", 4.3f}})
      .m("carrier", "osc.basic", {{"oct", 3.f}, {"semi", 3.f}, {"fine", 9.f}})
      // Keep the carrier near the diode threshold so strike velocity changes
      // which parts of the waveform conduct.
      .m("carrierLevel", "util.vca", {{"level", 0.42f}})
      .m("diodes", "shape.ring", {{"bias", 0.07f}, {"gain", 1.6f}})
      .m("grit", "util.mix", {{"a", 0.39f}, {"b", 0.72f}})
      .m("comb", "filt.comb", {{"tune", 24.f}, {"fb", 0.23f}, {"apfb", 0.37f},
                              {"apLen", 0.47f}, {"mix", 0.48f}})
      .m("limiter", "shape.drive", {{"drive", 1.15f}, {"gain", 0.95f}})
      .c("scan.out", "sample.in")
      .c("sampleGrid.trig", "sample.trig")
      .c("sample.out", "edges.in")
      .r("edges.out", "grit.a", 0.20f)
      .c("reverse.out", "diodes.in")
      .c("carrier.out", "carrierLevel.in")
      .c("carrierLevel.out", "diodes.carrier")
      .c("reverse.out", "grit.a")
      .c("diodes.out", "grit.b")
      .c("grit.out", "comb.in")
      .c("comb.out", "limiter.in")
      .r("note.vel", "diodes.bias", 0.80f)
      .r("aftertouch.out", "comb.fb", 0.27f)
      .knob(0, "Comb Mix", 0.5f, {{"comb.mix", 0.48f}})
      .knob(1, "Mid Level", 0.5f, {{"sum.b", 0.34f}});
  v.push_back(shards.done());

  // Alternate a glass spectrum with a frequency-shifted harmonic spectrum.
  // +0.8 dB makes up for the dry level the factory room takes.
  auto tide = bass("Tidal Engine", kTriangle, "alloy.out", 0.80f, 0.062f, 0.107f, -4.2f);
  lfo(tide, "tide", Division::Half, 1.f, 0.38f);
  lfo(tide, "orbit", Division::Eighth, 0.f, 0.97f);
  tide.m("glass", "osc.dsf", {{"oct", 2.f}, {"ratio", 0.85f}, {"bright", 0.55f}})
      .m("prism", "osc.prism", {{"oct", 2.f}, {"focus", 0.46f}, {"spread", 0.50f}})
      .m("shift", "shape.shift", {{"hz", 2.f}, {"cvHz", 1.f}, {"mix", 0.35f}})
      .m("alloy", "util.mix", {{"a", 0.45f}, {"b", 0.50f}})
      .c("glass.out", "alloy.a")
      .c("prism.out", "shift.in")
      .c("shift.out", "alloy.b")
      .c("tide.out", "prism.focus")
      .c("orbit.out", "shift.cv")
      .r("orbit.out", "alloy.a", 0.18f)
      .r("orbit.out", "alloy.b", -0.20f)
      .r("note.vel", "glass.ratio", 0.22f)
      .r("aftertouch.out", "prism.spread", 0.42f)
      .knob(0, "Glass Brightness", 0.5f, {{"glass.bright", 0.40f}})
      .knob(1, "Mid Level", 0.5f, {{"sum.b", 0.35f}});
  v.push_back(tide.done());

  // A five-eighth-note counterphrase shifts under two triplet-swung formants.
  auto choir = bass("Debris Choir", kSine, "choir.out", 0.92f, 0.048f, 0.088f);
  lfo(choir, "syllable", Division::QuarterTrip, 0.f, 0.72f);
  rhythm(choir, "answer", Division::Eighth, 5.f, 0x15, 0.66f);
  choir.m("edges", "util.slew", {{"time", 0.048f}, {"mode", 1.f}})
      .m("throat", "osc.formant", {{"oct", 1.f}, {"formant", 455.f}, {"decay", 0.9926f},
                                 {"track", 0.22f}})
      .m("halo", "osc.formant", {{"oct", 2.f}, {"semi", 7.f}, {"formant", 1250.f}, {"decay", 0.9968f},
                               {"track", 0.28f}})
      .m("texture", "osc.pdmorph", {{"oct", 2.f}, {"shape", 0.27f}})
      .m("choir", "util.mix", {{"a", 0.84f}, {"b", 0.23f}, {"c", 0.16f}})
      .c("answer.gate", "edges.in")
      .c("syllable.out", "throat.fcv")
      .c("throat.out", "choir.a")
      .c("halo.out", "choir.b")
      .c("texture.out", "choir.c")
      .r("edges.out", "halo.formant", 0.26f)
      .r("edges.out", "choir.b", 0.15f)
      .r("note.vel", "throat.decay", 0.68f)
      .r("aftertouch.out", "choir.a", -0.27f)
      .r("aftertouch.out", "choir.b", 0.28f)
      .knob(0, "Grain Air", 0.5f, {{"choir.c", 0.15f}, {"halo.formant", 0.15f}})
      .knob(1, "Mid Level", 0.5f, {{"sum.b", 0.36f}});
  v.push_back(choir.done());

  // PWM phase modulation alternates spectral bursts on a half-note frame.
  auto horizon = bass("Event Horizon", kTriangle, "shadow.out", 0.76f, 0.070f, 0.065f);
  lfo(horizon, "window", Division::Half, 1.f, 0.69f);
  rhythm(horizon, "bursts", Division::ThirtySecond, 16.f, 0x7193, 0.53f);
  horizon.m("edges", "util.slew", {{"time", 0.015f}, {"mode", 1.f}})
      .m("pulse", "osc.bspline", {{"wave", 1.f}, {"oct", 2.f}, {"pw", 0.24f}})
      .m("phase", "osc.fbfm", {{"oct", 2.f}, {"index", 0.50f}, {"fbk", -0.26f}})
      .m("glass", "osc.prism", {{"oct", 1.f}, {"focus", 0.56f}, {"spread", 0.67f}})
      .m("layers", "util.mix", {{"a", 0.58f}, {"b", 0.30f}})
      .m("shadow", "filt.moog", {{"cutoff", 2437.5f}, {"cvAmt", 2.02f}, {"res", 0.275f}, {"drive", 1.05f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.062f}})
      .c("bursts.gate", "edges.in")
      .c("pulse.out", "phase.mod")
      .c("phase.out", "layers.a")
      .c("glass.out", "layers.b")
      .c("layers.out", "shadow.in")
      .c("window.out", "shadow.cv")
      .r("edges.out", "phase.index", 0.29f)
      .r("edges.out", "glass.focus", 0.27f)
      .r("note.vel", "pulse.pw", 0.52f)
      .r("aftertouch.out", "phase.fbk", -0.21f)
      .knob(0, "Phase Depth", 0.5f, {{"phase.index", 0.23f}})
      .knob(1, "Mid Level", 0.5f, {{"sum.b", 0.32f}});
  v.push_back(horizon.done());

  // Velocity selects 3/5/7/9/11 hits per bar; pressure splits the ringing modes.
  auto piston = bass("Null Piston", kSine, "mechanism.out", 0.89f, 0.015f, 0.076f);
  lfo(piston, "servo", Division::EighthTrip, 0.f, 0.41f);
  piston.m("pistons", "seq.gates", {{"div", float(Division::Sixteenth)}, {"len", 0.46f},
                                  {"pattern", 1.f / 7.f}})
      .m("edges", "util.slew", {{"time", 0.017f}, {"mode", 1.f}})
      .m("motor", "osc.pdmorph", {{"oct", 2.f}, {"shape", 0.46f}})
      .m("impact", "osc.noise", {{"tone", 2700.f}, {"level", 0.92f}})
      .m("exciter", "util.vca")
      .m("modePitch", "util.cv", {{"offset", 2.2f}})
      .m("modes", "phys.braid", {{"ratio", 1.73f}, {"t60", 0.12f}, {"couple", 0.004f},
                                {"level", 1.4f}, {"strike", 0.f}})
      .m("limiter", "shape.drive", {{"drive", 1.f}, {"gain", 0.84f}})
      .m("mechanism", "util.mix", {{"a", 0.28f}, {"b", 0.58f}})
      .c("pistons.gate", "edges.in")
      .c("edges.out", "exciter.cv")
      .c("impact.dark", "exciter.in")
      .c("exciter.out", "modes.in")
      .c("note.pitch", "modePitch.in")
      .c("modePitch.out", "modes.pitch")
      .c("servo.out", "motor.shape")
      .c("motor.out", "mechanism.a")
      .c("modes.out", "limiter.in")
      .c("limiter.out", "mechanism.b")
      .r("edges.out", "mechanism.a", 0.16f)
      .r("note.vel", "pistons.pattern", 4.f / 7.f)
      .r("aftertouch.out", "modes.ratio", 0.27f)
      .r("aftertouch.out", "modes.t60", 0.20f)
      .knob(0, "Impact", 0.5f, {{"mechanism.b", 0.46f}})
      .knob(1, "Mid Level", 0.5f, {{"sum.b", 0.32f}});
  v.push_back(piston.done());
}

}  // namespace alembic::presetdetail
