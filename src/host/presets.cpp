#include "host/presets.h"

#include "host/preset_builder.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <sstream>
#include <utility>

namespace alembic {

namespace presetdetail {
std::vector<std::string>& problemLog() {
  static std::vector<std::string> log;
  return log;
}
}  // namespace presetdetail

using presetdetail::B;
using presetdetail::kMoogQuality;
using presetdetail::problemLog;

std::vector<std::string> factoryPatchProblems() {
  problemLog().clear();
  factoryPatches(FactorySet::All);
  return problemLog();
}

namespace {

// Every factory preset from before the default list was trimmed, in its old
// program order (the Dual presets, which came last, are built separately).
std::vector<Patch> originalPatches() {
  std::vector<Patch> v;

  // 1. The two-minute patch: saw, filter, envelope.
  v.push_back(B("First Light", "Basics")
                  .poly(8)
                  .m("osc", "osc.basic", {{"wave", 2}})
                  .m("flt", "filt.moog", {{"cutoff", 1125}, {"cvAmt", 3}, {"track", 0.5f}, {"res", 0.3f}, {"drive", 1.56f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.387f}})
                  .m("env", "env.adsr", {{"a", 0.004f}, {"d", 0.35f}, {"s", 0.5f}, {"r", 0.35f}, {"velAmt", 0.5f}})
                  .m("amp", "util.vca", {{"expo", 1}})
                  .m("voice", "io.voice", {{"level", 0.45f}})
                  .m("mac", "io.macros", {}, true)
                  .c("osc.out", "flt.in")
                  .c("env.env", "flt.cv")
                  .c("flt.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .r("mac.m1", "flt.cutoff", 0.5f)
                  .r("mac.m2", "flt.res", 0.297f)
                  .macro(0, 0.3f, "Brightness")
                  .macro(1, 0.0f, "Resonance")
                  .out("voice", {})
                  .done());

  // 2. Detuned-saw pad through a ladder, chorus and the dark reverb.
  v.push_back(B("Hyper Stack", "Pads")
                  .poly(8)
                  .m("saw1", "osc.bspline")
                  .m("saw2", "osc.bspline", {{"fine", -9}})
                  .m("saw3", "osc.bspline", {{"fine", 9}})
                  .m("osc", "util.mix", {{"a", 0.15f}, {"b", 0.11f}, {"c", 0.11f}})
                  .c("saw1.out", "osc.a")
                  .c("saw2.out", "osc.b")
                  .c("saw3.out", "osc.c")
                  .m("flt", "filt.ladder", {{"cutoff", 1100}, {"res", 0.4f}, {"cvAmt", 2.5f}, {"drive", 1.4f}})
                  .m("fenv", "env.analog", {{"a", 0.8f}, {"d", 1.5f}, {"s", 0.4f}, {"r", 1.8f}})
                  .m("aenv", "env.analog", {{"a", 0.6f}, {"d", 1}, {"s", 0.85f}, {"r", 2.2f}})
                  .m("amp", "util.vca")
                  .m("lfo", "mod.lfo", {{"rate", 0.15f}, {"shape", 1}, {"spread", 0.6f}})
                  .m("voice", "io.voice", {{"level", 0.9f}, {"spread", 0.7f}})
                  .m("chorus", "fx.chorus", {{"mix", 0.35f}})
                  .m("verb", "fx.dark", {{"decay", 7}, {"mix", 0.35f}})
                  .m("mac", "io.macros", {}, true)
                  .c("osc.out", "flt.in")
                  .c("fenv.env", "flt.cv")
                  .c("flt.out", "amp.in")
                  .c("aenv.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .r("lfo.out", "flt.cutoff", 0.12f)
                  .r("mac.m1", "flt.cutoff", 0.5f)
                  .r("mac.m2", "verb.mix", 0.5f)
                  .r("mac.m3", "saw2.fine", -0.05f)
                  .r("mac.m3", "saw3.fine", 0.05f)
                  .macro(0, 0.3f, "Filter")
                  .macro(1, 0.2f, "Space")
                  .macro(2, 0.3f, "Detune")
                  .out("voice", {"chorus", "verb"}, -4)
                  .done());

  // 3. Formant and DSF oscillators through a vowel filter; timbre (CC74 or
  // per-note #74) moves the formant.
  v.push_back(B("Glass Formants", "Leads")
                  .poly(6)
                  .bend(12)
                  .m("note", "io.note")
                  .m("form", "osc.formant", {{"formant", 900}, {"track", 0.3f}})
                  .m("dsf", "osc.dsf", {{"ratio", 2}, {"bright", 0.7f}, {"oct", 1}})
                  .m("mix", "util.mix", {{"a", 0.8f}, {"b", 0.35f}})
                  .m("vowel", "filt.vowel", {{"vowel", 1}, {"gain", 1.2f}, {"shift", -2.f}})
                  .m("drift", "mod.randcubic", {{"rate", 0.4f}, {"depth", 0.6f}})
                  .m("env", "env.rc", {{"a", 0.02f}, {"d", 0.5f}, {"s", 0.7f}, {"r", 0.6f}, {"velAmt", 0.4f}})
                  .m("amp", "util.vca")
                  .m("voice", "io.voice", {{"level", 0.4f}})
                  .m("delay", "fx.delay", {{"div", 4}, {"fb", 0.35f}, {"mix", 0.25f}})
                  .m("mac", "io.macros", {}, true)
                  .c("note.timbre", "form.fcv")
                  .c("drift.out", "vowel.cv")
                  .r("note.timbre", "vowel.shift", 0.16f)
                  .c("form.out", "mix.a")
                  .c("dsf.out", "mix.b")
                  .c("mix.out", "vowel.in")
                  .c("vowel.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .r("mac.m1", "vowel.vowel", 0.5f)
                  .r("mac.m2", "delay.mix", 0.4f)
                  .macro(0, 0.2f, "Vowel")
                  .macro(1, 0.2f, "Echo")
                  .out("voice", {"delay"})
                  .done());

  // 4. Plucked and modelled strings, damped, in a room.
  v.push_back(B("Plucked Garden", "Physical")
                  .poly(10)
                  .m("ks", "phys.ks", {{"decay", 0.997f}, {"level", 0.7f}})
                  .m("str", "phys.string", {{"t60", 3}, {"bright", 0.5f}, {"detune", 4}})
                  .m("mix", "util.mix", {{"a", 0.6f}, {"b", 0.7f}})
                  .m("tone", "filt.onepole", {{"cutoff", 4500}, {"track", 0.3f}})
                  .m("voice", "io.voice", {{"level", 0.55f}, {"spread", 0.5f}})
                  .m("room", "fx.room", {{"size", 0.55f}, {"mix", 0.3f}})
                  .m("mac", "io.macros", {}, true)
                  .c("ks.out", "mix.a")
                  .c("str.out", "mix.b")
                  .c("mix.out", "tone.in")
                  .c("tone.lp", "voice.in")
                  .r("mac.m1", "tone.cutoff", 0.5f)
                  .r("mac.m2", "str.t60", 0.4f)
                  .macro(0, 0.2f, "Tone")
                  .macro(1, 0.1f, "Sustain")
                  .out("voice", {"room"})
                  .done());

  // 5. Noise-excited resonators, a coupled pair and a tension string into the
  // guitar-feedback bloom, then tape.
  v.push_back(B("Resonator Bank", "Physical")
                  .poly(6)
                  .m("noise", "osc.noise", {{"tone", 2500}})
                  .m("burst", "env.loopad", {{"a", 0.001f}, {"d", 0.04f}})
                  .m("exc", "util.vca")
                  .m("braid", "phys.braid", {{"ratio", 1.51f}, {"t60", 2.5f}, {"strike", 0.4f}})
                  .m("tens", "phys.tension", {{"damp", 0.003f}, {"stretch", 0.15f}, {"level", 0.8f}})
                  .m("eks", "phys.eks", {{"excite", 2}, {"body", 0.5f}, {"level", 0.6f}})
                  .m("mix", "util.mix", {{"a", 0.6f}, {"b", 0.6f}, {"c", 0.6f}})
                  .m("bloom", "phys.gtrfb", {{"bloom", 0.5f}, {"harm", 12}})
                  .m("voice", "io.voice", {{"level", 0.45f}, {"spread", 0.6f}})
                  .m("tape", "fx.tape", {{"ms", 380}, {"wow", 0.4f}, {"fb", 0.4f}, {"mix", 0.3f}})
                  .m("mac", "io.macros", {}, true)
                  .c("noise.dark", "exc.in")
                  .c("burst.env", "exc.cv")
                  .c("exc.out", "braid.in")
                  .c("braid.out", "mix.a")
                  .c("tens.out", "mix.b")
                  .c("eks.out", "mix.c")
                  .c("mix.out", "bloom.in")
                  .c("bloom.out", "voice.in")
                  .r("mac.m1", "bloom.bloom", 0.5f)
                  .r("mac.m2", "tape.wow", 0.5f)
                  .macro(0, 0.2f, "Bloom")
                  .macro(1, 0.3f, "Wow")
                  .out("voice", {"tape"})
                  .done());

  // 6. A chaotic oscillator steered by a Lorenz attractor, folded, through a
  // diode ladder and bucket-brigade echo.
  v.push_back(B("Chaos Engine", "Experimental")
                  .poly(4)
                  .m("lorenz", "mod.lorenz", {{"rate", 0.002f}}, true)
                  .m("osc", "osc.chaos", {{"chaos", 0.4f}})
                  .m("fold", "shape.fold", {{"drive", 2}, {"memory", 0.4f}})
                  .m("flt", "filt.moog", {{"cutoff", 1500}, {"cvAmt", 2}, {"res", 0.39f}, {"drive", 1.72f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.539f}})
                  .m("env", "env.adsr", {{"a", 0.01f}, {"d", 0.6f}, {"s", 0.5f}, {"r", 0.5f}})
                  .m("amp", "util.vca")
                  .m("voice", "io.voice", {{"level", 0.35f}})
                  .m("bbd", "fx.bbd", {{"ms", 420}, {"fb", 0.55f}, {"mix", 0.3f}})
                  .m("mac", "io.macros", {}, true)
                  .c("lorenz.x", "osc.chaos")
                  .c("osc.out", "fold.in")
                  .c("lorenz.y", "fold.cv")
                  .c("fold.out", "flt.in")
                  .c("env.env", "flt.cv")
                  .c("flt.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .r("mac.m1", "osc.chaos", 0.5f)
                  .r("mac.m2", "fold.drive", 0.4f)
                  .macro(0, 0.2f, "Chaos")
                  .macro(1, 0.2f, "Fold")
                  .out("voice", {"bbd"})
                  .done());

  // 7. Feedback FM and through-zero FM bells, modulators from a sine.
  v.push_back(B("FM Bells", "Keys")
                  .poly(10)
                  .m("modosc", "osc.basic", {{"oct", 1}, {"semi", 7}})
                  .m("fm", "osc.fbfm", {{"fbk", 0.2f}, {"index", 1.5f}})
                  .m("tz", "osc.tzfm", {{"index", 2.5f}, {"oct", 1}})
                  .m("wobble", "mod.hesitate", {{"rate", 0.6f}, {"linger", 0.6f}})
                  .m("mix", "util.mix", {{"a", 0.6f}, {"b", 0.3f}})
                  .m("env", "env.adsr", {{"a", 0.002f}, {"d", 2.2f}, {"s", 0}, {"r", 1.4f}, {"velAmt", 0.7f}})
                  .m("amp", "util.vca", {{"expo", 1}})
                  .m("voice", "io.voice", {{"level", 0.45f}, {"spread", 0.5f}})
                  .m("diff", "fx.diffuse", {{"size", 0.7f}, {"mix", 0.35f}})
                  .m("mac", "io.macros", {}, true)
                  .c("modosc.out", "fm.mod")
                  .c("modosc.out", "tz.tzfm")
                  .c("fm.out", "mix.a")
                  .c("tz.out", "mix.b")
                  .c("mix.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .r("wobble.out", "fm.fbk", 0.08f)
                  .r("mac.m1", "fm.index", 0.5f)
                  .r("mac.m2", "tz.index", 0.5f)
                  .macro(0, 0.2f, "FM index")
                  .macro(1, 0.2f, "Metal")
                  .out("voice", {"diff"})
                  .done());

  // 8. Legato bass: morphing oscillators, octave-down, drive, biquad, compressor.
  v.push_back(B("Morph Bass", "Bass")
                  .mode(VoiceMode::Legato)
                  .glide(0.06f)
                  .m("note", "io.note")
                  .m("glide", "util.slew", {{"time", 0.06f}})
                  .m("morph", "osc.morph", {{"oct", -1}, {"skew", 0.3f}, {"drive", 2}})
                  .m("pd", "osc.pdmorph", {{"oct", -1}, {"shape", 0.5f}})
                  .m("sub", "shape.octdown", {{"mix", 0.4f}})
                  .m("mix", "util.mix", {{"a", 0.6f}, {"b", 0.4f}})
                  .m("drive", "shape.drive", {{"drive", 3}, {"gain", 0.6f}})
                  .m("flt", "filt.moog", {{"cutoff", 750}, {"cvAmt", 3}, {"res", 0.51f}, {"drive", 1.4f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.387f}})
                  .m("env", "env.adsr", {{"a", 0.003f}, {"d", 0.25f}, {"s", 0.6f}, {"r", 0.12f}})
                  .m("amp", "util.vca")
                  .m("voice", "io.voice", {{"level", 0.5f}, {"spread", 0}})
                  .m("comp", "dyn.comp", {{"thresh", -20}, {"ratio", 4}, {"makeup", 4}})
                  .m("mac", "io.macros", {}, true)
                  .c("note.pitch", "glide.in")
                  .c("glide.out", "morph.pitch")
                  .c("glide.out", "pd.pitch")
                  .c("morph.out", "sub.in")
                  .c("sub.out", "mix.a")
                  .c("pd.out", "mix.b")
                  .c("mix.out", "drive.in")
                  .c("drive.out", "flt.in")
                  .c("env.env", "flt.cv")
                  .c("flt.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .r("mac.m1", "flt.cutoff", 0.5f)
                  .r("mac.m2", "drive.drive", 0.4f)
                  .r("mac.m3", "morph.skew", 0.5f)
                  .macro(0, 0.2f, "Cutoff")
                  .macro(1, 0.2f, "Drive")
                  .macro(2, 0.5f, "Shape")
                  .out("voice", {"comp"})
                  .done());

  // 9. A self-playing drone: the gate sequencer clocks an envelope and a
  // quantised melody; sample-and-hold of a wandering CV tunes a comb; swarm.
  // The last key you play transposes the sequence (Last Note + a mixer).
  v.push_back(B("Sequenced Pulse", "Sequences")
                  .mode(VoiceMode::Drone)
                  .tempo(108)
                  .m("seq", "seq.gates", {{"div", 4}, {"len", 0.4f}, {"range", 10}, {"seed", 42}}, true)
                  .m("wander", "mod.wander", {{"step", 0.05f}}, true)
                  .m("sh", "util.sh", {}, true)
                  .m("quant", "util.quant", {{"scale", 7}, {"transpose", -12}}, true)
                  .m("last", "io.lastnote")
                  .m("keys", "util.mix", {}, true)
                  .m("osc", "osc.bspline", {{"wave", 1}, {"pw", 0.35f}})
                  .m("env", "env.adsr", {{"a", 0.002f}, {"d", 0.18f}, {"s", 0.2f}, {"r", 0.2f}})
                  .m("amp", "util.vca")
                  .m("comb", "filt.comb", {{"fb", 0.7f}, {"mix", 0.6f}})
                  .m("voice", "io.voice", {{"level", 0.4f}})
                  .m("swarm", "fx.swarm", {{"mix", 0.35f}})
                  .m("mac", "io.macros", {}, true)
                  .c("seq.pitch", "keys.a")
                  .c("last.pitch", "keys.b")
                  .c("keys.out", "quant.in")
                  .c("seq.trig", "quant.clock")
                  .c("quant.out", "osc.pitch")
                  .c("seq.gate", "env.gate")
                  .c("osc.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("wander.out", "sh.in")
                  .c("seq.trig", "sh.trig")
                  .c("sh.out", "comb.fbcv")
                  .c("amp.out", "comb.in")
                  .c("comb.out", "voice.in")
                  .r("mac.m1", "comb.fb", 0.3f)
                  .r("mac.m2", "swarm.mix", 0.5f)
                  .macro(0, 0.2f, "Resonance")
                  .macro(1, 0.2f, "Swarm")
                  .out("voice", {"swarm"})
                  .done());

  // 10. Hard sync and reverse sync, ring modulated, frequency shifted, grains.
  v.push_back(B("Ring Shift", "Experimental")
                  .poly(6)
                  .m("sync", "osc.sync", {{"ratio", 7}})
                  .m("rev", "osc.revsync", {{"ratio", 3.5f}, {"oct", -1}})
                  .m("ring", "shape.ring", {{"bias", 0.2f}, {"gain", 1.2f}})
                  .m("shift", "shape.shift", {{"hz", 3}, {"mix", 0.6f}})
                  .m("env", "env.adsr", {{"a", 0.01f}, {"d", 0.4f}, {"s", 0.6f}, {"r", 0.7f}})
                  .m("amp", "util.vca")
                  .m("voice", "io.voice", {{"level", 0.35f}})
                  .m("grain", "fx.grain", {{"spread", 0.4f}, {"mix", 0.35f}})
                  .m("mac", "io.macros", {}, true)
                  .c("sync.out", "ring.in")
                  .c("rev.out", "ring.carrier")
                  .c("ring.out", "shift.in")
                  .r("env.env", "sync.ratio", 0.006f)
                  .c("shift.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .r("mac.m1", "sync.ratio", 0.5f)
                  .r("mac.m2", "shift.hz", 0.1f)
                  .macro(0, 0.2f, "Sync")
                  .macro(1, 0.1f, "Shift")
                  .out("voice", {"grain"})
                  .done());

  // 11. Prism oscillator pad with an LFO on focus, feedback compressor and
  // the long dark reverb.
  v.push_back(B("Prism Pad", "Pads")
                  .poly(8)
                  .m("osc", "osc.prism", {{"focus", 0.3f}, {"spread", 0.5f}})
                  .m("lfo", "mod.lfo", {{"rate", 0.2f}, {"spread", 0.8f}})
                  .m("flt", "filt.moog", {{"cutoff", 3000}, {"res", 0.23f}, {"drive", 1.22f}, {"comp", 0.5f}, {"quality", kMoogQuality}, {"level", 1.176f}})
                  .m("env", "env.analog", {{"a", 1.2f}, {"d", 1}, {"s", 0.8f}, {"r", 2.5f}})
                  .m("amp", "util.vca")
                  .m("voice", "io.voice", {{"level", 0.3f}, {"spread", 0.8f}})
                  .m("glue", "dyn.fbcomp", {{"thresh", 0.4f}, {"amount", 3}, {"makeup", 2}})
                  .m("verb", "fx.dark", {{"decay", 12}, {"mix", 0.45f}, {"damp", 5000}})
                  .m("mac", "io.macros", {}, true)
                  .c("lfo.uni", "osc.focus")
                  .c("osc.out", "flt.in")
                  .c("flt.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .r("mac.m1", "osc.spread", 0.5f)
                  .r("mac.m2", "verb.decay", 0.4f)
                  .macro(0, 0.3f, "Spread")
                  .macro(1, 0.2f, "Decay")
                  .out("voice", {"glue", "verb"}, -5)
                  .done());

  // 12. The stock rpDSPx86 synth voice under performance control: the mod wheel
  // opens the filter, an envelope follower drives a waveshaper, the analyser
  // tracks pitch, and a motion recorder replays macro gestures.
  v.push_back(B("Performer", "Keys")
                  .poly(8)
                  .m("ctl", "io.controls", {}, true)
                  .m("mac", "io.macros", {}, true)
                  .m("motion", "seq.motion", {{"interval", 30}}, true)
                  .m("wheel", "util.cv", {{"scale", 1}, {"mode", 2}}, true)
                  .m("synth", "synth.voice", {{"cutoff", 1200}, {"res", 0.3f}, {"r", 0.5f}})
                  .m("follow", "env.follow", {{"gain", 3}})
                  .m("drive", "shape.drive", {{"drive", 1.5f}, {"gain", 0.7f}})
                  .m("voice", "io.voice", {{"level", 0.5f}})
                  .m("tuner", "io.analyzer")
                  .c("ctl.mod", "wheel.in")
                  .c("mac.m1", "motion.x")
                  .c("mac.m2", "motion.y")
                  .c("synth.out", "follow.in")
                  .c("synth.out", "drive.in")
                  .c("follow.env", "drive.cv")
                  .c("drive.out", "voice.in")
                  .c("synth.out", "tuner.in")
                  .r("wheel.out", "synth.cutoff", 0.4f)
                  .r("motion.x", "synth.res", 0.4f)
                  .r("motion.y", "drive.drive", 0.3f)
                  .macro(0, 0.2f, "Resonance")
                  .macro(1, 0.2f, "Grit")
                  .out("voice", {})
                  .done());

  // 13..41: the Pico2Seq factory voices (presets_pico2seq.cpp).
  presetdetail::addPico2SeqPresets(v);
  // 42..73: the library (presets_library.cpp).
  presetdetail::addLibraryPresets(v);
  // 74..89: the combos and ensembles (presets_multi.cpp).
  presetdetail::addMultiPresets(v);
  // 90..97: the Launchpad pressure pads (presets_pressure.cpp).
  presetdetail::addPressurePresets(v);
  // 98..105: the monophonic Future Bass bank (presets_future_bass.cpp).
  presetdetail::addFutureBassPresets(v);

  // Desktop Moog bass: a saw pair through the nonlinear zero-delay ladder,
  // driven hard, with a snappy envelope on cutoff and resonance just under
  // self-oscillation so the squelch rides the envelope.
  v.push_back(B("Ladder Squelch", "Bass")
                  .mode(VoiceMode::Legato)
                  .glide(0.04f)
                  .m("saw1", "osc.bspline", {{"oct", -1}})
                  .m("saw2", "osc.bspline", {{"oct", -1}, {"fine", -8}})
                  .m("mix", "util.mix", {{"a", 0.5f}, {"b", 0.5f}})
                  .m("fenv", "env.adsr", {{"a", 0.001f}, {"d", 0.22f}, {"s", 0.1f}, {"r", 0.12f}, {"velAmt", 0.5f}})
                  .m("flt", "filt.moog", {{"cutoff", 320}, {"res", 0.82f}, {"cvAmt", 4.5f}, {"track", 0.4f},
                                          {"drive", 2.5f}, {"comp", 0.6f}})
                  .m("env", "env.adsr", {{"a", 0.002f}, {"d", 0.4f}, {"s", 0.7f}, {"r", 0.1f}})
                  .m("amp", "util.vca")
                  .m("voice", "io.voice", {{"level", 0.8f}, {"spread", 0}})
                  .c("saw1.out", "mix.a")
                  .c("saw2.out", "mix.b")
                  .c("mix.out", "flt.in")
                  .c("fenv.env", "flt.cv")
                  .c("flt.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .knob(0, "Squelch", 0.5f, {{"flt.res", 0.25f}})
                  .knob(1, "Drive", 0.5f, {{"flt.drive", 0.35f}})
                  .knob(2, "Cutoff", 0.5f, {{"flt.cutoff", 0.4f}})
                  .out("voice", {})
                  .done());
  return v;
}

// Keep the authored voice/FX chains, adding only what an older factory patch lacks.
void updateFactoryVoicing(Patch& p) {
  std::vector<std::string> outputs, voices;
  for (auto& m : p.modules) {
    if (m.type == "io.out") outputs.push_back(m.id);
    if (m.type == "io.voice") voices.push_back(m.id);
    if (m.type == "osc.basic") {
      const auto wave = m.params.find("wave");
      if (wave != m.params.end() && wave->second >= 2.f) m.params["quality"] = 1.f;
    }
    if (m.type == "fx.dark") {
      const auto damp = m.params.find("damp");
      m.params["voicing"] = 1.f;
      m.params["bassdecay"] = 0.8f;
      m.params["trebledecay"] = damp != m.params.end() && damp->second >= 5000.f ? 0.76f : 0.61f;
    }
  }
  const auto has = [&](const std::string& part, const char* type) {
    return std::any_of(p.modules.begin(), p.modules.end(), [&](const PatchModule& m) {
      return m.type == type && p.partOf(m) == part;
    });
  };

  for (const auto& id : voices) {
    const std::string part = p.partOf(*p.find(id));
    if (has(part, "env.adsr")) continue;
    const auto partInfo = p.partLayout();
    const bool drone = std::any_of(partInfo.begin(), partInfo.end(), [&](const PatchPart& info) {
      return info.noteIn && info.noteIn->id == part && info.mode == VoiceMode::Drone;
    });
    const bool levelPatched = std::any_of(p.cables.begin(), p.cables.end(), [&](const Cable& c) {
      return c.to.module == id && c.to.port == "level";
    });
    std::string cutoff;
    if (drone) {  // Keep free-running sequences audible with no key held.
      for (const auto& m : p.modules) {
        if (p.partOf(m) == part && m.type.rfind("filt.", 0) == 0 && findModule(m.type)->paramIndex("cutoff") >= 0) {
          cutoff = m.id;
          break;
        }
      }
    }
    PatchModule env;
    env.id = p.uniqueId("contour");
    env.type = "env.adsr";
    env.part = part;
    env.params = {{"a", 0.003f}, {"d", 0.24f}, {"s", drone ? 0.4f : 1.f},
                  {"r", drone ? 0.38f : 2.4f}};
    const auto envId = env.id;
    p.modules.push_back(std::move(env));
    p.wireNoteInputs(envId);
    if (!drone && !levelPatched) p.cables.push_back({{envId, "env"}, {id, "level"}});
    else if (!cutoff.empty()) p.mods.push_back({{envId, "env"}, {cutoff, "cutoff"}, 0.075f});
    else p.mods.push_back({{envId, "env"}, {id, "level"}, 0.035f});
  }

  const auto& adsr = *findModule("env.adsr");
  const int attack = adsr.paramIndex("a"), sustain = adsr.paramIndex("s");
  for (auto& m : p.modules) {
    if (m.type != "env.adsr") continue;
    const bool swelling = m.param(adsr, attack) >= 0.12f;
    const bool plucked = m.param(adsr, sustain) <= 0.3f;
    m.params.emplace("slope", swelling ? -0.32f : (plucked ? 0.26f : 0.14f));
    const auto velocity = std::find_if(p.cables.begin(), p.cables.end(), [&](const Cable& c) {
      return c.to.module == m.id && c.to.port == "vel";
    });
    PortRef source{p.partOf(m), "vel"};
    if (velocity != p.cables.end()) source = velocity->from;
    if (swelling || p.category == "Pressure Pads") {
      const auto* control = p.find(source.module);
      if (control && (control->type == "io.note" || control->type == "io.lastnote")) source.port = "press";
    }
    if (!source.module.empty()) {
      p.cables.push_back({std::move(source), {m.id, "slope"}});
      m.inputAmounts["slope"] = swelling ? 0.55f : (plucked ? 0.22f : 0.28f);
    }
  }

  for (const auto& id : outputs) {
    const std::string part = p.partOf(*p.find(id));
    if (has(part, "fx.dark")) continue;
    const bool room = has(part, "fx.room");
    const bool airy = presetdetail::isPadCategory(p.category) || p.category == "Experimental";
    PatchModule verb;
    verb.id = p.uniqueId("tank");
    verb.type = "fx.dark";
    verb.part = part;
    verb.params = {{"voicing", 1.f}, {"decay", room ? 1.3f : (airy ? 3.6f : 0.95f)},
                   {"damp", airy ? 5100.f : 6400.f}, {"lowcut", airy ? 125.f : 210.f},
                   {"mix", room ? 0.065f : (airy ? 0.17f : 0.085f)}, {"width", airy ? 1.2f : 0.95f},
                   {"bassdecay", airy ? 0.83f : 0.68f}, {"trebledecay", airy ? 0.65f : 0.76f}};
    std::vector<Cable> returns;
    for (auto& c : p.cables) {
      if (c.to.module != id || (c.to.port != "l" && c.to.port != "r")) continue;
      returns.push_back({{verb.id, c.to.port}, c.to});
      c.to.module = verb.id;
    }
    if (returns.empty()) continue;
    p.modules.push_back(std::move(verb));
    for (auto& c : returns) p.cables.push_back(std::move(c));
  }
  for (auto& m : p.modules)
    if (m.type == "io.note") m.params["pcurve"] = 1.f;
  for (const auto& s : p.sanitize()) problemLog().push_back(p.name + ": " + s);
  p.enableConnectedAmounts();
  autoLayout(p);
}

}  // namespace

std::vector<Patch> factoryPatches(FactorySet set) {
  std::vector<Patch> original = originalPatches();
  std::vector<Patch> defaults, archived;
  const auto isDefaultPad = [](const Patch& p) {
    return presetdetail::isPadCategory(p.category) &&
           (p.name == "Opal Strata" || p.name == "Hyper Stack" || p.name == "Prism Pad");
  };
  if (set != FactorySet::Archived) {
    presetdetail::addDualPresets(defaults);
    presetdetail::addMonoLeadPresets(defaults);
    presetdetail::addKeysPresets(defaults);
    // The pads: just the essentials in the default list, the pressure pads
    // first, then the rest in their old order. The others are archived below.
    for (const char* category : {"Pressure Pads", "Pads"})
      for (const auto& p : original)
        if (p.category == category && isDefaultPad(p)) defaults.push_back(p);
    // Append new banks so existing default MIDI program numbers stay put.
    presetdetail::addSequencerPresets(defaults);
    presetdetail::addBareBonesPresets(defaults);
    presetdetail::addBaroquePresets(defaults);
    for (auto& p : defaults) updateFactoryVoicing(p);
    presetdetail::addDspRecipePresets(defaults);
    presetdetail::finishDefaultList(defaults);
  }
  if (set != FactorySet::Default)
    for (auto& p : original)
      if (!isDefaultPad(p)) {
        updateFactoryVoicing(p);
        archived.push_back(std::move(p));
      }
  if (set == FactorySet::Archived) return archived;
  for (auto& p : archived) defaults.push_back(std::move(p));
  return defaults;
}

PresetBank::PresetBank(bool showArchived) : showArchived_(showArchived) {
  for (auto& p : factoryPatches()) presets_.push_back(Preset{std::move(p), true, false, {}});
  if (showArchived_)
    for (auto& p : factoryPatches(FactorySet::Archived)) presets_.push_back(Preset{std::move(p), true, true, {}});
}

void PresetBank::setShowArchived(bool on) {
  if (on == showArchived_) return;
  showArchived_ = on;
  presets_.erase(std::remove_if(presets_.begin(), presets_.end(), [](const Preset& p) { return p.archived; }),
                 presets_.end());
  if (!on) return;
  // Archived presets go after the default list and before the user presets.
  const auto userStart = std::find_if(presets_.begin(), presets_.end(), [](const Preset& p) { return !p.factory; });
  std::vector<Preset> archived;
  for (auto& p : factoryPatches(FactorySet::Archived)) archived.push_back(Preset{std::move(p), true, true, {}});
  presets_.insert(userStart, std::make_move_iterator(archived.begin()), std::make_move_iterator(archived.end()));
}

namespace {
// UTF-8 <-> path, the same in C++17 and C++20 (where u8path is deprecated
// and u8string() returns std::u8string). path::string() would use the ANSI
// code page on Windows and throw on names it can't represent.
#if defined(__cpp_char8_t)
std::filesystem::path pathFromUtf8(const std::string& s) {
  return std::filesystem::path(std::u8string(s.begin(), s.end()));
}
std::string utf8(const std::filesystem::path& p) {
  const std::u8string u = p.u8string();
  return std::string(u.begin(), u.end());
}
#else
std::filesystem::path pathFromUtf8(const std::string& s) { return std::filesystem::u8path(s); }
std::string utf8(const std::filesystem::path& p) { return p.u8string(); }
#endif

std::string safeFileStem(const std::string& name) {
  std::string s;
  for (char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (std::isalnum(u) || c == ' ' || c == '-' || c == '_') s += c;
    else if (u >= 0x80) s += c;  // keep UTF-8 letters
    else s += '_';
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
  return s.empty() ? "Untitled" : s;
}
}  // namespace

std::vector<std::string> PresetBank::loadUserFolder(const std::filesystem::path& dir) {
  std::vector<std::string> problems;
  presets_.erase(std::remove_if(presets_.begin(), presets_.end(), [](const Preset& p) { return !p.factory; }), presets_.end());
  userDir_ = dir;
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  std::vector<std::filesystem::path> files;
  for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
    const std::string n = utf8(e.path().filename());
    if (e.is_regular_file() && n.size() > 13 && n.substr(n.size() - 13) == ".alembic.json") files.push_back(e.path());
  }
  std::sort(files.begin(), files.end());
  for (const auto& f : files) {
    std::ifstream in(f, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    std::string err;
    const Json j = Json::parse(ss.str(), &err);
    if (!err.empty()) {
      problems.push_back(utf8(f.filename()) + ": " + err);
      continue;
    }
    std::vector<std::string> pr;
    Patch p = Patch::fromJson(j, &pr);
    for (const auto& s : pr) problems.push_back(utf8(f.filename()) + ": " + s);
    presets_.push_back(Preset{std::move(p), false, false, f});
  }
  return problems;
}

int PresetBank::saveUser(const Patch& patch, std::string* error) {
  if (userDir_.empty()) {
    if (error) *error = "no user preset folder";
    return -1;
  }
  const auto path = userDir_ / pathFromUtf8(safeFileStem(patch.name) + ".alembic.json");
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
      if (error) *error = "cannot write " + utf8(path);
      return -1;
    }
    out << patch.toJson().dump(true);
  }
  for (int i = 0; i < size(); ++i)
    if (!presets_[size_t(i)].factory && presets_[size_t(i)].file == path) {
      presets_[size_t(i)].patch = patch;
      return i;
    }
  presets_.push_back(Preset{patch, false, false, path});
  return size() - 1;
}

bool PresetBank::removeUser(int index, std::string* error) {
  if (index < 0 || index >= size() || presets_[size_t(index)].factory) {
    if (error) *error = "not a user preset";
    return false;
  }
  std::error_code ec;
  std::filesystem::remove(presets_[size_t(index)].file, ec);
  presets_.erase(presets_.begin() + index);
  return true;
}

int PresetBank::find(const std::string& name) const {
  for (int i = 0; i < size(); ++i)
    if (presets_[size_t(i)].patch.name == name) return i;
  return -1;
}

}  // namespace alembic
