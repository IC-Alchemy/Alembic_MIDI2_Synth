#include "host/preset_builder.h"

namespace alembic::presetdetail {

B pressurePad(const char* name, const char* source, float attack, float release,
              float level, float spread, bool squared) {
  B b(name, "Pressure Pads");
  b.poly(8)
      .m("note", "io.note")
      .m("pressure", "util.cv", {{"scale", kPadScale}, {"offset", kPadOffset}, {"mode", 2.f}})
      .m("env", "env.adsr", {{"a", attack}, {"s", 1.f}, {"r", release}})
      .m("amp", "util.vca", {{"expo", squared ? 1.f : 0.f}})
      .m("voice", "io.voice", {{"level", level}, {"spread", spread}})
      .c("note.press", "pressure.in")
      .c(source, "amp.in")
      .c("pressure.out", "amp.cv")
      .c("amp.out", "voice.in")
      .c("env.env", "voice.level");
  return b;
}

// Delay is shared across voices. The strongest held note steers it, and the
// extra feedback and wet level decay back to their base values on release.
B& pressureEcho(B& b, float feedbackDepth, float wetDepth) {
  return b.m("held", "io.lastnote", {}, true)
      .m("echoPress", "util.cv", {{"scale", kPadScale}, {"offset", kPadOffset}, {"mode", 2.f}}, true)
      .m("echoGlide", "util.slew", {{"time", 0.32f}, {"mode", 1.f}}, true)
      .c("held.press", "echoPress.in")
      .c("echoPress.out", "echoGlide.in")
      .r("echoGlide.out", "delay.fb", feedbackDepth)
      .r("echoGlide.out", "delay.mix", wetDepth);
}

void addPressurePresets(std::vector<Patch>& v) {
  // A glass fundamental gives way to bands of inharmonic light.
  auto opal = pressurePad("Opal Strata", "tones.out", 0.24f, 1.15f, 0.50f, 0.48f);
  opal.m("prism", "osc.prism", {{"focus", 0.08f}, {"spread", 0.42f}})
      .m("glass", "osc.dsf", {{"oct", 1.f}, {"fine", 7.f}, {"ratio", 1.47f}, {"bright", 0.23f}})
      .m("drift", "mod.randcubic", {{"rate", 0.42f}, {"depth", 0.004f}})
      .m("tones", "util.mix", {{"a", 0.72f}, {"b", 0.14f}})
      .m("delay", "fx.delay", {{"sync", 0.f}, {"ms", 335.f}, {"ratio", 1.68f}, {"fb", 0.31f}, {"mix", 0.26f}})
      .m("verb", "fx.dark", {{"decay", 8.5f}, {"damp", 7000.f}, {"lowcut", 155.f}, {"mix", 0.44f}, {"width", 1.32f}})
      .c("drift.out", "glass.fm")
      .c("prism.out", "tones.a")
      .c("glass.out", "tones.b")
      .r("pressure.out", "prism.focus", 0.60f)
      .r("pressure.out", "glass.bright", 0.40f)
      .knob(0, "Refraction", 0.5f, {{"prism.spread", 0.42f}, {"tones.b", 0.10f}})
      .knob(1, "Halo", 0.5f, {{"verb.mix", 0.45f}})
      .out("voice", {"delay", "verb"}, -6.f);
  v.push_back(opal.done());

  // Two breathy formants converge on an open vowel, then smear into tape echoes.
  auto choir = pressurePad("Antenna Choir", "air.out", 0.48f, 1.7f, 0.72f, 0.55f);
  choir.m("alto", "osc.formant", {{"formant", 340.f}, {"decay", 0.9978f}, {"fine", -7.f}})
      .m("soprano", "osc.formant", {{"formant", 1280.f}, {"decay", 0.9972f}, {"fine", 6.f}})
      .m("chest", "osc.basic", {{"wave", 1.f}})
      .m("breath", "mod.randcubic", {{"rate", 0.57f}, {"depth", 0.008f}})
      .m("choir", "util.mix", {{"a", 0.62f}, {"b", 0.39f}, {"c", 0.22f}})
      .m("air", "filt.moog", {{"cutoff", 3312.5f}, {"track", 0.25f}, {"res", 0.224f}, {"drive", 1.27f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.195f}})
      .m("delay", "fx.tape", {{"ms", 516.f}, {"wow", 0.37f}, {"fb", 0.38f}, {"mix", 0.19f}})
      .m("verb", "fx.dark", {{"decay", 10.f}, {"damp", 4250.f}, {"lowcut", 170.f}, {"mix", 0.46f}})
      .c("breath.out", "alto.fm")
      .c("pressure.out", "alto.fcv")
      .c("soprano.out", "choir.b")
      .c("alto.out", "choir.a")
      .c("chest.out", "choir.c")
      .c("choir.out", "air.in")
      .r("pressure.out", "soprano.formant", -0.16f)
      .knob(0, "Upper Voices", 0.5f, {{"choir.b", 0.22f}})
      .knob(1, "Tape Wear", 0.5f, {{"delay.wow", 0.55f}})
      .out("voice", {"delay", "verb"}, -7.f);
  pressureEcho(choir, 0.40f, 0.33f);
  v.push_back(choir.done());

  // Slow pulse-width motion cuts through a detuned string section under the ladder.
  auto velvet = pressurePad("Velvet Orbit", "ladder.out", 0.34f, 0.93f, 0.72f, 0.37f);
  velvet.m("low", "osc.bspline", {{"fine", -7.f}})
      .m("high", "osc.bspline", {{"fine", 7.f}})
      .m("strings", "util.mix", {{"a", 0.17f}, {"b", 0.17f}})
      .c("low.out", "strings.a")
      .c("high.out", "strings.b")
      .m("pulse", "osc.bspline", {{"wave", 1.f}, {"oct", -1.f}, {"pw", 0.42f}})
      .m("sweep", "mod.lfo", {{"rate", 0.19f}, {"depth", 0.22f}, {"spread", 1.f}})
      .m("ensemble", "util.mix", {{"a", 0.73f}, {"b", 0.19f}})
      .m("ladder", "filt.moog", {{"cutoff", 540.f}, {"track", 0.38f}, {"cvAmt", 2.5f}, {"res", 0.34f}, {"comp", 0.25f}, {"quality", kMoogQuality}, {"level", 0.993f}})
      .m("chorus", "fx.chorus", {{"rate", 0.24f}, {"depth", 3.3f}, {"mix", 0.32f}})
      .m("delay", "fx.bbd", {{"ms", 277.f}, {"fb", 0.40f}, {"mix", 0.23f}})
      .m("verb", "fx.dark", {{"decay", 5.6f}, {"damp", 2650.f}, {"mix", 0.34f}})
      .c("sweep.out", "pulse.pwm")
      .c("strings.out", "ensemble.a")
      .c("pulse.out", "ensemble.b")
      .c("ensemble.out", "ladder.in")
      .c("pressure.out", "ladder.cv")
      .r("pressure.out", "high.fine", 0.04f)
      .knob(0, "Silk", 0.5f, {{"ladder.cutoff", 0.24f}})
      .knob(1, "Ensemble", 0.5f, {{"chorus.mix", 0.46f}})
      .out("voice", {"chorus", "delay", "verb"}, -5.f);
  v.push_back(velvet.done());

  // A thin pulse two octaves up bows two coupled metal modes while a sine anchors the pitch.
  auto copper = pressurePad("Copper Rain", "metal.out", 0.16f, 0.8f, 0.50f, 0.58f);
  copper.m("rain", "osc.bspline", {{"wave", 1.f}, {"oct", 2.f}, {"pw", 0.12f}})
      .m("rainLevel", "util.vca", {{"level", 0.55f}})
      .m("braid", "phys.braid", {{"ratio", 2.71f}, {"t60", 1.1f}, {"couple", 0.018f}, {"level", 1.1f}, {"strike", 0.f}})
      .m("pitch", "osc.basic")
      .m("metal", "util.mix", {{"a", 0.78f}, {"b", 0.34f}})
      .m("verb", "fx.dark", {{"decay", 7.6f}, {"damp", 5100.f}, {"lowcut", 190.f}, {"mix", 0.43f}})
      .m("delay", "fx.delay", {{"sync", 0.f}, {"ms", 444.f}, {"ratio", 1.45f}, {"fb", 0.26f}, {"mix", 0.19f}})
      .c("rain.out", "rainLevel.in")
      .c("rainLevel.out", "braid.in")
      .c("braid.out", "metal.a")
      .c("pitch.out", "metal.b")
      .r("pressure.out", "braid.couple", 0.24f)
      .r("pressure.out", "braid.t60", 0.18f)
      .knob(0, "Copper", 0.5f, {{"metal.a", 0.44f}})
      .knob(1, "Resonant Space", 0.5f, {{"verb.mix", 0.40f}})
      .out("voice", {"verb", "delay"}, -6.f);
  pressureEcho(copper, 0.28f, 0.30f);
  v.push_back(copper.done());

  // Through-zero FM adds cold sidebands while a slightly shifted octave beats against the core.
  auto ice = pressurePad("Icebound Signal", "spectrum.out", 0.27f, 1.35f, 0.55f, 0.46f, true);
  ice.m("modulator", "osc.basic", {{"oct", 1.f}, {"semi", 7.f}, {"fine", -8.f}})
      .m("carrier", "osc.tzfm", {{"index", 0.15f}})
      .m("octave", "osc.basic", {{"oct", 1.f}})
      .m("shift", "shape.shift", {{"hz", -2.7f}, {"mix", 1.f}})
      .m("swim", "mod.lfo", {{"rate", 0.15f}, {"depth", 0.28f}, {"spread", 1.f}})
      .m("spectrum", "util.mix", {{"a", 0.68f}, {"b", 0.17f}})
      .m("diffuse", "fx.diffuse", {{"size", 0.71f}, {"mix", 0.36f}})
      .m("delay", "fx.delay", {{"sync", 0.f}, {"ms", 607.f}, {"ratio", 0.76f}, {"fb", 0.51f}, {"mix", 0.29f}})
      .m("verb", "fx.dark", {{"decay", 12.f}, {"damp", 6300.f}, {"lowcut", 230.f}, {"mix", 0.48f}, {"width", 1.4f}})
      .c("modulator.out", "carrier.tzfm")
      .c("octave.out", "shift.in")
      .c("carrier.out", "spectrum.a")
      .c("shift.out", "spectrum.b")
      .c("swim.out", "voice.pan")
      .r("pressure.out", "carrier.index", 0.25f)
      .knob(0, "Sidebands", 0.5f, {{"spectrum.b", 0.14f}})
      .knob(1, "Ice Cavern", 0.5f, {{"verb.mix", 0.47f}})
      .out("voice", {"diffuse", "delay", "verb"}, -5.f);
  v.push_back(ice.done());

  // A wandering sine and an octave of a filtered pulse gradually acquire a rough edge.
  auto ash = pressurePad("Ash Breathing", "body.out", 0.58f, 1.6f, 0.58f, 0.36f);
  ash.m("ember", "osc.chaos", {{"chaos", 0.20f}})
      .m("air", "osc.bspline", {{"wave", 1.f}, {"oct", 1.f}, {"pw", 0.3f}})
      .m("band", "filt.svf", {{"cutoff", 520.f}, {"track", 0.85f}, {"cvAmt", 1.2f}, {"res", 0.74f}})
      .m("waver", "mod.hesitate", {{"rate", 0.91f}, {"linger", 0.64f}, {"depth", 0.14f}})
      .m("body", "util.mix", {{"a", 0.61f}, {"b", 0.3f}})
      .m("delay", "fx.tape", {{"ms", 735.f}, {"wow", 0.70f}, {"fb", 0.49f}, {"mix", 0.31f}})
      .m("verb", "fx.dark", {{"decay", 9.f}, {"damp", 2700.f}, {"lowcut", 125.f}, {"mix", 0.49f}, {"mdepth", 0.72f}})
      .c("air.out", "band.in")
      .c("waver.out", "band.cv")
      .c("ember.out", "body.a")
      .c("band.bp", "body.b")
      .r("pressure.out", "ember.chaos", 0.24f)
      .r("pressure.out", "band.cutoff", 0.15f)
      .knob(0, "Ash", 0.5f, {{"body.b", 0.22f}})
      .knob(1, "Tape Drift", 0.5f, {{"delay.wow", 0.50f}})
      .out("voice", {"delay", "verb"}, -6.f);
  v.push_back(ash.done());

  // Asymmetric reverse-sync pulses drift across the stereo field and scatter into grains.
  auto paper = pressurePad("Paper Satellites", "paper.out", 0.20f, 0.88f, 0.52f, 0.34f, true);
  paper.m("reverse", "osc.revsync", {{"ratio", 1.7f}})
      .m("orbit", "mod.lfo", {{"rate", 0.34f}, {"shape", 1.f}, {"depth", 0.48f}, {"spread", 1.f}})
      .m("fiber", "osc.pdmorph", {{"fine", -9.f}, {"shape", 0.17f}})
      .m("layers", "util.mix", {{"a", 0.43f}, {"b", 0.47f}})
      .m("paper", "filt.moog", {{"cutoff", 2187.5f}, {"track", 0.35f}, {"res", 0.255f}, {"drive", 1.38f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.286f}})
      .m("grains", "fx.grain", {{"spread", 0.67f}, {"mix", 0.52f}})
      .m("delay", "fx.bbd", {{"ms", 389.f}, {"fb", 0.22f}, {"mix", 0.22f}})
      .m("verb", "fx.dark", {{"decay", 7.1f}, {"damp", 5000.f}, {"lowcut", 170.f}, {"mix", 0.41f}})
      .c("orbit.out", "reverse.ratio")
      .c("orbit.out", "voice.pan")
      .c("reverse.out", "layers.a")
      .c("fiber.out", "layers.b")
      .c("layers.out", "paper.in")
      .r("pressure.out", "fiber.shape", 0.42f)
      .knob(0, "Paper Grain", 0.5f, {{"grains.mix", 0.50f}})
      .knob(1, "Orbit", 0.5f, {{"orbit.rate", 0.24f}})
      .out("voice", {"grains", "delay", "verb"}, -6.f);
  pressureEcho(paper, 0.59f, 0.34f);
  v.push_back(paper.done());

  // An octave-down core balances a ring-modulated fifth and an allpass bloom.
  auto umbra = pressurePad("Umbra Tide", "lowpass.out", 0.68f, 1.9f, 0.52f, 0.31f);
  umbra.m("sub", "osc.basic", {{"oct", -1.f}, {"wave", 1.f}})
      .m("moon", "osc.basic", {{"wave", 1.f}})
      .m("fifth", "osc.basic", {{"semi", 7.f}, {"fine", 4.f}})
      .m("ring", "shape.ring", {{"bias", 0.24f}, {"gain", 0.92f}})
      .m("tide", "util.mix", {{"a", 0.65f}, {"b", 0.33f}, {"c", 0.21f}})
      .m("lowpass", "filt.moog", {{"cutoff", 1025}, {"cvAmt", 1.3f}, {"track", 0.6f}, {"res", 0.296f}, {"drive", 1.43f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.304f}})
      .m("swarm", "fx.swarm", {{"color", 0.36f}, {"regen", 0.69f}, {"mix", 0.32f}})
      .m("delay", "fx.delay", {{"sync", 0.f}, {"ms", 675.f}, {"ratio", 1.32f}, {"fb", 0.47f}, {"mix", 0.35f}})
      .m("verb", "fx.dark", {{"decay", 11.f}, {"damp", 3300.f}, {"lowcut", 105.f}, {"mix", 0.48f}, {"width", 1.28f}})
      .c("moon.out", "ring.in")
      .c("fifth.out", "ring.carrier")
      .c("sub.out", "tide.a")
      .c("ring.out", "tide.b")
      .c("moon.out", "tide.c")
      .c("tide.out", "lowpass.in")
      .c("pressure.out", "lowpass.cv")
      .r("pressure.out", "ring.bias", 0.26f)
      .r("pressure.out", "tide.b", 0.15f)
      .knob(0, "Depth", 0.5f, {{"tide.a", 0.44f}})
      .knob(1, "Undertow", 0.5f, {{"swarm.mix", 0.45f}})
      .out("voice", {"swarm", "delay", "verb"}, -7.f);
  v.push_back(umbra.done());
}

}  // namespace alembic::presetdetail
