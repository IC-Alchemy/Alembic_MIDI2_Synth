// Envelopes, modulators, utilities and sequencing.

#include <atomic>
#include <array>

#include "core/modules_common.h"
#include "rpdsp/DSPFunctions.h"
#include "rpdsp/analog_adsr.h"
#include "rpdsp/dynamics.h"
#include "rpdsp/envelope.h"
#include "rpdsp/gate_pattern.h"
#include "rpdsp/interpolation.h"
#include "rpdsp/joystick_recorder.h"
#include "rpdsp/oscillator.h"
#include "rpdsp/parameter_smoother.h"
#include "rpdsp/parameter_track.h"
#include "rpdsp/rhythm_sequencer.h"
#include "rpdsp/scale_table.h"
#include "rpdsp/transport.h"

namespace alembic::mods {
namespace {

std::vector<ParamSpec> adsrParams(float a, float d, float s, float r) {
  return {P("a", "Attack", 0.001f, 10, a, Curve::Exp, "s"), P("d", "Decay", 0.001f, 10, d, Curve::Exp, "s"),
          P("s", "Sustain", 0, 1, s), P("r", "Release", 0.001f, 20, r, Curve::Exp, "s"),
          P("velAmt", "Velocity amount", 0, 1, 0)};
}
std::vector<PortSpec> envInputs() { return {GateIn(), VelIn()}; }
std::vector<PortSpec> envOutputs() { return {Out("env", "Env", PortKind::Cv), Out("inv", "Inverted", PortKind::Cv)}; }
inline float velScale(const ProcessArgs& a, int n, float amt) {
  return 1.f - amt + amt * std::clamp(a.in[1][n], 0.f, 1.f);
}

// --- env.adsr: ADSR (linear segments) ------------------------------------------
// rpdsp::ADSR starts every attack from zero. Struck again while it is still up
// (a repeated note, which reuses its voice, or a stolen voice) that drops the
// level to zero in one sample: the click at note onsets. Here a retriggered
// attack runs from wherever the output was to full, and a release that starts
// part-way through such an attack starts from the output too, so the level
// never jumps. From silence it is exactly rpdsp::ADSR.
struct LinearAdsr final : ModuleDsp {
  rpdsp::ADSR env;
  Edge gate;
  EasedVelocity vel;
  float last = 0, from = 0, releaseScale = 1;
  void prepare(float sr) override {
    env.prepare(sr);
    vel.prepare(sr);
    reset();
  }
  void reset() override {
    env.reset();
    gate = {};
    vel.reset();
    last = from = 0;
    releaseScale = 1;
  }
  void process(ProcessArgs& a) override {
    using Stage = rpdsp::ADSR::Stage;
    env.set(a.p[0], a.p[1], a.p[2], a.p[3]);
    for (int n = 0; n < a.frames; ++n) {
      const int e = gate.step(a.in[0][n]);
      if (e > 0) {
        from = last;
        env.noteOn();
      } else if (e < 0) {
        const float raw = env.value();
        env.noteOff();
        releaseScale = raw > 1e-6f ? last / raw : 0.f;
      }
      const float v = env.process();
      const float vs = vel.next(velScale(a, n, a.p[4]), last);
      float out;
      switch (env.stage()) {
        case Stage::kAttack: out = from + (vs - from) * v; break;
        case Stage::kRelease: out = v * releaseScale; break;
        case Stage::kIdle: out = 0.f; break;
        default: out = v * vs; break;
      }
      last = out;
      a.out[0][n] = out;
      a.out[1][n] = 1.f - out;
    }
  }
};

// --- env.analog: AnalogAdsr (RC curves, gate-driven) -------------------------------
// The RC envelopes below retrigger from their current level already; only the
// velocity scale needs easing on a re-struck voice.
struct AnalogEnv final : ModuleDsp {
  rpdsp::AnalogAdsr env;
  EasedVelocity vel;
  void prepare(float sr) override {
    env.prepare(sr);
    vel.prepare(sr);
    reset();
  }
  void reset() override {
    env.reset();
    vel.reset();
  }
  void process(ProcessArgs& a) override {
    env.set(a.p[0], a.p[1], a.p[2], a.p[3]);
    for (int n = 0; n < a.frames; ++n) {
      const float e = env.process(a.in[0][n] > 0.5f);
      const float v = e * vel.next(velScale(a, n, a.p[4]), e);
      a.out[0][n] = v;
      a.out[1][n] = 1.f - v;
    }
  }
};

// --- env.rc: adsr_analog recipe ------------------------------------------------------
struct RcEnv final : ModuleDsp {
  float st[3] = {};
  float sr = 48000;
  EasedVelocity vel;
  void prepare(float s) override {
    sr = s;
    vel.prepare(s);
    reset();
  }
  void reset() override {
    st[0] = st[1] = st[2] = 0;
    vel.reset();
  }
  void process(ProcessArgs& a) override {
    // The recipe's attack aims at 130 %, so its rate is set for ~1/3 of the time constant.
    const float atk = rateForSeconds(a.p[0] * 0.35f, sr);
    const float dec = rateForSeconds(a.p[1] * 0.25f, sr);
    const float rel = rateForSeconds(a.p[3] * 0.25f, sr);
    for (int n = 0; n < a.frames; ++n) {
      const float e = rpdsp::adsr_analog(a.in[0][n], atk, dec, a.p[2], rel, st);
      const float v = e * vel.next(velScale(a, n, a.p[4]), e);
      a.out[0][n] = v;
      a.out[1][n] = 1.f - v;
    }
  }
};

// --- env.loopad: env_loopad recipe ---------------------------------------------------
struct LoopAd final : ModuleDsp {
  float st[3] = {};
  float sr = 48000;
  EasedVelocity vel;
  void prepare(float s) override {
    sr = s;
    vel.prepare(s);
    reset();
  }
  void reset() override {
    st[0] = st[1] = st[2] = 0;
    vel.reset();
  }
  void process(ProcessArgs& a) override {
    const float atk = rateForSeconds(a.p[0] * 0.35f, sr);
    const float dec = rateForSeconds(a.p[1] * 0.25f, sr);
    const float loop = a.p[2];
    for (int n = 0; n < a.frames; ++n) {
      const float e = rpdsp::env_loopad(a.in[0][n], atk, dec, loop, st);
      const float v = e * vel.next(velScale(a, n, a.p[3]), e);
      a.out[0][n] = v;
      a.out[1][n] = 1.f - v;
    }
  }
};

// --- env.follow: EnvelopeFollower --------------------------------------------------------
struct Follower final : ModuleDsp {
  rpdsp::EnvelopeFollower f;
  void prepare(float sr) override {
    f.prepare(sr);
    f.reset();
  }
  void reset() override { f.reset(); }
  void process(ProcessArgs& a) override {
    f.setAttackRelease(a.p[0], a.p[1]);
    for (int n = 0; n < a.frames; ++n) {
      const float v = f.process(a.in[0][n]) * a.p[2];
      a.out[0][n] = v;
      a.out[1][n] = v > a.p[3] ? 1.f : 0.f;
    }
  }
};

// --- mod.lfo: Phasor-based LFO, free or tempo-locked ----------------------------------------
struct Lfo final : ModuleDsp {
  rpdsp::Phasor phasor;
  rpdsp::XorShift32 rng;
  Edge gate;
  float held = 0, lastPhase = 0;
  bool seeded = false;
  void prepare(float sr) override { phasor.prepare(sr); }
  void reset() override { phasor.reset(); }
  static float shape(int s, float ph, float held) {
    switch (s) {
      case 0: return rpdsp::sinNormalizedPhase(ph);
      case 1: return 1.f - 4.f * std::fabs(ph - 0.5f);
      case 2: return 2.f * ph - 1.f;
      case 3: return 1.f - 2.f * ph;
      case 4: return ph < 0.5f ? 1.f : -1.f;
      default: return held;
    }
  }
  void process(ProcessArgs& a) override {
    if (!seeded) {
      rng = rpdsp::XorShift32(laneSeed(a, 31));
      phasor.reset(a.lane ? (rng.nextBipolar() * 0.5f + 0.5f) * a.p[6] : 0.f);
      seeded = true;
    }
    const int s = int(a.p[2]);
    const bool sync = a.p[1] > 0.5f && a.global;
    const float depth = a.p[4];
    float beatsPerCycle = 1;
    if (sync) {
      const int d = std::clamp(int(a.p[3]), 0, int(rpdsp::transport::kDivisionCount) - 1);
      beatsPerCycle = float(rpdsp::transport::kDivisionNumerator[d]) / float(rpdsp::transport::kDivisionDenominator[d]);
    }
    const float beatsPerSample = a.global ? a.global->tempoBpm / (60.f * a.sampleRate) : 0.f;
    const float hz = a.p[0] * exp2Fast(blockInputMean(a, 1) * 4.f);
    phasor.setFreq(hz);
    for (int n = 0; n < a.frames; ++n) {
      if (gate.step(a.in[0][n]) > 0 && a.p[5] > 0.5f) phasor.reset(0.f);
      float ph;
      if (sync) {
        const double beat = a.global->beatPosition + double(beatsPerSample) * n;
        ph = float(std::fmod(beat / beatsPerCycle + a.p[7], 1.0));
      } else {
        ph = rpdsp::wrap01(phasor.process() + a.p[7]);
      }
      if (ph < lastPhase) held = rng.nextBipolar();
      lastPhase = ph;
      const float y = shape(s, ph, held) * depth;
      a.out[0][n] = y;
      a.out[1][n] = 0.5f + 0.5f * y;
    }
  }
};

std::vector<std::string> divisionLabels() {
  std::vector<std::string> v;
  for (size_t i = 0; i < rpdsp::transport::kDivisionCount; ++i) v.push_back(rpdsp::transport::kDivisionNames[i]);
  return v;
}

// --- mod.randcubic: lfo_randcubic --------------------------------------------------------
struct RandCubic final : ModuleDsp {
  float st[5] = {};
  uint32_t rng = 0;
  bool seeded = false;
  void prepare(float) override {}
  void reset() override {
    for (float& s : st) s = 0;
  }
  void process(ProcessArgs& a) override {
    if (!seeded) {
      rng = laneSeed(a, 41);
      seeded = true;
    }
    const float rate = std::clamp(a.p[0] * exp2Fast(blockInputMean(a, 0) * 4.f) / a.sampleRate, 0.f, 1.f);
    for (int n = 0; n < a.frames; ++n) {
      const float y = rpdsp::lfo_randcubic(rate, &rng, st) * a.p[1];
      a.out[0][n] = y;
      a.out[1][n] = 0.5f + 0.5f * y;
    }
  }
};

// --- mod.hesitate: lfo_hesitate --------------------------------------------------------------
struct Hesitate final : ModuleDsp {
  float st[4] = {};
  uint32_t rng = 0;
  bool seeded = false;
  void prepare(float) override {}
  void reset() override { st[0] = st[1] = st[2] = st[3] = 0; }
  void process(ProcessArgs& a) override {
    if (!seeded) {
      rng = laneSeed(a, 43);
      seeded = true;
    }
    const float rate = std::clamp(a.p[0] * exp2Fast(blockInputMean(a, 0) * 4.f) / a.sampleRate, 0.f, 1.f);
    for (int n = 0; n < a.frames; ++n) {
      const float y = rpdsp::lfo_hesitate(rate, a.p[1], a.p[2], &rng, st) * a.p[3];
      a.out[0][n] = y;
      a.out[1][n] = 0.5f + 0.5f * y;
    }
  }
};

// --- mod.lorenz: chaos_lorenz -----------------------------------------------------------------
struct Lorenz final : ModuleDsp {
  float st[4] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = st[2] = st[3] = 0; }
  void process(ProcessArgs& a) override {
    const float rate = std::clamp(a.p[0] * exp2Fast(blockInputMean(a, 0) * 2.f), 0.0001f, 0.02f);
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = rpdsp::chaos_lorenz(rate, st) * a.p[1];
      // The attractor's other two axes, scaled by the same AGC estimate.
      const float g = st[3] > 1e-6f ? 1.f / st[3] : 0.f;
      a.out[1][n] = std::clamp(st[1] * g, -1.5f, 1.5f) * a.p[1];
      a.out[2][n] = std::clamp((st[2] - 25.f) * g, -1.5f, 1.5f) * a.p[1];
    }
  }
};

// --- mod.wander: cv_wander ---------------------------------------------------------------------
struct Wander final : ModuleDsp {
  float st[1] = {};
  uint32_t rng = 0;
  bool seeded = false;
  rpdsp::LinearSmoother smooth;
  float from = 0, to = 0;
  void prepare(float sr) override {
    smooth.prepare(sr / float(kBlock), 1000.f * float(kBlock) / sr * 1.0f);
    smooth.reset(0);
  }
  void reset() override { st[0] = 0; }
  void process(ProcessArgs& a) override {
    if (!seeded) {
      rng = laneSeed(a, 47);
      seeded = true;
    }
    // cv_wander runs at control rate (once per block); a LinearSmoother joins the steps.
    if (a.firstSpan()) {
      smooth.setTarget(rpdsp::cv_wander(a.p[0], a.p[1], &rng, st));
      from = smooth.current();
      to = smooth.next();
    }
    for (int n = 0; n < a.frames; ++n) {
      const float y = (from + (to - from) * float(a.blockOffset + n + 1) / float(a.fullFrames())) * a.p[2];
      a.out[0][n] = y;
      a.out[1][n] = 0.5f + 0.5f * y;
    }
  }
};

// --- util.vca ---------------------------------------------------------------------------------
struct Vca final : ModuleDsp {
  GainRamp level;
  void prepare(float) override {}
  void reset() override { level.reset(); }
  void process(ProcessArgs& a) override {
    const bool cv = a.connected[1];
    const float curve = a.p[1];
    level.setTarget(a.p[0], a.fullFrames());
    for (int n = 0; n < a.frames; ++n) {
      float g = cv ? std::clamp(a.in[1][n], 0.f, 2.f) : 1.f;
      if (curve > 0.5f) g = g * g;
      a.out[0][n] = a.in[0][n] * g * level.next();
    }
  }
};

// --- util.mix ------------------------------------------------------------------------------------
struct Mixer final : ModuleDsp {
  std::array<GainRamp, 4> gains;
  void prepare(float) override {}
  void reset() override {
    for (auto& g : gains) g.reset();
  }
  void process(ProcessArgs& a) override {
    // The four levels times the master, each eased across the original block.
    for (int k = 0; k < 4; ++k) gains[size_t(k)].setTarget(a.p[k] * a.p[4], a.fullFrames());
    for (int n = 0; n < a.frames; ++n)
      a.out[0][n] = a.in[0][n] * gains[0].next() + a.in[1][n] * gains[1].next() +
                    a.in[2][n] * gains[2].next() + a.in[3][n] * gains[3].next();
  }
};

// --- util.cv: attenuverter / offset ---------------------------------------------------------------
struct CvUtil final : ModuleDsp {
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    const int mode = int(a.p[2]);
    for (int n = 0; n < a.frames; ++n) {
      float x = a.in[0][n] * a.p[0] + a.p[1];
      if (mode == 1) x = std::fabs(x);
      else if (mode == 2) x = std::clamp(x, 0.f, 1.f);
      a.out[0][n] = x;
    }
  }
};

// --- util.slew: smooth_catchup or LinearSmoother ------------------------------------------------------
struct Slew final : ModuleDsp {
  float st[1] = {};
  rpdsp::LinearSmoother lin;
  float sr = 48000;
  void prepare(float s) override {
    sr = s;
    lin.prepare(s, 50);
    reset();
  }
  void reset() override {
    st[0] = 0;
    lin.reset(0);
  }
  void process(ProcessArgs& a) override {
    if (int(a.p[1]) == 0) {
      // smooth_catchup rate is in units per sample: Time is how long a 1-unit move takes.
      const float rate = 1.f / std::max(1.f, a.p[0] * sr);
      for (int n = 0; n < a.frames; ++n) a.out[0][n] = rpdsp::smooth_catchup(a.in[0][n], rate, st);
    } else {
      lin.setRampMilliseconds(a.p[0] * 1000.f);
      for (int n = 0; n < a.frames; ++n) {
        if (a.in[0][n] != lin.target()) lin.setTarget(a.in[0][n]);
        a.out[0][n] = lin.next();
      }
    }
  }
};

// --- util.quant: scale quantiser from scale_table ----------------------------------------------------------
struct Quantizer final : ModuleDsp {
  Edge trig;
  float held = 0;
  void prepare(float) override {}
  static float quantise(float voct, int scale, int root) {
    const auto& steps = rpdsp::kScaleTable[size_t(std::clamp(scale, 0, int(rpdsp::kScaleCount) - 1))];
    const float semis = voct * 12.f - float(root);
    const float oct = std::floor(semis / 12.f);
    const float within = semis - oct * 12.f;
    // Steps are ascending semitone offsets; the first seven-ish cover one octave.
    float best = 0, bestErr = 1e9f;
    for (size_t i = 0; i < rpdsp::kScaleSteps; ++i) {
      const float s = float(steps[i]);
      if (s > 12.f) break;
      const float err = std::fabs(s - within);
      if (err < bestErr) {
        bestErr = err;
        best = s;
      }
    }
    return (oct * 12.f + best + float(root)) / 12.f;
  }
  void process(ProcessArgs& a) override {
    const int scale = int(a.p[0]);
    const int root = int(a.p[1]);
    const bool clocked = a.connected[1];
    for (int n = 0; n < a.frames; ++n) {
      const float q = quantise(a.in[0][n], scale, root);
      if (!clocked || trig.step(a.in[1][n]) > 0) held = q;
      a.out[0][n] = held + a.p[2] / 12.f;
    }
  }
};

std::vector<std::string> scaleLabels() {
  std::vector<std::string> v;
  for (const char* s : rpdsp::kScaleNames) v.push_back(s);
  return v;
}
std::vector<std::string> noteLabels() { return {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}; }

// --- util.sh: sample and hold over XorShift32 noise or an input ---------------------------------------
struct SampleHold final : ModuleDsp {
  rpdsp::XorShift32 rng;
  Edge trig;
  float held = 0;
  bool seeded = false;
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    if (!seeded) {
      rng = rpdsp::XorShift32(laneSeed(a, 53));
      seeded = true;
    }
    for (int n = 0; n < a.frames; ++n) {
      if (trig.step(a.in[1][n]) > 0) held = a.connected[0] ? a.in[0][n] : rng.nextBipolar();
      a.out[0][n] = held * a.p[0];
    }
  }
};

// --- seq.gates: tempo-locked rhythm + Sample & Hold pitch ---------------------------------------------
constexpr size_t kSeqSteps = 16;
constexpr size_t kPatternCount = 8;
// Built-in rhythms, row-major [pattern][step] as RhythmGateSequencer expects.
const bool* rhythmBank() {
  static bool bank[kPatternCount * kSeqSteps] = {};
  static bool built = false;
  if (!built) {
    auto euclid = [](int pulses, size_t row) {
      for (size_t s = 0; s < kSeqSteps; ++s)
        bank[row * kSeqSteps + s] = ((s * size_t(pulses)) % kSeqSteps) < size_t(pulses);
    };
    euclid(4, 0);   // four on the floor
    euclid(3, 1);   // tresillo-ish
    euclid(5, 2);
    euclid(7, 3);
    euclid(9, 4);
    euclid(11, 5);
    for (size_t s = 0; s < kSeqSteps; ++s) bank[6 * kSeqSteps + s] = (s % 4) == 2;  // off-beats
    for (size_t s = 0; s < kSeqSteps; ++s) bank[7 * kSeqSteps + s] = true;            // every step
    built = true;
  }
  return bank;
}

struct Sequencer final : ModuleDsp {
  rpdsp::RhythmGateSequencer<kSeqSteps> rhythm;
  rpdsp::GatePattern<kSeqSteps> custom;
  rpdsp::ParameterTrack<int, kSeqSteps> notes;
  int builtSeed = -1, builtRange = -1, builtLen = -1;
  uint32_t lastMask = 0xFFFFFFFFu;
  uint32_t lastStep = 0xFFFFFFFFu;
  bool stepGate = false;
  int triggerStart = -1;
  void prepare(float) override {
    rhythm.reset(rhythmBank(), kPatternCount, kSeqSteps);
    custom.reset(kSeqSteps);
    notes.init(0, kSeqSteps);
  }
  void rebuild(int seed, int range, int len) {
    rpdsp::XorShift32 r(uint32_t(seed) * 2654435761u + 1u);
    notes.resize(size_t(len));
    for (int i = 0; i < len; ++i) notes.setValue(size_t(i), int(r.nextU32() % uint32_t(std::max(1, range))));
    builtSeed = seed;
    builtRange = range;
    builtLen = len;
  }
  void process(ProcessArgs& a) override {
    const int len = int(a.p[2]);
    const int seed = int(a.p[6]);
    const int range = int(a.p[7]);
    if (seed != builtSeed || range != builtRange || len != builtLen) rebuild(seed, range, len);
    const uint32_t mask = uint32_t(a.p[4]);
    if (mask != lastMask) {
      custom.loadMask(mask, size_t(len));
      lastMask = mask;
    }
    custom.setLength(size_t(len));
    rhythm.reset(rhythmBank(), kPatternCount, size_t(len));

    const auto t = rpdsp::transport::read();
    const auto div = static_cast<rpdsp::transport::Division>(std::clamp(int(a.p[0]), 0, int(rpdsp::transport::kDivisionCount) - 1));
    const uint32_t tps = rpdsp::transport::ticksPerDivision(div, rpdsp::transport::ppqn());
    const uint32_t step = rpdsp::transport::stepIndex(t.tick, tps);
    const bool open = t.running && rpdsp::transport::gateOpen(t.tick, tps, a.p[1]);
    const size_t pattern = rhythm.selectPattern(std::clamp(a.p[3] + blockInputMean(a, 0), 0.f, 1.f));
    const bool hit = a.p[5] > 0.5f ? custom.gateAt(step) : rhythm.gate(pattern, int(step));
    const bool newStep = step != lastStep;
    lastStep = step;
    if (a.firstSpan()) triggerStart = -1;
    if (newStep) {
      stepGate = hit;
      triggerStart = stepGate && t.running ? a.blockOffset : -1;
    }
    const float gate = (open && stepGate) ? 1.f : 0.f;
    const auto& steps = rpdsp::kScaleTable[size_t(std::clamp(int(a.p[8]), 0, int(rpdsp::kScaleCount) - 1))];
    const int degree = std::clamp(notes.getValue(step), 0, int(rpdsp::kScaleSteps) - 1);
    const float cv = (float(steps[size_t(degree)]) + a.p[9]) / 12.f;
    const float ramp = len > 0 ? float(step % uint32_t(len)) / float(len) : 0.f;
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = gate;
      a.out[1][n] = cv;
      a.out[2][n] = ramp;
      // Keep the pulse across spans, but retain the original block-end truncation.
      a.out[3][n] = (triggerStart >= 0 && t.running && a.blockOffset + n - triggerStart < 8) ? 1.f : 0.f;
    }
  }
};

// --- seq.motion: JoystickRecorder with cubic playback -----------------------------------------------
struct Motion final : ModuleDsp {
  rpdsp::JoystickRecorder<4096> rec;
  bool wasRec = false;
  int counter = 0, interval = 1;
  float hx[4] = {}, hy[4] = {};
  std::atomic<int> stateView{0}, lengthView{0};  // readouts for the UI thread
  void prepare(float) override { rec.reset(); }
  void process(ProcessArgs& a) override {
    const bool recOn = a.p[0] > 0.5f;
    if (recOn && !wasRec) rec.startRecording();
    if (!recOn && wasRec) rec.stopRecording(true);
    wasRec = recOn;
    // Recording edges are span-timed; the recorder clock and interval stay block-rate.
    if (a.firstSpan()) {
      interval = std::max(1, int(a.p[1] * a.sampleRate / (1000.f * float(kBlock))));
      if (++counter >= interval) {
        counter = 0;
        if (rec.isRecording()) rec.record(blockInputMean(a, 0), blockInputMean(a, 1));
        const auto pos = rec.isPlaying() ? rec.processPlayback()
                                         : rpdsp::JoystickRecorder<4096>::Position{blockInputMean(a, 0),
                                                                                   blockInputMean(a, 1)};
        for (int i = 0; i < 3; ++i) {
          hx[i] = hx[i + 1];
          hy[i] = hy[i + 1];
        }
        hx[3] = pos.x;
        hy[3] = pos.y;
      }
    }
    // Cubic interpolation between the last recorded points, one point behind real time.
    const float base = float(counter) / float(interval);
    for (int n = 0; n < a.frames; ++n) {
      const float frac = std::clamp(base + float(a.blockOffset + n) / float(a.fullFrames() * interval), 0.f, 1.f);
      a.out[0][n] = rpdsp::cubicLagrangeInterpolate(frac, hx[0], hx[1], hx[2], hx[3]);
      a.out[1][n] = rpdsp::cubicLagrangeInterpolate(frac, hy[0], hy[1], hy[2], hy[3]);
    }
    stateView.store(rec.isRecording() ? 1 : (rec.isPlaying() ? 2 : 0), std::memory_order_relaxed);
    lengthView.store(int(rec.length()), std::memory_order_relaxed);
  }
  float readout(int i) const override {
    return float(i == 0 ? stateView.load(std::memory_order_relaxed) : lengthView.load(std::memory_order_relaxed));
  }
};

// --- seq.lanes: the part's step sequencer Filter and modulation lanes ------------------------------
// Per voice: the values of the step that started the note, held while it sounds.
// Global: the lanes as they step. Filter is bipolar around its neutral 0.5.
struct StepLanes final : ModuleDsp {
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    static const std::array<float, 5> neutral{0.5f, 0, 0, 0, 0};
    const std::array<float, 5>& v = a.lane ? a.lane->seq : (a.global ? a.global->seqLive : neutral);
    const float depth = a.p[0];
    const float filter = (v[0] * 2.f - 1.f) * depth;
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = filter;
      for (int k = 1; k < 5; ++k) a.out[k][n] = v[size_t(k)] * depth;
    }
  }
};

ModuleDef selectable(ModuleDef d) {
  d.rateSelectable = true;
  return d;
}

}  // namespace

void registerModulation(std::vector<ModuleDef>& r) {
  const char* E = "Envelopes";
  const char* M = "Modulation";
  const char* U = "Utility";
  const char* Q = "Sequencing";
  r.push_back(selectable(def<LinearAdsr>("env.adsr", "ADSR", E, "ADSR", "Linear-segment ADSR.", Rate::Voice,
                                         envInputs(), envOutputs(), adsrParams(0.005f, 0.2f, 0.7f, 0.3f))));
  r.push_back(selectable(def<AnalogEnv>("env.analog", "Analog ADSR", E, "AnalogAdsr",
                                        "RC-curve ADSR with analog-style attack overshoot.", Rate::Voice, envInputs(),
                                        envOutputs(), adsrParams(0.01f, 0.3f, 0.6f, 0.4f))));
  r.push_back(selectable(def<RcEnv>("env.rc", "RC Envelope", E, "adsr_analog recipe",
                                    "One-pole ADSR that retriggers from where it is.", Rate::Voice, envInputs(),
                                    envOutputs(), adsrParams(0.01f, 0.3f, 0.6f, 0.4f))));
  r.push_back(selectable(def<LoopAd>("env.loopad", "Looping AD", E, "env_loopad recipe",
                                     "Punchy AD that can loop into an LFO-like burst.", Rate::Voice, envInputs(),
                                     envOutputs(),
                                     {P("a", "Attack", 0.001f, 4, 0.005f, Curve::Exp, "s"),
                                      P("d", "Decay", 0.005f, 8, 0.25f, Curve::Exp, "s"), PT("loop", "Loop", false),
                                      P("velAmt", "Velocity amount", 0, 1, 0)})));
  r.push_back(selectable(def<Follower>("env.follow", "Follower", E, "EnvelopeFollower",
                                       "Audio in, envelope and threshold gate out.", Rate::Voice, {In("in", "In")},
                                       {Out("env", "Env", PortKind::Cv), Out("gate", "Gate", PortKind::Gate)},
                                       {P("atk", "Attack", 0.1f, 200, 5, Curve::Exp, "ms"),
                                        P("rel", "Release", 1, 2000, 120, Curve::Exp, "ms"), P("gain", "Gain", 0, 8, 2),
                                        P("thresh", "Gate threshold", 0, 1, 0.2f)})));
  r.push_back(selectable(def<Lfo>("mod.lfo", "LFO", M, "Phasor, XorShift32, transport divisions",
                                  "Five shapes plus stepped random. Tempo-locks to the clock when Sync is on.",
                                  Rate::Voice, {GateIn(), In("rate", "Rate CV (oct)", PortKind::Cv)},
                                  {Out("out", "Out", PortKind::Cv), Out("uni", "Unipolar", PortKind::Cv)},
                                  {P("rate", "Rate", 0.01f, 50, 2, Curve::Exp, "Hz"), PT("sync", "Tempo sync", false),
                                   PE("shape", "Shape", {"Sine", "Triangle", "Ramp up", "Ramp down", "Square", "Random"}, 0),
                                   PE("div", "Division", divisionLabels(), 2), P("depth", "Depth", 0, 1, 1),
                                   PT("retrig", "Retrigger on gate", false), P("spread", "Voice phase spread", 0, 1, 0),
                                   P("phase", "Phase", 0, 1, 0)})));
  r.push_back(selectable(def<RandCubic>("mod.randcubic", "Smooth Random", M, "lfo_randcubic recipe",
                                        "C1-smooth random wander, like breath.", Rate::Voice,
                                        {In("rate", "Rate CV (oct)", PortKind::Cv)},
                                        {Out("out", "Out", PortKind::Cv), Out("uni", "Unipolar", PortKind::Cv)},
                                        {P("rate", "Rate", 0.01f, 40, 1, Curve::Exp, "Hz"), P("depth", "Depth", 0, 1, 1)})));
  r.push_back(selectable(def<Hesitate>("mod.hesitate", "Hesitate", M, "lfo_hesitate recipe",
                                       "Rests, then glides to a correlated new value.", Rate::Voice,
                                       {In("rate", "Rate CV (oct)", PortKind::Cv)},
                                       {Out("out", "Out", PortKind::Cv), Out("uni", "Unipolar", PortKind::Cv)},
                                       {P("rate", "Rate", 0.01f, 20, 0.5f, Curve::Exp, "Hz"), P("linger", "Linger", 0, 0.95f, 0.5f),
                                        P("memory", "Memory", -0.99f, 0.99f, 0.3f), P("depth", "Depth", 0, 1, 1)})));
  r.push_back(selectable(def<Lorenz>("mod.lorenz", "Lorenz", M, "chaos_lorenz recipe",
                                     "Lorenz attractor with AGC: slow CV to audio growl.", Rate::Global,
                                     {In("rate", "Rate CV (oct)", PortKind::Cv)},
                                     {Out("x", "X", PortKind::Cv), Out("y", "Y", PortKind::Cv), Out("z", "Z", PortKind::Cv)},
                                     {P("rate", "Rate", 0.0001f, 0.02f, 0.0005f, Curve::Exp), P("depth", "Depth", 0, 1, 1)})));
  r.push_back(selectable(def<Wander>("mod.wander", "Wander", M, "cv_wander recipe, LinearSmoother",
                                     "Random walk with spring-back and rare jumps.", Rate::Global, {},
                                     {Out("out", "Out", PortKind::Cv), Out("uni", "Unipolar", PortKind::Cv)},
                                     {P("spring", "Spring", 0.0001f, 0.05f, 0.002f, Curve::Exp),
                                      P("step", "Step", 0.001f, 0.2f, 0.03f, Curve::Exp), P("depth", "Depth", 0, 1, 1)})));
  r.push_back(selectable(def<Vca>("util.vca", "VCA", U, "(engine)", "Input times CV (CV unpatched = 1).", Rate::Voice,
                                  {In("in", "In"), In("cv", "CV", PortKind::Cv)}, {Out("out", "Out")},
                                  {P("level", "Level", 0, 2, 1), PT("expo", "Squared response", false)})));
  r.push_back(selectable(def<Mixer>("util.mix", "Mixer", U, "(engine)", "Four inputs, four levels.", Rate::Voice,
                                    {In("a", "A"), In("b", "B"), In("c", "C"), In("d", "D")}, {Out("out", "Out")},
                                    {P("a", "Level A", 0, 2, 1), P("b", "Level B", 0, 2, 1), P("c", "Level C", 0, 2, 1),
                                     P("d", "Level D", 0, 2, 1), P("master", "Master", 0, 2, 1)})));
  r.push_back(selectable(def<CvUtil>("util.cv", "Attenuverter", U, "(engine)", "Scale, offset, rectify.", Rate::Voice,
                                     {In("in", "In", PortKind::Cv)}, {Out("out", "Out", PortKind::Cv)},
                                     {P("scale", "Scale", -4, 4, 1), P("offset", "Offset", -4, 4, 0),
                                      PE("mode", "Mode", {"Linear", "Absolute", "Clamp 0..1"}, 0)})));
  r.push_back(selectable(def<Slew>("util.slew", "Slew", U, "smooth_catchup recipe, LinearSmoother",
                                   "Glide for pitch or CV.", Rate::Voice, {In("in", "In", PortKind::Cv)},
                                   {Out("out", "Out", PortKind::Cv)},
                                   {P("time", "Time", 0.001f, 4, 0.08f, Curve::Exp, "s"),
                                    PE("mode", "Mode", {"Analog catch-up", "Linear"}, 0)})));
  r.push_back(selectable(def<Quantizer>("util.quant", "Quantizer", U, "kScaleTable, kScaleNames",
                                        "Snaps pitch to one of rpDSPx86's 13 scales. Clock input makes it sample-and-hold.",
                                        Rate::Voice, {In("in", "Pitch in", PortKind::Pitch), In("clock", "Clock", PortKind::Gate)},
                                        {Out("out", "Pitch out", PortKind::Pitch)},
                                        {PE("scale", "Scale", scaleLabels(), 0), PE("root", "Root", noteLabels(), 0),
                                         P("transpose", "Transpose", -24, 24, 0, Curve::Int, "st")})));
  r.push_back(selectable(def<SampleHold>("util.sh", "Sample & Hold", U, "XorShift32",
                                         "Samples its input (or noise when unpatched) on each trigger.", Rate::Voice,
                                         {In("in", "In", PortKind::Cv), In("trig", "Trigger", PortKind::Gate, Normal::Gate)},
                                         {Out("out", "Out", PortKind::Cv)}, {P("level", "Level", 0, 1, 1)})));
  {
    auto d = def<Sequencer>("seq.gates", "Rhythm Sequencer", Q,
                            "RhythmGateSequencer, GatePattern, ParameterTrack, transport, kScaleTable",
                            "Tempo-locked gates from eight rhythms or a custom mask, plus Sample & Hold pitch: a seeded random note held each step, on a scale.",
                            Rate::Global, {In("select", "Pattern CV", PortKind::Cv)},
                            {Out("gate", "Gate", PortKind::Gate), Out("pitch", "S&H pitch", PortKind::Pitch),
                             Out("step", "Step ramp", PortKind::Cv), Out("trig", "Trigger", PortKind::Gate)},
                            {PE("div", "Division", divisionLabels(), 6), P("len", "Gate length", 0.05f, 1, 0.5f),
                             PI("steps", "Steps", 1, 16, 16), P("pattern", "Pattern", 0, 1, 0),
                             PI("mask", "Custom mask", 0, 65535, 0x9249), PT("custom", "Use custom mask", false),
                             PI("seed", "S&H seed", 0, 9999, 7), PI("range", "S&H range", 1, 15, 8),
                             PE("scale", "S&H scale", scaleLabels(), 5), P("root", "S&H root", -24, 24, 0, Curve::Int, "st")});
    r.push_back(d);
  }
  r.push_back(selectable(def<StepLanes>(
      "seq.lanes", "Step Lanes", Q, "(engine) step sequencer lanes",
      "The part's step sequencer: Filter (bipolar) and Mod A-D lanes. Per voice it holds the step that started the note; global, it follows the lanes.",
      Rate::Voice, {},
      {Out("filter", "Filter", PortKind::Cv), Out("moda", "Mod A", PortKind::Cv), Out("modb", "Mod B", PortKind::Cv),
       Out("modc", "Mod C", PortKind::Cv), Out("modd", "Mod D", PortKind::Cv)},
      {P("depth", "Depth", 0, 1, 1)})));
  {
    auto d = def<Motion>("seq.motion", "Motion Recorder", Q, "JoystickRecorder, cubicLagrangeInterpolate",
                         "Records two CVs (say, two macros) and loops them, smoothed.", Rate::Global,
                         {In("x", "X in", PortKind::Cv), In("y", "Y in", PortKind::Cv)},
                         {Out("x", "X", PortKind::Cv), Out("y", "Y", PortKind::Cv)},
                         {PT("rec", "Record", false), P("interval", "Interval", 5, 200, 20, Curve::Exp, "ms")});
    d.readouts = 2;
    r.push_back(d);
  }
}

}  // namespace alembic::mods
