#include "host/preset_builder.h"

namespace alembic::presetdetail {

void addDspRecipePresets(std::vector<Patch>& v) {
  constexpr const char* category = "DSP Recipes";
  constexpr float fdn8 = 1.f;

  // Keys: downward partials behind a clear fundamental, with uneven stereo repeats.
  B porcelain("Porcelain Register", category);
  porcelain.poly(8)
      .m("note", "io.note")
      .m("glass", "osc.dsf", {{"spectrum", 1.f}, {"ratio", 1.5f}, {"bright", 0.61f}, {"oct", 1.f}})
      .m("body", "osc.basic", {{"wave", 0.f}})
      .m("mix", "util.mix", {{"a", 0.75f}, {"b", 0.44f}})
      .m("env", "env.adsr", {{"a", 0.006f}, {"d", 1.2f}, {"s", 0.27f}, {"r", 0.44f}, {"velAmt", 0.64f}, {"slope", 0.32f}})
      .m("voice", "io.voice", {{"level", 0.48f}, {"spread", 0.36f}})
      .m("echo", "fx.delay", {{"sync", 0.f}, {"ms", 230.f}, {"ratio", 1.54f}, {"fb", 0.45f}, {"mix", 0.28f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 2.1f}, {"damp", 7800.f}, {"lowcut", 135.f},
                            {"bassdecay", 0.49f}, {"trebledecay", 0.83f}, {"mix", 0.23f}, {"width", 1.12f}})
      .c("glass.out", "mix.a").c("body.out", "mix.b")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.19f)
      .r("note.press", "glass.bright", 0.13f)
      .knob(0, "Porcelain", 0.5f, {{"glass.bright", 0.23f}, {"glass.ratio", 0.04f}})
      .knob(1, "Room", 0.45f, {{"verb.mix", 0.24f}})
      .out("voice", {"echo", "verb"}, -5.f);
  v.push_back(porcelain.done());

  // A narrow band-limited pulse opens the diode filter only as the key strikes.
  B clav("Ribbon Clav", category);
  clav.poly(7)
      .m("note", "io.note")
      .m("reed", "osc.basic", {{"wave", 3.f}, {"quality", 1.f}, {"pw", 0.17f}})
      .m("env", "env.adsr", {{"a", 0.003f}, {"d", 0.35f}, {"s", 0.18f}, {"r", 0.09f}, {"velAmt", 0.57f}, {"slope", 0.43f}})
      .m("diode", "filt.diode", {{"range", 1.f}, {"cutoff", 1040.f}, {"cvAmt", 2.9f}, {"track", 0.45f}, {"res", 0.48f}})
      .m("dc", "filt.onepole", {{"cutoff", 125.f}})
      .m("voice", "io.voice", {{"level", 0.49f}, {"spread", 0.17f}})
      .m("echo", "fx.bbd", {{"ms", 326.f}, {"fb", 0.23f}, {"mix", 0.17f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 0.72f}, {"damp", 4300.f}, {"lowcut", 210.f},
                            {"bassdecay", 0.38f}, {"trebledecay", 0.48f}, {"mix", 0.11f}, {"width", 0.78f}})
      .c("reed.out", "diode.in").c("env.env", "diode.cv").c("diode.out", "dc.in")
      .c("dc.hp", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.16f)
      .r("note.press", "diode.cutoff", 0.12f)
      .knob(0, "Strike", 0.55f, {{"env.slope", 0.28f}, {"diode.cvAmt", 0.13f}})
      .knob(1, "Ribbon Width", 0.45f, {{"reed.pw", 0.22f}})
      .out("voice", {"echo", "verb"}, -5.f);
  v.push_back(clav.done());

  // An inharmonic hammer fades against a held fundamental and fractional early taps.
  B hammer("Nickel Hammer", category);
  hammer.poly(8)
      .m("note", "io.note")
      .m("tine", "osc.dsf", {{"ratio", 2.73f}, {"bright", 0.68f}, {"oct", 1.f}})
      .m("body", "osc.basic", {{"wave", 1.f}})
      .m("strike", "env.adsr", {{"a", 0.002f}, {"d", 0.19f}, {"s", 0.f}, {"r", 0.08f}, {"velAmt", 0.74f}, {"slope", 0.63f}})
      .m("amp", "util.vca", {{"level", 0.8f}})
      .m("mix", "util.mix", {{"a", 0.78f}, {"b", 0.51f}})
      .m("env", "env.adsr", {{"a", 0.005f}, {"d", 1.38f}, {"s", 0.2f}, {"r", 0.36f}, {"velAmt", 0.53f}, {"slope", 0.42f}})
      .m("voice", "io.voice", {{"level", 0.41f}, {"spread", 0.31f}})
      .m("early", "fx.diffuse", {{"size", 0.44f}, {"mix", 0.26f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 1.65f}, {"damp", 3900.f}, {"lowcut", 180.f},
                            {"bassdecay", 0.42f}, {"trebledecay", 0.91f}, {"mix", 0.18f}, {"width", 1.26f}})
      .c("tine.out", "amp.in").c("strike.env", "amp.cv").c("amp.out", "mix.a")
      .c("body.out", "mix.b").c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.12f)
      .r("note.vel", "strike.slope", 0.11f)
      .r("note.vel", "tine.bright", 0.18f)
      .knob(0, "Hammer", 0.45f, {{"mix.a", 0.26f}, {"strike.d", 0.16f}})
      .knob(1, "Reflections", 0.4f, {{"early.size", 0.28f}, {"early.mix", 0.31f}})
      .out("voice", {"early", "verb"}, -5.f);
  v.push_back(hammer.done());

  // Bass: an envelope sweeps the extended diode past its old cutoff ceiling.
  B milled("Milled Sub Bass", category);
  milled.poly(1).mode(VoiceMode::Legato).glide(0.046f)
      .m("note", "io.note")
      .m("saw", "osc.basic", {{"wave", 2.f}, {"quality", 1.f}, {"oct", -1.f}})
      .m("sub", "shape.octdown", {{"mix", 0.24f}})
      .m("pluck", "env.adsr", {{"a", 0.003f}, {"d", 0.28f}, {"s", 0.16f}, {"r", 0.14f}, {"velAmt", 0.42f}, {"slope", 0.38f}})
      .m("diode", "filt.diode", {{"range", 1.f}, {"cutoff", 360.f}, {"cvAmt", 4.45f}, {"track", 0.22f}, {"res", 0.59f}})
      .m("env", "env.adsr", {{"a", 0.004f}, {"d", 0.29f}, {"s", 0.71f}, {"r", 0.14f}, {"velAmt", 0.34f}, {"slope", 0.25f}})
      .m("voice", "io.voice", {{"level", 0.87f}, {"spread", 0.f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 0.58f}, {"damp", 2800.f}, {"lowcut", 290.f},
                            {"bassdecay", 0.21f}, {"trebledecay", 0.58f}, {"mix", 0.08f}, {"width", 0.83f}})
      .c("saw.out", "sub.in").c("sub.out", "diode.in").c("pluck.env", "diode.cv")
      .c("diode.out", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.18f)
      .r("note.timbre", "pluck.slope", -0.19f)
      .r("note.press", "diode.cutoff", 0.16f)
      .knob(0, "Bite", 0.45f, {{"diode.cutoff", 0.29f}, {"diode.res", 0.22f}})
      .knob(1, "Sub Blend", 0.5f, {{"sub.mix", 0.32f}})
      .out("voice", {"verb"}, -4.f);
  v.push_back(milled.done());

  // Negative comb feedback colours a lower-sideband reed over a centred sine.
  B vacuum("Vacuum Reed Bass", category);
  vacuum.poly(1).mode(VoiceMode::Mono)
      .m("note", "io.note")
      .m("reed", "osc.dsf", {{"spectrum", 1.f}, {"ratio", 2.f}, {"bright", 0.57f}})
      .m("sub", "osc.basic", {{"wave", 0.f}, {"oct", -1.f}})
      .m("comb", "filt.comb", {{"tune", 12.f}, {"fb", -0.47f}, {"apfb", 0.25f}, {"mix", 0.37f}})
      .m("mix", "util.mix", {{"a", 0.72f}, {"b", 0.46f}})
      .m("env", "env.adsr", {{"a", 0.013f}, {"d", 0.39f}, {"s", 0.68f}, {"r", 0.21f}, {"velAmt", 0.41f}, {"slope", -0.32f}})
      .m("voice", "io.voice", {{"level", 0.82f}, {"spread", 0.f}})
      .m("echo", "fx.tape", {{"ms", 108.f}, {"wow", 0.21f}, {"fb", 0.16f}, {"mix", 0.13f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 1.26f}, {"damp", 3200.f}, {"lowcut", 240.f},
                            {"bassdecay", 0.29f}, {"trebledecay", 0.62f}, {"mix", 0.12f}, {"width", 0.94f}})
      .c("reed.out", "comb.in").c("comb.out", "mix.a").c("sub.out", "mix.b")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.22f)
      .r("note.press", "reed.bright", 0.18f)
      .knob(0, "Hollow", 0.45f, {{"comb.mix", 0.3f}, {"comb.fb", -0.18f}})
      .knob(1, "Rubber", 0.5f, {{"env.slope", -0.28f}})
      .out("voice", {"echo", "verb"}, -4.f);
  v.push_back(vacuum.done());

  // Leads: reverse sync bends against a stable core; pressure increases the bend.
  B mercury("Mercury Bend Lead", category);
  mercury.poly(1).mode(VoiceMode::Legato).glide(0.055f).bend(7.f).tempo(108.f)
      .m("note", "io.note")
      .m("sync", "osc.revsync", {{"ratio", 1.9f}, {"fmAmt", 0.06f}})
      .m("core", "osc.basic", {{"wave", 1.f}})
      .m("vib", "mod.lfo", {{"rate", 5.4f}, {"depth", 0.09f}})
      .m("mix", "util.mix", {{"a", 0.69f}, {"b", 0.31f}})
      .m("tone", "filt.biquad", {{"cutoff", 2400.f}, {"q", 1.04f}, {"track", 0.42f}})
      .m("env", "env.adsr", {{"a", 0.021f}, {"d", 0.48f}, {"s", 0.73f}, {"r", 0.28f}, {"velAmt", 0.39f}, {"slope", -0.37f}})
      .m("voice", "io.voice", {{"level", 0.78f}, {"spread", 0.f}})
      .m("echo", "fx.delay", {{"sync", 1.f}, {"div", 5.f}, {"ratio", 1.5f}, {"fb", 0.36f}, {"mix", 0.23f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 2.45f}, {"damp", 5550.f}, {"lowcut", 160.f},
                            {"bassdecay", 0.44f}, {"trebledecay", 0.65f}, {"mix", 0.2f}, {"width", 1.31f}})
      .c("vib.out", "sync.fm").c("sync.out", "mix.a").c("core.out", "mix.b")
      .c("mix.out", "tone.in").c("tone.out", "voice.in").c("env.env", "voice.level")
      .r("note.press", "env.slope", 0.25f)
      .r("note.press", "sync.ratio", 0.035f)
      .knob(0, "Mercury", 0.5f, {{"sync.ratio", 0.09f}, {"tone.cutoff", 0.2f}})
      .knob(1, "Repeats", 0.45f, {{"echo.mix", 0.27f}, {"echo.fb", 0.16f}})
      .out("voice", {"echo", "verb"}, -5.f);
  v.push_back(mercury.done());

  // A pressure-brightened pulse crosses the extended diode into worn tape.
  B canary("Canary Wire Lead", category);
  canary.poly(1).mode(VoiceMode::Mono).glide(0.024f).bend(5.f)
      .m("note", "io.note")
      .m("wire", "osc.basic", {{"wave", 3.f}, {"quality", 1.f}, {"pw", 0.34f}})
      .m("flutter", "mod.lfo", {{"rate", 2.7f}, {"depth", 0.12f}, {"shape", 1.f}})
      .m("diode", "filt.diode", {{"range", 1.f}, {"cutoff", 6700.f}, {"res", 0.3f}, {"track", 0.3f}})
      .m("env", "env.adsr", {{"a", 0.027f}, {"d", 0.34f}, {"s", 0.61f}, {"r", 0.19f}, {"velAmt", 0.48f}, {"slope", -0.24f}})
      .m("voice", "io.voice", {{"level", 0.55f}, {"spread", 0.f}})
      .m("echo", "fx.tape", {{"ms", 369.f}, {"wow", 0.58f}, {"fb", 0.37f}, {"mix", 0.25f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 1.82f}, {"damp", 4700.f}, {"lowcut", 225.f},
                            {"bassdecay", 0.57f}, {"trebledecay", 0.52f}, {"mix", 0.2f}, {"width", 1.03f}})
      .c("flutter.out", "wire.pwm").c("flutter.out", "env.slope")
      .c("wire.out", "diode.in").c("diode.out", "voice.in").c("env.env", "voice.level")
      .r("note.press", "diode.cutoff", 0.1f)
      .knob(0, "Wire Width", 0.5f, {{"wire.pw", 0.31f}})
      .knob(1, "Tape Wear", 0.5f, {{"echo.wow", 0.14f}, {"echo.mix", 0.26f}})
      .out("voice", {"echo", "verb"}, -6.f);
  v.push_back(canary.done());

  // Pads: six moving partials over a quiet octave, with independent per-voice motion.
  B aperture("Soft Aperture Pad", category);
  aperture.poly(7)
      .m("note", "io.note")
      .m("prism", "osc.prism", {{"focus", 0.29f}, {"spread", 0.45f}})
      .m("floor", "osc.basic", {{"wave", 0.f}, {"oct", -1.f}})
      .m("sweep", "mod.lfo", {{"rate", 0.22f}, {"depth", 0.22f}, {"spread", 0.74f}})
      .m("mix", "util.mix", {{"a", 0.76f}, {"b", 0.22f}})
      .m("env", "env.adsr", {{"a", 0.63f}, {"d", 1.55f}, {"s", 0.78f}, {"r", 1.81f}, {"velAmt", 0.26f}, {"slope", -0.63f}})
      .m("voice", "io.voice", {{"level", 0.51f}, {"spread", 0.58f}})
      .m("chorus", "fx.chorus", {{"rate", 0.27f}, {"depth", 2.8f}, {"mix", 0.29f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 6.9f}, {"damp", 6600.f}, {"lowcut", 148.f}, {"diff", 0.83f},
                            {"bassdecay", 0.48f}, {"trebledecay", 0.71f}, {"mdepth", 0.44f}, {"mix", 0.38f}, {"width", 1.35f}})
      .c("prism.out", "mix.a").c("floor.out", "mix.b").c("sweep.out", "env.slope")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("sweep.out", "prism.focus", 0.28f)
      .r("note.press", "prism.focus", 0.27f)
      .knob(0, "Aperture", 0.5f, {{"prism.spread", 0.43f}, {"env.slope", 0.14f}})
      .knob(1, "Wash", 0.5f, {{"verb.mix", 0.38f}, {"verb.decay", 0.18f}})
      .out("voice", {"chorus", "verb"}, -6.f);
  v.push_back(aperture.done());

  // Formant shift moves the throat independently of the vowel. Pressure opens both.
  B choir("Smoked Choir Pad", category);
  choir.poly(6)
      .m("note", "io.note")
      .m("breath", "osc.formant", {{"formant", 780.f}, {"decay", 0.9974f}, {"track", 0.25f}})
      .m("saw", "osc.basic", {{"wave", 2.f}, {"quality", 1.f}, {"fine", 5.f}})
      .m("throat", "filt.vowel", {{"vowel", 2.4f}, {"shift", -5.f}, {"gain", 0.37f}})
      .m("mix", "util.mix", {{"a", 0.57f}, {"b", 0.68f}})
      .m("env", "env.adsr", {{"a", 0.43f}, {"d", 1.2f}, {"s", 0.82f}, {"r", 1.58f}, {"velAmt", 0.28f}, {"slope", -0.58f}})
      .m("voice", "io.voice", {{"level", 0.45f}, {"spread", 0.47f}})
      .m("echo", "fx.tape", {{"ms", 530.f}, {"wow", 0.39f}, {"fb", 0.34f}, {"mix", 0.22f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 7.8f}, {"damp", 3150.f}, {"lowcut", 175.f}, {"diff", 0.94f},
                            {"bassdecay", 0.62f}, {"trebledecay", 0.32f}, {"mdepth", 0.52f}, {"mrate", 0.24f},
                            {"mix", 0.4f}, {"width", 1.29f}})
      .c("breath.out", "mix.a").c("saw.out", "throat.in").c("throat.out", "mix.b")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.press", "env.slope", 0.31f)
      .r("note.press", "throat.vowel", -0.27f)
      .r("note.press", "throat.shift", 0.2f)
      .knob(0, "Throat", 0.4f, {{"throat.shift", 0.4f}, {"breath.formant", 0.2f}})
      .knob(1, "Smoke", 0.5f, {{"verb.mix", 0.31f}, {"verb.damp", -0.26f}})
      .out("voice", {"echo", "verb"}, -6.f);
  v.push_back(choir.done());

  // A pair of inharmonic sideband series fans out into fractional cloud taps.
  B violet("Violet Static Pad", category);
  violet.poly(6)
      .m("note", "io.note")
      .m("lower", "osc.dsf", {{"spectrum", 1.f}, {"ratio", 2.13f}, {"bright", 0.62f}, {"fine", -6.f}})
      .m("upper", "osc.dsf", {{"ratio", 1.79f}, {"bright", 0.49f}, {"fine", 8.f}})
      .m("drift", "mod.randcubic", {{"rate", 0.41f}, {"depth", 0.18f}})
      .m("mix", "util.mix", {{"a", 0.53f}, {"b", 0.63f}})
      .m("env", "env.adsr", {{"a", 0.32f}, {"d", 1.6f}, {"s", 0.72f}, {"r", 1.41f}, {"velAmt", 0.34f}, {"slope", -0.41f}})
      .m("voice", "io.voice", {{"level", 0.54f}, {"spread", 0.62f}})
      .m("cloud", "fx.grain", {{"spread", 0.51f}, {"mix", 0.24f}})
      .m("echo", "fx.bbd", {{"ms", 402.f}, {"fb", 0.31f}, {"mix", 0.19f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 5.4f}, {"damp", 5800.f}, {"lowcut", 205.f}, {"diff", 0.69f},
                            {"bassdecay", 0.32f}, {"trebledecay", 0.81f}, {"mdepth", 0.63f}, {"mix", 0.31f}, {"width", 1.46f}})
      .c("lower.out", "mix.a").c("upper.out", "mix.b").c("drift.out", "env.slope")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.press", "upper.bright", 0.18f)
      .r("drift.out", "voice.pan", 0.33f)
      .knob(0, "Static", 0.5f, {{"cloud.mix", 0.37f}, {"cloud.spread", 0.43f}})
      .knob(1, "Exposure", 0.45f, {{"env.slope", 0.3f}, {"lower.bright", -0.18f}})
      .out("voice", {"cloud", "echo", "verb"}, -6.f);
  v.push_back(violet.done());

  // Physical: a plucked course excites a tension-sensitive body in parallel.
  B bridge("Sprung Bridge", category);
  bridge.poly(6)
      .m("note", "io.note")
      .m("course", "phys.string", {{"t60", 2.45f}, {"bright", 0.61f}, {"pick", 0.14f}, {"hard", 0.56f},
                                  {"stiff", 0.19f}, {"detune", 5.4f}, {"level", 0.75f}, {"mute", 0.29f}})
      .m("body", "phys.tension", {{"damp", 0.016f}, {"stretch", 0.092f}, {"level", 0.72f}, {"strike", 0.f}})
      .m("mix", "util.mix", {{"a", 0.78f}, {"b", 0.31f}})
      .m("env", "env.adsr", {{"a", 0.003f}, {"d", 1.18f}, {"s", 0.47f}, {"r", 0.37f}, {"velAmt", 0.23f}, {"slope", 0.28f}})
      .m("voice", "io.voice", {{"level", 0.66f}, {"spread", 0.4f}})
      .m("early", "fx.diffuse", {{"size", 0.34f}, {"mix", 0.19f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 1.72f}, {"damp", 4200.f}, {"lowcut", 132.f},
                            {"bassdecay", 0.74f}, {"trebledecay", 0.51f}, {"mix", 0.19f}, {"width", 0.98f}})
      .c("course.out", "body.in").c("course.out", "mix.a").c("body.out", "mix.b")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.17f)
      .r("note.press", "body.stretch", 0.27f)
      .knob(0, "Bridge", 0.4f, {{"mix.b", 0.28f}, {"body.stretch", 0.37f}})
      .knob(1, "Pick Position", 0.43f, {{"course.pick", 0.32f}})
      .out("voice", {"early", "verb"}, -5.f);
  v.push_back(bridge.done());

  // A short pulse-struck string supplies the strike; the coupled resonators ring off-pitch.
  B ceramic("Ceramic Tines", category);
  ceramic.poly(7)
      .m("note", "io.note")
      .m("stick", "phys.eks", {{"excite", 2.f}, {"tone", 0.25f}, {"pick", 0.14f}, {"decay", 0.9967f}, {"bright", 0.64f},
                               {"bodyHz", 290.f}, {"body", 0.42f}, {"symLevel", 0.12f}, {"level", 0.83f}})
      .m("modes", "phys.braid", {{"ratio", 2.71f}, {"t60", 1.22f}, {"couple", 0.009f}, {"level", 0.88f}, {"strike", 0.f}})
      .m("mix", "util.mix", {{"a", 0.82f}, {"b", 0.41f}})
      .m("env", "env.adsr", {{"a", 0.002f}, {"d", 1.34f}, {"s", 0.29f}, {"r", 0.49f}, {"velAmt", 0.17f}, {"slope", 0.24f}})
      .m("voice", "io.voice", {{"level", 0.71f}, {"spread", 0.43f}})
      .m("echo", "fx.delay", {{"sync", 0.f}, {"ms", 280.f}, {"ratio", 0.72f}, {"fb", 0.25f}, {"mix", 0.17f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 3.25f}, {"damp", 7100.f}, {"lowcut", 185.f},
                            {"bassdecay", 0.52f}, {"trebledecay", 0.79f}, {"mix", 0.27f}, {"width", 1.28f}})
      .c("stick.out", "modes.in").c("stick.out", "mix.a").c("modes.out", "mix.b")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.18f)
      .r("note.press", "modes.couple", 0.15f)
      .knob(0, "Ringing Clay", 0.45f, {{"mix.b", 0.38f}, {"modes.t60", 0.18f}})
      .knob(1, "Gallery", 0.45f, {{"verb.mix", 0.31f}, {"echo.mix", 0.19f}})
      .out("voice", {"echo", "verb"}, -5.f);
  v.push_back(ceramic.done());

  // Drums: a ring-modulated reverse-sync edge lifts the top of a filtered noise hit.
  B rivet("Rivet Hat", category);
  rivet.poly(5)
      .m("note", "io.note")
      .m("noise", "osc.noise", {{"tone", 5650.f}, {"level", 0.83f}})
      .m("metal", "osc.revsync", {{"oct", 3.f}, {"ratio", 3.4f}})
      .m("ring", "shape.ring", {{"bias", 0.17f}, {"gain", 1.1f}})
      .m("mix", "util.mix", {{"a", 0.68f}, {"b", 0.42f}})
      .m("edge", "filt.svf", {{"cutoff", 4800.f}, {"track", 0.18f}, {"res", 0.35f}})
      .m("env", "env.adsr", {{"a", 0.002f}, {"d", 0.21f}, {"s", 0.f}, {"r", 0.09f}, {"velAmt", 0.72f}, {"slope", 0.46f}})
      .m("voice", "io.voice", {{"level", 0.73f}, {"spread", 0.3f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 0.91f}, {"damp", 9100.f}, {"lowcut", 390.f},
                            {"bassdecay", 0.29f}, {"trebledecay", 0.74f}, {"mix", 0.2f}, {"width", 1.13f}})
      .c("noise.dark", "ring.in").c("metal.out", "ring.carrier").c("noise.white", "mix.a").c("ring.out", "mix.b")
      .c("mix.out", "edge.in").c("edge.bp", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.18f)
      .r("note.vel", "edge.cutoff", 0.09f)
      .knob(0, "Open Hat", 0.45f, {{"env.d", 0.27f}, {"env.r", 0.17f}, {"env.slope", -0.25f}})
      .knob(1, "Rivets", 0.5f, {{"mix.b", 0.33f}, {"ring.bias", 0.18f}})
      .out("voice", {"verb"}, -5.f);
  v.push_back(rivet.done());

  // The tension model adds a pitched knock to a short downward sweep.
  B mallet("Rubber Mallet Drum", category);
  mallet.poly(5)
      .m("note", "io.note")
      .m("body", "osc.basic", {{"wave", 0.f}, {"oct", -1.f}, {"fmAmt", 0.87f}})
      .m("bend", "env.adsr", {{"a", 0.001f}, {"d", 0.085f}, {"s", 0.f}, {"r", 0.06f}, {"velAmt", 0.55f}, {"slope", 0.62f}})
      .m("knock", "phys.tension", {{"damp", 0.035f}, {"stretch", 0.18f}, {"level", 1.12f}})
      .m("mix", "util.mix", {{"a", 0.61f}, {"b", 0.63f}})
      .m("env", "env.adsr", {{"a", 0.003f}, {"d", 0.43f}, {"s", 0.f}, {"r", 0.13f}, {"velAmt", 0.66f}, {"slope", 0.39f}})
      .m("voice", "io.voice", {{"level", 0.71f}, {"spread", 0.15f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 1.13f}, {"damp", 3900.f}, {"lowcut", 150.f},
                            {"bassdecay", 0.63f}, {"trebledecay", 0.46f}, {"mix", 0.18f}, {"width", 1.03f}})
      .c("bend.env", "body.fm").c("body.out", "mix.a").c("knock.out", "mix.b")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.vel", "env.slope", 0.23f)
      .r("note.vel", "bend.slope", 0.12f)
      .r("note.vel", "knock.stretch", 0.13f)
      .knob(0, "Thump", 0.48f, {{"body.fmAmt", 0.25f}, {"bend.d", 0.19f}})
      .knob(1, "Knock", 0.4f, {{"mix.b", 0.34f}, {"knock.damp", -0.22f}})
      .out("voice", {"verb"}, -5.f);
  v.push_back(mallet.done());

  // Experimental: the analytic shift drifts in Hz, not in semitones, over reverse sync.
  B offset("Offset Machine", category);
  offset.poly(5).tempo(96.f)
      .m("note", "io.note")
      .m("rotor", "osc.revsync", {{"ratio", 2.33f}})
      .m("anchor", "osc.basic", {{"wave", 1.f}})
      .m("wander", "mod.lorenz", {{"rate", 0.00031f}}, true)
      .m("shift", "shape.shift", {{"hz", -4.5f}, {"cvHz", 9.f}, {"mix", 0.48f}})
      .m("mix", "util.mix", {{"a", 0.56f}, {"b", 0.36f}})
      .m("env", "env.adsr", {{"a", 0.061f}, {"d", 0.68f}, {"s", 0.63f}, {"r", 0.64f}, {"velAmt", 0.41f}, {"slope", -0.35f}})
      .m("voice", "io.voice", {{"level", 0.46f}, {"spread", 0.41f}})
      .m("echo", "fx.delay", {{"sync", 1.f}, {"div", 4.f}, {"ratio", 0.75f}, {"fb", -0.31f}, {"mix", 0.26f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 4.7f}, {"damp", 6100.f}, {"lowcut", 214.f}, {"diff", 0.64f},
                            {"bassdecay", 0.4f}, {"trebledecay", 0.75f}, {"mdepth", 0.58f}, {"mix", 0.29f}, {"width", 1.4f}})
      .c("rotor.out", "shift.in").c("wander.x", "shift.cv").c("shift.out", "mix.a").c("anchor.out", "mix.b")
      .c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("wander.y", "env.slope", 0.095f)
      .r("note.press", "shift.mix", 0.26f)
      .knob(0, "Sideband", 0.5f, {{"shift.mix", 0.38f}, {"shift.cvHz", 0.007f}})
      .knob(1, "Negative Echo", 0.45f, {{"echo.mix", 0.31f}, {"echo.fb", -0.18f}})
      .out("voice", {"echo", "verb"}, -6.f);
  v.push_back(offset.done());

  // Memory fold and an allpass swarm colour the drifting upper voice, not the sub.
  B fault("Fault Chorus", category);
  fault.poly(5)
      .m("note", "io.note")
      .m("fault", "osc.chaos", {{"chaos", 0.38f}, {"oct", 1.f}})
      .m("floor", "osc.basic", {{"wave", 1.f}, {"oct", -1.f}})
      .m("fold", "shape.fold", {{"drive", 2.14f}, {"memory", 0.39f}, {"tau", 0.045f}})
      .m("swim", "mod.hesitate", {{"rate", 0.71f}, {"linger", 0.67f}, {"depth", 0.19f}})
      .m("mix", "util.mix", {{"a", 0.46f}, {"b", 0.4f}})
      .m("env", "env.adsr", {{"a", 0.16f}, {"d", 0.91f}, {"s", 0.62f}, {"r", 0.96f}, {"velAmt", 0.35f}, {"slope", 0.21f}})
      .m("voice", "io.voice", {{"level", 0.44f}, {"spread", 0.47f}})
      .m("swarm", "fx.swarm", {{"color", 0.31f}, {"regen", 0.42f}, {"mix", 0.25f}})
      .m("verb", "fx.dark", {{"voicing", fdn8}, {"decay", 4.1f}, {"damp", 2350.f}, {"lowcut", 190.f}, {"diff", 0.82f},
                            {"bassdecay", 0.38f}, {"trebledecay", 0.29f}, {"mdepth", 0.71f}, {"mrate", 0.17f},
                            {"mix", 0.28f}, {"width", 1.22f}})
      .c("fault.out", "fold.in").c("fold.out", "mix.a").c("floor.out", "mix.b")
      .c("swim.out", "env.slope").c("mix.out", "voice.in").c("env.env", "voice.level")
      .r("note.press", "fold.drive", 0.18f)
      .r("swim.out", "fault.chaos", 0.42f)
      .knob(0, "Fault Depth", 0.5f, {{"fold.drive", 0.3f}, {"fold.memory", 0.46f}})
      .knob(1, "Allpass Bloom", 0.5f, {{"swarm.mix", 0.34f}, {"swarm.regen", 0.2f}})
      .out("voice", {"swarm", "verb"}, -6.f);
  v.push_back(fault.done());
}

}  // namespace alembic::presetdetail
