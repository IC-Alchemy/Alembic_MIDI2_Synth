// The 29 Pico2Seq factory voices (IC-Alchemy Pico2Seq, src/voice/presets at
// commit cdd5854), rebuilt as Alembic patches in the bank's original order.
//
// A Pico2Seq voice is one fixed chain:
//   source -> VCA (ADSR) -> overdrive -> main filter (swept 2^(octaves * env)
//   above its resting cutoff) -> SVF high-pass -> level.
// The firmware runs eight of these voices through its SVF. Here every main
// filter is a Moog ladder. On those eight the low-passes open their cutoff
// a quarter and the band-passes use the 12 dB ladder mode, resonance is mapped
// by peak height, and drive keeps the level within about 1 dB of the SVF.
// Analog keeps the firmware's own rpDSP ladder (filt.ladder). The rest use the
// Desktop Moog Ladder (filt.moog) with the same cutoff, resonance and
// compensation (they match the rpDSPx86 ladder's small-signal response to within
// 1 dB), and a Level that holds each render's RMS within 0.1 dB of the rpDSPx86
// ladder version.
// Its sequencer lanes become macros here. The resting cutoff is the preset's
// lane centre and the envelope sweep is the 2 octaves a lane at 0.5 gives.
// Overdrive drive maps 0..1 to 1..4 as in the firmware, times its input gain.
// Recipe voices (the ENGINE_RECIPE ones) are wired from the same rpDSP
// oscillators the recipe calls, mixed in the recipe's proportions.

#include "host/preset_builder.h"

namespace alembic::presetdetail {

namespace {

// Ladder: the rpDSPx86 ladder (filt.ladder). Moog: the Desktop Moog Ladder (filt.moog).
enum class Flt { None, Ladder, Moog };

// The shared Pico2Seq chain after the source.
struct Chain {
  float a = 0.04f, d = 0.14f, s = 0.5f, r = 0.4f;
  bool envelope = true;       // false: plucked strings ring on their own
  bool od = false;            // overdrive insert
  float odDrive = 0.25f, odGain = 0.34f;
  Flt flt = Flt::Moog;
  int mode = 0;               // LP24, LP12, BP24, BP12, HP24, HP12
  float cutoff = 400, res = 0.2f, ladderDrive = 1.8f, pbg = 0.23f;
  float moogLevel = 1;        // filt.moog output level
  float envOct = 2;           // filter envelope sweep, octaves
  float resDepth = 0.3f;      // Resonance macro depth, in filt.ladder's 0..1.8 range
  float hpHz = 80, hpRes = 0.1f;
  float level = 0.5f;         // io.voice level
};

// Wires `src` (an "id.port" output) through the chain into the voice and the
// output, and adds the Cutoff/Resonance/Env macros (from macro index `k`)
// when there is a filter.
void chain(B& b, const char* src, const Chain& c, int k = 0) {
  std::string prev = src;
  auto to = [&](const char* id, const char* in, const char* outPort) {
    b.c(prev.c_str(), (std::string(id) + "." + in).c_str());
    prev = std::string(id) + "." + outPort;
  };
  if (c.envelope) {
    b.m("env", "env.adsr", {{"a", c.a}, {"d", c.d}, {"s", c.s}, {"r", c.r}, {"velAmt", 0.5f}});
    b.m("amp", "util.vca");
    to("amp", "in", "out");
    b.c("env.env", "amp.cv");
  }
  if (c.od) {
    b.m("od", "shape.drive", {{"drive", (1.f + 3.f * c.odDrive) * std::max(0.25f, c.odGain)}, {"gain", 1}});
    to("od", "in", "out");
  }
  if (c.flt == Flt::Ladder) {
    b.m("flt", "filt.ladder", {{"cutoff", c.cutoff}, {"cvAmt", c.envOct}, {"mode", float(c.mode)}, {"res", c.res},
                               {"drive", c.ladderDrive}, {"pbg", c.pbg}});
    to("flt", "in", "out");
  } else if (c.flt == Flt::Moog) {
    b.m("flt", "filt.moog", {{"cutoff", c.cutoff}, {"cvAmt", c.envOct}, {"mode", float(c.mode)}, {"res", c.res},
                             {"drive", c.ladderDrive}, {"comp", c.pbg}, {"quality", kMoogQuality},
                             {"level", c.moogLevel}});
    to("flt", "in", "out");
  }
  if (c.flt != Flt::None && c.envelope) b.c("env.env", "flt.cv");
  if (c.hpHz > 20.f || c.hpRes > 0.01f) {
    b.m("hpf", "filt.svf", {{"cutoff", std::max(20.f, c.hpHz)}, {"res", c.hpRes}, {"cvAmt", 0}});
    to("hpf", "in", "hp");
  }
  b.m("voice", "io.voice", {{"level", c.level}, {"spread", 0.25f}});
  b.c(prev.c_str(), "voice.in");
  if (c.flt != Flt::None) {
    b.knob(k, "Cutoff", 0.5f, {{"flt.cutoff", 0.5f}});
    // filt.moog's resonance range is 0..1.2, so the same span needs 1.5x the depth.
    b.knob(k + 1, "Resonance", 0.5f, {{"flt.res", c.flt == Flt::Moog ? c.resDepth * 1.5f : c.resDepth}});
    if (c.envelope) b.knob(k + 2, "Env amount", 0.5f, {{"flt.cvAmt", 0.25f}});
  }
}

// Recipe voices: no filter, envelope-shaped, a 30 Hz high-pass.
Chain recipe(float a, float d, float s, float r, float level) {
  Chain c;
  c.a = a, c.d = d, c.s = s, c.r = r;
  c.flt = Flt::None;
  c.hpHz = 30, c.hpRes = 0;
  c.level = level;
  return c;
}

// Plucked strings (ENGINE_WAVEGUIDE): no envelope or filter; T60 sets the ring.
Patch waveguide(const char* name, float t60, float bright, float pick, float hard, float stiff, float detune,
                float hp, float level) {
  B b(name, "Pico2Seq");
  b.poly(8)
      .m("str", "phys.string", {{"t60", t60}, {"bright", bright}, {"pick", pick}, {"hard", hard}, {"stiff", stiff},
                                {"detune", detune}, {"level", 0.8f}, {"mute", 0.1f}});
  Chain c;
  c.envelope = false;
  c.flt = Flt::None;
  c.hpHz = hp, c.hpRes = 0;
  c.level = level;
  chain(b, "str.out", c);
  b.knob(0, "Decay", 0.5f, {{"str.t60", 0.3f}})
      .knob(1, "Bright", 0.5f, {{"str.bright", 0.5f}})
      .knob(2, "Pick", 0.5f, {{"str.hard", 0.4f}})
      .knob(3, "Stiffness", 0.0f, {{"str.stiff", 0.5f}});
  return b.out("voice", {}).done();
}

// The FM recipe: a feedback-FM modulator at `ratio` into a feedback-FM carrier.
// Ratio is written as octave + semitone + cents.
Patch feedbackFm(const char* name, int oct, int semi, float cents, float index, float fbk, const Chain& c,
                 VoiceMode mode = VoiceMode::Poly) {
  B b(name, "Pico2Seq");
  b.poly(8).mode(mode);
  if (mode != VoiceMode::Poly) b.glide(0.06f);
  b.m("mod", "osc.fbfm", {{"oct", float(oct)}, {"semi", float(semi)}, {"fine", cents}, {"fbk", 0}, {"index", 0}})
      .m("fm", "osc.fbfm", {{"fbk", fbk}, {"index", index}})
      .c("mod.out", "fm.mod");
  chain(b, "fm.out", c);
  b.knob(0, "Index", 0.0f, {{"fm.index", 0.3f}})
      .knob(1, "Feedback", 0.5f, {{"fm.fbk", 0.2f}})
      .knob(2, "Mod feedback", 0.0f, {{"mod.fbk", 0.25f}});
  return b.out("voice", {}).done();
}

// The DSF recipe: a partial series over a half-speed phase-distortion sub.
Patch spectralDsf(const char* name, float bright, float ratio, float sub, const Chain& c,
                  VoiceMode mode = VoiceMode::Poly) {
  B b(name, "Pico2Seq");
  b.poly(8).mode(mode);
  if (mode != VoiceMode::Poly) b.glide(0.06f);
  b.m("dsf", "osc.dsf", {{"ratio", ratio}, {"bright", bright}})
      .m("sub", "osc.pdmorph", {{"oct", -1}, {"shape", 0}})
      .m("mix", "util.mix", {{"a", 1 - sub}, {"b", sub}})
      .c("dsf.out", "mix.a")
      .c("sub.out", "mix.b");
  chain(b, "mix.out", c);
  b.knob(0, "Bright", 0.5f, {{"dsf.bright", 0.5f}})
      .knob(1, "Sub", 0.5f, {{"mix.b", 0.12f}, {"mix.a", -0.12f}});
  return b.out("voice", {}).done();
}

// The prism recipe: six focused harmonics against a chaotic drifting sine.
Patch prism(const char* name, float focus, float spread, float drift, const Chain& c) {
  B b(name, "Pico2Seq");
  b.poly(8)
      .m("prism", "osc.prism", {{"focus", focus}, {"spread", spread}})
      .m("drift", "osc.chaos", {{"chaos", 0.10f}})
      .m("mix", "util.mix", {{"a", 1 - drift}, {"b", drift}})
      .c("prism.out", "mix.a")
      .c("drift.out", "mix.b");
  chain(b, "mix.out", c);
  b.knob(0, "Focus", 0.5f, {{"prism.focus", 0.5f}})
      .knob(1, "Spread", 0.5f, {{"prism.spread", 0.5f}})
      .knob(2, "Drift", 0.0f, {{"mix.b", 0.3f}, {"mix.a", -0.3f}});
  return b.out("voice", {}).done();
}

}  // namespace

void addPico2SeqPresets(std::vector<Patch>& v) {
  // Analog: a hard-sync saw whose slave pitch is the Velocity lane, so here
  // velocity pushes the slave up; ladder (one of the two that keep it).
  {
    B b("Analog", "Pico2Seq");
    b.poly(8)
        .m("note", "io.note")
        .m("sync", "osc.sync", {{"ratio", 7}})
        .c("note.vel", "sync.sweep");
    Chain c;
    c.a = 0.07f, c.d = 0.24f, c.s = 0.5f, c.r = 0.16f;
    c.flt = Flt::Ladder, c.mode = 0, c.res = 0.33f, c.ladderDrive = 2.1f, c.pbg = 0.23f;
    c.hpHz = 120, c.level = 0.5f;
    chain(b, "sync.out", c);
    b.knob(3, "Sync", 0.5f, {{"sync.ratio", 0.2f}});
    v.push_back(b.out("voice", {}).done());
  }
  // Digital: a hollow pair of band-limited squares a cent apart, driven ladder.
  {
    B b("Digital", "Pico2Seq");
    b.poly(8)
        .m("sq1", "osc.bspline", {{"wave", 1}})
        .m("sq2", "osc.bspline", {{"wave", 1}, {"fine", 1}})
        .m("mix", "util.mix", {{"a", 0.75f}, {"b", 0.65f}})
        .c("sq1.out", "mix.a")
        .c("sq2.out", "mix.b");
    Chain c;
    c.a = 0.015f, c.d = 0.1f, c.s = 0.2f, c.r = 0.45f;
    c.od = true, c.odDrive = 0.51f, c.odGain = 0.7f;
    c.flt = Flt::Moog, c.res = 0.8f, c.ladderDrive = 3.5f, c.moogLevel = 3.56f;
    c.hpHz = 160, c.hpRes = 0.15f, c.level = 0.4f;
    chain(b, "mix.out", c);
    v.push_back(b.out("voice", {}).done());
  }
  // Bass: sine an octave down under a triangle, ladder growl, overdrive.
  {
    B b("Bass", "Pico2Seq");
    b.mode(VoiceMode::Legato)
        .glide(0.06f)
        .m("sine", "osc.basic", {{"wave", 0}, {"oct", -1}})
        .m("tri", "osc.basic", {{"wave", 1}})
        .m("mix", "util.mix", {{"a", 1}, {"b", 1}})
        .c("sine.out", "mix.a")
        .c("tri.out", "mix.b");
    Chain c;
    c.a = 0.01f, c.d = 0.3f, c.s = 0.85f, c.r = 0.5f;
    c.od = true, c.odDrive = 0.76f, c.odGain = 0.95f;
    c.flt = Flt::Moog, c.mode = 1, c.cutoff = 400, c.res = 0.35f,
    c.pbg = 0.5f, c.ladderDrive = 1.53f, c.resDepth = 0.1f, c.moogLevel = 1.183f;
    c.hpHz = 45, c.hpRes = 0.2f, c.level = 0.6f;
    chain(b, "mix.out", c);
    v.push_back(b.out("voice", {}).done());
  }
  // Lead: two saws 1.5 cents apart into a driven, resonant ladder.
  {
    B b("Lead", "Pico2Seq");
    b.mode(VoiceMode::Mono)
        .m("saw1", "osc.bspline")
        .m("saw2", "osc.bspline", {{"fine", 1.5f}})
        .m("mix", "util.mix", {{"a", 0.6f}, {"b", 0.55f}})
        .c("saw1.out", "mix.a")
        .c("saw2.out", "mix.b");
    Chain c;
    c.a = 0.01f, c.d = 0.2f, c.s = 0.3f, c.r = 0.35f;
    c.flt = Flt::Moog, c.res = 0.7f, c.ladderDrive = 3.5f, c.moogLevel = 3.353f;
    c.hpHz = 160, c.level = 0.8f;
    chain(b, "mix.out", c);
    v.push_back(b.out("voice", {}).done());
  }
  // Square: one 45% pulse through a band-pass, plucked (no sustain).
  {
    B b("Square", "Pico2Seq");
    b.poly(8).m("sq", "osc.bspline", {{"wave", 1}, {"pw", 0.45f}});
    Chain c;
    c.a = 0.02f, c.d = 0.4f, c.s = 0, c.r = 0.25f;
    c.flt = Flt::Moog, c.mode = 3, c.cutoff = 400, c.res = 0.43f,
    c.pbg = 0.5f, c.ladderDrive = 0.53f, c.resDepth = 0.1f, c.moogLevel = 1.571f;
    c.hpHz = 150, c.level = 0.7f;
    chain(b, "sq.out", c);
    v.push_back(b.out("voice", {}).done());
  }
  // Pad: three saws stacked on the root, a fifth and a tenth above (the
  // firmware's scale-step harmony 4 and 9 in a major scale).
  {
    B b("Pad", "Pico2Seq");
    b.poly(8)
        .m("saw1", "osc.bspline")
        .m("saw2", "osc.bspline", {{"semi", 7}})
        .m("saw3", "osc.bspline", {{"oct", 1}, {"semi", 4}})
        .m("mix", "util.mix", {{"a", 0.33f}, {"b", 0.33f}, {"c", 0.33f}})
        .c("saw1.out", "mix.a")
        .c("saw2.out", "mix.b")
        .c("saw3.out", "mix.c");
    Chain c;
    c.a = 0.4f, c.d = 0.2f, c.s = 0.5f, c.r = 0.5f;
    c.flt = Flt::Moog, c.mode = 1, c.cutoff = 500, c.res = 0.28f,
    c.pbg = 0.5f, c.ladderDrive = 0.91f, c.resDepth = 0.1f, c.moogLevel = 0.991f;
    c.hpHz = 140, c.hpRes = 0.08f, c.level = 0.5f;
    chain(b, "mix.out", c);
    v.push_back(b.out("voice", {}).done());
  }
  // Percussion: noise only, a short resonant low-pass hit.
  {
    B b("Percussion", "Pico2Seq");
    b.poly(8).m("noise", "osc.noise");
    Chain c;
    c.a = 0.005f, c.d = 0.08f, c.s = 0, c.r = 0.07f;
    c.flt = Flt::Moog, c.mode = 0, c.cutoff = 500, c.res = 0.32f,
    c.pbg = 0.5f, c.ladderDrive = 1.39f, c.resDepth = 0.1f, c.moogLevel = 1.498f;
    c.hpHz = 200, c.level = 1.0f;
    chain(b, "noise.white", c);
    v.push_back(b.out("voice", {}).done());
  }
  // SubFunk: sub sine and a doubled sub square under the fundamental.
  {
    B b("SubFunk", "Pico2Seq");
    b.mode(VoiceMode::Legato)
        .glide(0.06f)
        .m("sub", "osc.basic", {{"oct", -1}})
        .m("bite", "osc.bspline", {{"wave", 1}, {"oct", -1}})
        .m("body", "osc.basic")
        .m("mix", "util.mix", {{"a", 1}, {"b", 0.35f}, {"c", 0.65f}})
        .c("sub.out", "mix.a")
        .c("bite.out", "mix.b")
        .c("body.out", "mix.c");
    Chain c;
    c.a = 0.004f, c.d = 0.22f, c.s = 0.35f, c.r = 0.12f;
    c.od = true, c.odDrive = 0.45f, c.odGain = 0.9f;
    c.flt = Flt::Moog, c.mode = 1, c.cutoff = 525, c.res = 0.43f,
    c.pbg = 0.5f, c.ladderDrive = 1.53f, c.resDepth = 0.1f, c.moogLevel = 1.256f;
    c.hpHz = 25, c.hpRes = 0, c.level = 0.55f;
    chain(b, "mix.out", c);
    v.push_back(b.out("voice", {}).done());
  }
  // RubberSub: the same stack with a triangle body, through a band-pass honk.
  {
    B b("RubberSub", "Pico2Seq");
    b.mode(VoiceMode::Legato)
        .glide(0.06f)
        .m("sub", "osc.basic", {{"oct", -1}})
        .m("grit", "osc.bspline", {{"wave", 1}, {"oct", -1}})
        .m("body", "osc.basic", {{"wave", 1}})
        .m("mix", "util.mix", {{"a", 0.9f}, {"b", 0.3f}, {"c", 0.5f}})
        .c("sub.out", "mix.a")
        .c("grit.out", "mix.b")
        .c("body.out", "mix.c");
    Chain c;
    c.a = 0.002f, c.d = 0.16f, c.s = 0.25f, c.r = 0.09f;
    c.od = true, c.odDrive = 0.55f, c.odGain = 1.0f;
    c.flt = Flt::Moog, c.mode = 3, c.cutoff = 320, c.res = 0.51f,
    c.pbg = 0.5f, c.ladderDrive = 0.45f, c.resDepth = 0.1f, c.moogLevel = 1.895f;
    c.hpHz = 25, c.hpRes = 0, c.level = 1.0f;
    chain(b, "mix.out", c);
    v.push_back(b.out("voice", {}).done());
  }
  //                        T60   Bright Pick  Hard  Stiff Detune HP  Level
  v.push_back(waveguide("WgPluck", 1.8f, 0.78f, 0.26f, 0.85f, 0.0f, 4.0f, 55, 0.55f));
  v.push_back(waveguide("WgNylon", 3.2f, 0.28f, 0.42f, 0.22f, 0.05f, 9.0f, 66, 0.6f));
  v.push_back(waveguide("WgBell", 1.4f, 0.9f, 0.08f, 1.0f, 0.88f, 0.0f, 0, 0.5f));
  v.push_back(waveguide("WgShimmer", 6.5f, 0.55f, 0.35f, 0.6f, 0.15f, 26.0f, 0, 0.5f));
  // Hypersaw: seven saws; Detune and Mix were its Attack and Decay lanes.
  {
    B b("Hypersaw", "Pico2Seq");
    b.poly(8).m("hs", "osc.hypersaw", {{"detune", 0.2f}, {"mix", 0.5f}});
    Chain c;
    c.a = 0.012f, c.d = 0.3f, c.s = 0.8f, c.r = 0.25f;
    c.flt = Flt::Moog, c.mode = 0, c.cutoff = 500, c.res = 0.3f,
    c.pbg = 0.5f, c.ladderDrive = 1.18f, c.resDepth = 0.1f, c.moogLevel = 1.18f;
    c.hpHz = 180, c.level = 1.2f;
    chain(b, "hs.out", c);
    b.knob(3, "Detune", 0.5f, {{"hs.detune", 0.35f}}).knob(4, "Mix", 0.5f, {{"hs.mix", 0.5f}});
    v.push_back(b.out("voice", {}).done());
  }
  // NoiseStorm: noise plus a pitch-tracked Lorenz growl, then the diffuser
  // and the allpass swarm. The firmware inserts those per voice before the
  // filter; here they are the shared effects after it.
  {
    B b("NoiseStorm", "Pico2Seq");
    b.poly(8)
        .m("note", "io.note")
        .m("noise", "osc.noise")
        .m("lorenz", "mod.lorenz", {{"rate", 0.00545f}})  // per voice; 261.6 Hz / 48 kHz at C4
        .m("mix", "util.mix", {{"a", 1}, {"b", 0.2f}})
        .c("note.pitch", "lorenz.rate")
        .c("noise.white", "mix.a")
        .c("lorenz.x", "mix.b")
        .m("diff", "fx.diffuse", {{"size", 0.85f}, {"mix", 0.65f}})
        .m("swarm", "fx.swarm", {{"color", 0.6f}, {"regen", 0.95f}, {"mix", 0.5f}});
    Chain c;
    c.a = 0.003f, c.d = 0.5f, c.s = 0.55f, c.r = 0.45f;
    c.od = true, c.odDrive = 0.4f, c.odGain = 0.8f;
    c.flt = Flt::Moog, c.mode = 0, c.cutoff = 1250, c.res = 0.53f,
    c.pbg = 0.5f, c.ladderDrive = 1.8f, c.resDepth = 0.1f, c.envOct = 1.5f, c.moogLevel = 1.885f;
    c.hpHz = 220, c.level = 0.4f;
    chain(b, "mix.out", c);
    b.knob(3, "Color", 0.5f, {{"swarm.color", 0.5f}})
        .knob(4, "Regen", 0.5f, {{"swarm.regen", 0.3f}})
        .knob(5, "Chaos", 0.5f, {{"mix.b", 0.2f}});
    v.push_back(b.out("voice", {"diff", "swarm"}).done());
  }
  // FMGlass: high-ratio (3.5) modulator, low feedback: breathy glass keys.
  {
    Chain c = recipe(0.003f, 0.4f, 0.12f, 0.5f, 0.55f);
    v.push_back(feedbackFm("FMGlass", 1, 10, -31, 0.32f, 0.08f, c));
  }
  // FMBass: unison ratio, a short pluck over a round sub.
  {
    Chain c = recipe(0.003f, 0.16f, 0.45f, 0.08f, 0.9f);
    v.push_back(feedbackFm("FMBass", 0, 0, 0, 0.18f, 0.2f, c, VoiceMode::Legato));
  }
  // PhaseMorph: phase-distortion edge blended with a skewed triangle.
  {
    B b("PhaseMorph", "Pico2Seq");
    b.poly(8)
        .m("pd", "osc.pdmorph", {{"shape", 0.6f}})
        .m("tri", "osc.morph", {{"skew", 0.2f}, {"drive", 0}})
        .m("mix", "util.mix", {{"a", 0.75f}, {"b", 0.25f}})
        .c("pd.out", "mix.a")
        .c("tri.out", "mix.b");
    chain(b, "mix.out", recipe(0.003f, 0.4f, 0.45f, 0.2f, 0.55f));
    b.knob(0, "Shape", 0.5f, {{"pd.shape", 0.5f}})
        .knob(1, "Skew", 0.5f, {{"tri.skew", 0.5f}})
        .knob(2, "Blend", 0.5f, {{"mix.b", 0.25f}, {"mix.a", -0.25f}});
    v.push_back(b.out("voice", {}).done());
  }
  v.push_back(spectralDsf("Spectral", 0.65f, 2.0f, 0.15f, recipe(0.003f, 0.4f, 0.45f, 0.2f, 0.55f)));
  v.push_back(prism("Prism", 0.3f, 0.6f, 0.12f, recipe(0.04f, 0.4f, 0.7f, 0.2f, 0.55f)));
  v.push_back(prism("ChaosPrism", 0.7f, 0.3f, 0.65f, recipe(0.003f, 0.4f, 0.45f, 0.2f, 0.55f)));
  // VelvetKeys: octave-ratio FM with a soft index and a long decay.
  v.push_back(feedbackFm("VelvetKeys", 1, 0, 0, 0.10f, 0.025f, recipe(0.006f, 0.85f, 0.16f, 0.45f, 0.6f)));
  v.push_back(spectralDsf("CopperBass", 0.42f, 1.0f, 0.32f, recipe(0.004f, 0.22f, 0.38f, 0.10f, 1.3f),
                          VoiceMode::Legato));
  // ReedPipe: a formant at 3x the note over a breathy fundamental.
  {
    B b("ReedPipe", "Pico2Seq");
    b.poly(8)
        .m("reed", "osc.formant", {{"formant", 785}, {"track", 1}, {"decay", 0.99703f}})
        .m("body", "osc.pdmorph", {{"shape", 0}})
        .m("mix", "util.mix", {{"a", 0.68f}, {"b", 0.32f}})
        .c("reed.out", "mix.a")
        .c("body.out", "mix.b");
    chain(b, "mix.out", recipe(0.025f, 0.2f, 0.75f, 0.16f, 0.6f));
    b.knob(0, "Formant", 0.5f, {{"reed.formant", 0.3f}})
        .knob(1, "Bloom", 0.5f, {{"reed.decay", 0.4f}})
        .knob(2, "Body", 0.5f, {{"mix.b", 0.2f}, {"mix.a", -0.2f}});
    v.push_back(b.out("voice", {}).done());
  }
  // SilkPad: two phase-distortion sines detuned symmetrically about the note.
  {
    B b("SilkPad", "Pico2Seq");
    b.poly(8)
        .m("a", "osc.pdmorph", {{"shape", 0.22f}, {"fine", 3.4f}})
        .m("b", "osc.pdmorph", {{"shape", 0.22f}, {"fine", -3.4f}})
        .m("mix", "util.mix", {{"a", 0.5f}, {"b", 0.5f}})
        .c("a.out", "mix.a")
        .c("b.out", "mix.b");
    chain(b, "mix.out", recipe(0.35f, 0.75f, 0.82f, 1.25f, 0.5f));
    b.knob(0, "Silk", 0.5f, {{"a.shape", 0.4f}, {"b.shape", 0.4f}})
        .knob(1, "Detune", 0.5f, {{"a.fine", 0.1f}, {"b.fine", -0.1f}});
    v.push_back(b.out("voice", {}).done());
  }
  // HollowBell: a body ring-modulated by its own octave, no sustain.
  {
    B b("HollowBell", "Pico2Seq");
    b.poly(8)
        .m("body", "osc.pdmorph", {{"shape", 0.06f}})
        .m("ring", "osc.pdmorph", {{"oct", 1}, {"shape", 0}})
        .m("rm", "shape.ring", {{"bias", 0}, {"gain", 1}})
        .m("mix", "util.mix", {{"a", 0.32f}, {"b", 0.68f}})
        .c("body.out", "rm.in")
        .c("ring.out", "rm.carrier")
        .c("body.out", "mix.a")
        .c("rm.out", "mix.b");
    chain(b, "mix.out", recipe(0.002f, 1.4f, 0.0f, 0.8f, 0.6f));
    b.knob(0, "Edge", 0.0f, {{"body.shape", 0.4f}}).knob(1, "Ring", 0.5f, {{"mix.b", 0.2f}, {"mix.a", -0.2f}});
    v.push_back(b.out("voice", {}).done());
  }
  // SyncLead: reversing sync blended into a phase-distortion body.
  {
    B b("SyncLead", "Pico2Seq");
    b.mode(VoiceMode::Mono)
        .m("sync", "osc.revsync", {{"ratio", 2}})
        .m("body", "osc.pdmorph", {{"shape", 0.3f}})
        .m("mix", "util.mix", {{"a", 0.45f}, {"b", 0.55f}})
        .c("sync.out", "mix.a")
        .c("body.out", "mix.b");
    chain(b, "mix.out", recipe(0.009f, 0.18f, 0.68f, 0.12f, 0.9f));
    b.knob(0, "Sync", 0.5f, {{"sync.ratio", 0.2f}})
        .knob(1, "Edge", 0.5f, {{"body.shape", 0.4f}})
        .knob(2, "Bite", 0.5f, {{"mix.a", 0.3f}, {"mix.b", -0.3f}});
    v.push_back(b.out("voice", {}).done());
  }
  // OrbitPluck: through-zero FM snap from an octave modulator, melting into a clean body.
  {
    B b("OrbitPluck", "Pico2Seq");
    b.poly(8)
        .m("mod", "osc.pdmorph", {{"oct", 1}, {"shape", 0}})
        .m("tz", "osc.tzfm", {{"index", 1.4f}})
        .m("body", "osc.pdmorph", {{"shape", 0}})
        .m("mix", "util.mix", {{"a", 0.72f}, {"b", 0.28f}})
        .c("mod.out", "tz.tzfm")
        .c("tz.out", "mix.a")
        .c("body.out", "mix.b");
    chain(b, "mix.out", recipe(0.003f, 0.38f, 0.0f, 0.24f, 0.6f));
    b.knob(0, "Index", 0.5f, {{"tz.index", 0.3f}}).knob(1, "Body", 0.5f, {{"mix.b", 0.25f}, {"mix.a", -0.25f}});
    v.push_back(b.out("voice", {}).done());
  }
  // AirChime: prism partials with a clean octave on top.
  {
    B b("AirChime", "Pico2Seq");
    b.poly(8)
        .m("prism", "osc.prism", {{"focus", 0.25f}, {"spread", 0.65f}})
        .m("oct", "osc.pdmorph", {{"oct", 1}, {"shape", 0}})
        .m("mix", "util.mix", {{"a", 0.76f}, {"b", 0.24f}})
        .c("prism.out", "mix.a")
        .c("oct.out", "mix.b");
    chain(b, "mix.out", recipe(0.012f, 1.1f, 0.08f, 0.85f, 0.6f));
    b.knob(0, "Focus", 0.5f, {{"prism.focus", 0.5f}})
        .knob(1, "Spread", 0.5f, {{"prism.spread", 0.5f}})
        .knob(2, "Octave", 0.5f, {{"mix.b", 0.2f}, {"mix.a", -0.2f}});
    v.push_back(b.out("voice", {}).done());
  }
}

}  // namespace alembic::presetdetail
