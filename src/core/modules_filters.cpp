// Filters and shapers: rpDSPx86 filter classes and recipes, the comb
// and allpass templates, and the waveshaping / ring-mod / octave recipes.

#include "core/modules_common.h"
#include "core/moog_ladder_desktop.h"
#include "rpdspx86/DSPFunctions.h"
#include "rpdspx86/effects.h"
#include "rpdspx86/filter.h"
#include "rpdspx86/frequency_shifter.h"
#include "rpdspx86/ladder.h"

namespace alembic::mods {
namespace {

// CV windows stay anchored to the logical block even when gate-modulated
// parameters split processing inside a cell. Parameters follow each span;
// the biquad keeps its slew on the original control ticks for stability.
constexpr int kSub = 8;

// Shared cutoff law: base Hz * 2^(cv * cvAmt + keyTrack * notePitch).
std::vector<PortSpec> filterInputs() {
  return {In("in", "In"), In("cv", "Cutoff CV (oct)", PortKind::Cv), PitchIn(),
          In("rcv", "Resonance CV", PortKind::Cv)};
}
std::vector<ParamSpec> cutoffParams(float defHz) {
  return {P("cutoff", "Cutoff", 10, 16000, defHz, Curve::Exp, "Hz"), P("cvAmt", "CV amount", -8, 8, 4, Curve::Linear, "oct"),
          P("track", "Key track", 0, 1, 0)};
}
inline int subFrames(const ProcessArgs& a, int start) {
  return std::min(kSub - (a.blockOffset + start) % kSub, a.frames - start);
}
inline float subMean(const ProcessArgs& a, int port, int start) {
  const int cell = (a.blockOffset + start) / kSub * kSub;
  const int len = std::min(kSub, a.fullFrames() - cell);
  return blockMean(a.fullInput(port) + cell, len);
}
inline float cutoffAt(const ProcessArgs& a, int start) {
  const float oct = subMean(a, 1, start) * a.p[1] + a.p[2] * subMean(a, 2, start);
  return clampHz(a.p[0] * exp2Fast(oct), a.sampleRate);
}

// --- filt.ladder: LadderFilter --------------------------------------------------
struct Ladder final : ModuleDsp {
  rpdspx86::LadderFilter f;
  void prepare(float sr) override {
    f.prepare(sr);
    f.reset();
  }
  void reset() override { f.reset(); }
  void process(ProcessArgs& a) override {
    f.setMode(static_cast<rpdspx86::LadderFilter::Mode>(int(a.p[3])));
    f.setInputDrive(a.p[5]);
    f.setPassbandGain(a.p[6]);
    for (int s = 0; s < a.frames;) {
      const int len = subFrames(a, s);
      f.setFreq(cutoffAt(a, s));
      f.setRes(std::clamp(a.p[4] + subMean(a, 3, s), 0.f, 1.8f));
      for (int n = s; n < s + len; ++n) a.out[0][n] = f.process(a.in[0][n]);
      s += len;
    }
  }
};

// --- filt.moog: DesktopMoogLadder -------------------------------------------------------
// Controls are read every sample (audio-rate filter FM). Only the knobs are
// smoothed (~5 ms, cutoff in octaves), so patched CV keeps its full bandwidth.
// Drive keeps the level steady above 1; Level is a plain output gain.
struct MoogDesktop final : ModuleDsp {
  alembic::dsp::DesktopMoogLadder f;
  float sr = 48000;
  int os = 4;
  float knobOct = 0, knobRes = 0, knobDrive = 1, knobLevel = 1;
  float smooth = 1;
  bool primed = false;
  static int factorFor(float p) { return p < 0.5f ? 2 : p < 1.5f ? 4 : 8; }
  void prepare(float s) override {
    sr = s;
    smooth = rateForSeconds(0.0075f, sr);
    f.prepare(sr, os);
    primed = false;
  }
  void reset() override {
    f.reset();
    primed = false;
  }
  void process(ProcessArgs& a) override {
    const int want = factorFor(a.p[7]);
    if (want != os) {
      os = want;
      f.setOversampling(os);
    }
    f.setMode(static_cast<alembic::dsp::DesktopMoogLadder::Mode>(std::clamp(int(a.p[3]), 0, 5)));
    f.setCompensation(a.p[6]);
    const float oct = std::log2(std::max(a.p[0], 1.f));
    if (!primed) {
      knobOct = oct;
      knobRes = a.p[4];
      knobDrive = a.p[5];
      knobLevel = a.p[8];
      primed = true;
    }
    for (int n = 0; n < a.frames; ++n) {
      knobOct += (oct - knobOct) * smooth;
      knobRes += (a.p[4] - knobRes) * smooth;
      knobDrive += (a.p[5] - knobDrive) * smooth;
      knobLevel += (a.p[8] - knobLevel) * smooth;
      f.setDrive(knobDrive);
      const float cvOct = a.in[1][n] * a.p[1] + a.p[2] * a.in[2][n];
      const float fc = exp2Fast(std::clamp(knobOct + cvOct, 2.f, 15.f));
      a.out[0][n] = f.process(a.in[0][n], fc, knobRes + a.in[3][n]) * knobLevel;
    }
  }
};

// --- filt.svf: StateVariableFilter (three outputs) ------------------------------------
struct Svf final : ModuleDsp {
  rpdspx86::StateVariableFilter f;
  void prepare(float sr) override {
    f.prepare(sr);
    f.reset();
  }
  void reset() override { f.reset(); }
  void process(ProcessArgs& a) override {
    for (int s = 0; s < a.frames;) {
      const int len = subFrames(a, s);
      f.setCutoffResonance(cutoffAt(a, s), std::clamp(a.p[3] + subMean(a, 3, s), 0.f, 0.98f));
      for (int n = s; n < s + len; ++n) {
        const auto y = f.process(a.in[0][n]);
        a.out[0][n] = y.lowpass;
        a.out[1][n] = y.bandpass;
        a.out[2][n] = y.highpass;
      }
      s += len;
    }
  }
};

// --- filt.biquad: BiquadLowpass -----------------------------------------------------
struct Biquad final : ModuleDsp {
  rpdspx86::BiquadLowpass f;
  // Slewed log2 cutoff and Q: direct-form biquads can blow up under large coefficient jumps.
  float logFc = -1, logQ = -100;
  void prepare(float sr) override {
    f.prepare(sr);
    reset();
  }
  void reset() override {
    f.reset();
    logFc = -1;
    logQ = -100;
  }
  void process(ProcessArgs& a) override {
    for (int s = 0; s < a.frames;) {
      const int len = subFrames(a, s);
      // Gate edges inside a cell take effect at the next control tick, never
      // adding another 0.25-octave slew step within the same eight samples.
      if ((a.blockOffset + s) % kSub == 0) {
        const float target = std::log2(std::clamp(cutoffAt(a, s), 10.f, a.sampleRate * 0.4f));
        logFc = logFc < 0 ? target : logFc + std::clamp(target - logFc, -0.25f, 0.25f);
        f.setCutoff(std::exp2(logFc));
        const float qT = std::log2(std::clamp(a.p[3] * exp2Fast(subMean(a, 3, s) * 2.f), 0.1f, 20.f));
        logQ = logQ < -50 ? qT : logQ + std::clamp(qT - logQ, -0.25f, 0.25f);
        f.setQ(std::exp2(logQ));
      }
      for (int n = s; n < s + len; ++n) a.out[0][n] = f.process(a.in[0][n]);
      s += len;
    }
  }
};

// --- filt.onepole: OnePoleLowpass + DcBlocker ------------------------------------------
struct OnePole final : ModuleDsp {
  rpdspx86::OnePoleLowpass lp;
  rpdspx86::DcBlocker hp;
  void prepare(float sr) override {
    lp.prepare(sr);
    hp.prepare(sr);
    reset();
  }
  void reset() override {
    lp.reset();
    hp.reset();
  }
  void process(ProcessArgs& a) override {
    for (int s = 0; s < a.frames;) {
      const int len = subFrames(a, s);
      const float fc = cutoffAt(a, s);
      lp.setCutoff(fc);
      hp.setCutoff(fc);
      for (int n = s; n < s + len; ++n) {
        a.out[0][n] = lp.process(a.in[0][n]);
        a.out[1][n] = hp.process(a.in[0][n]);
      }
      s += len;
    }
  }
};

// --- filt.diode: filt_diodesvf ----------------------------------------------------------
struct Diode final : ModuleDsp {
  float st[2] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = 0; }
  void process(ProcessArgs& a) override {
    // The trapezoidal recipe stays stable at higher cutoffs than the original Chamberlin filter.
    const float maxW = a.p[4] > 0.5f ? 0.98f * rpdspx86::kPi : 0.89f;
    for (int s = 0; s < a.frames;) {
      const int len = subFrames(a, s);
      const float w = std::clamp(rpdspx86::kTwoPi * cutoffAt(a, s) / a.sampleRate, 0.f, maxW);
      // Resonance 1 removes damping entirely and can build under sustained input.
      const float res = std::clamp(a.p[3] + subMean(a, 3, s), 0.f, 0.98f);
      for (int n = s; n < s + len; ++n) a.out[0][n] = rpdspx86::filt_diodesvf(a.in[0][n], w, res, st);
      s += len;
    }
  }
};

// --- filt.vowel: filt_vowel -------------------------------------------------------------
struct Vowel final : ModuleDsp {
  float st[4] = {};
  float sr = 48000;
  void prepare(float s) override {
    sr = s;
    reset();
  }
  void reset() override { st[0] = st[1] = st[2] = st[3] = 0; }
  void process(ProcessArgs& a) override {
    // The factory scales both formants by 48000 / rate. Shift their Hz together.
    const float formantRate = sr / exp2Fast(a.p[2] / 12.f);
    for (int s = 0; s < a.frames;) {
      const int len = subFrames(a, s);
      const float v = std::clamp(a.p[0] + subMean(a, 1, s) * 4.f, 0.f, 4.f);
      const auto c = rpdspx86::make_filt_vowel_coefficients(v, formantRate);
      for (int n = s; n < s + len; ++n) a.out[0][n] = rpdspx86::filt_vowel(a.in[0][n], c, st) * a.p[1];
      s += len;
    }
  }
};

// --- filt.comb: CombFilter + AllpassFilter, tuned to the note -------------------------------
constexpr size_t kCombCapacity = 4096;
struct Comb final : ModuleDsp {
  rpdspx86::CombFilter<kCombCapacity> comb;
  rpdspx86::AllpassFilter<kCombCapacity> allpass;
  void prepare(float) override { reset(); }
  void reset() override {
    comb.reset();
    allpass.reset();
  }
  void process(ProcessArgs& a) override {
    const float hz = std::max(10.f, hzFromVoct(blockInputMean(a, 1) + a.p[0] / 12.f));
    const size_t d = size_t(std::clamp(a.sampleRate / hz, 2.f, float(kCombCapacity - 1)));
    comb.setDelaySamples(d);
    comb.setFeedback(std::clamp(a.p[1] + blockInputMean(a, 2), -0.99f, 0.99f));
    allpass.setDelaySamples(std::max<size_t>(1, size_t(float(d) * a.p[3])));
    allpass.setFeedback(a.p[2]);
    const float mix = a.p[4];
    for (int n = 0; n < a.frames; ++n) {
      const float wet = allpass.process(comb.process(a.in[0][n]));
      a.out[0][n] = a.in[0][n] * (1.f - mix) + wet * mix;
    }
  }
};

// --- shape.drive: Waveshaper ----------------------------------------------------------------
struct Drive final : ModuleDsp {
  rpdspx86::Waveshaper ws;
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    ws.setDrive(std::max(0.1f, a.p[0] * exp2Fast(blockInputMean(a, 1) * 2.f)));
    ws.setOutputGain(a.p[1]);
    for (int n = 0; n < a.frames; ++n) a.out[0][n] = ws.process(a.in[0][n]);
  }
};

// --- shape.fold: fx_memoryfold ------------------------------------------------------------
struct Fold final : ModuleDsp {
  float st[1] = {};
  float sr = 48000;
  void prepare(float s) override {
    sr = s;
    reset();
  }
  void reset() override { st[0] = 0; }
  void process(ProcessArgs& a) override {
    const float rate = rateForSeconds(a.p[2], sr);
    for (int n = 0; n < a.frames; ++n) {
      const float drive = std::clamp(a.p[0] + a.in[1][n] * 4.f, 1.f, 12.f);
      a.out[0][n] = rpdspx86::fx_memoryfold(a.in[0][n], drive, a.p[1], rate, st);
    }
  }
};

// --- shape.ring: ringmod_diode ----------------------------------------------------------
struct Ring final : ModuleDsp {
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    for (int n = 0; n < a.frames; ++n) {
      const float bias = std::clamp(a.p[0] + a.in[2][n], 0.f, 1.f);
      a.out[0][n] = rpdspx86::ringmod_diode(a.in[0][n], a.in[1][n], bias) * a.p[1];
    }
  }
};

// --- shape.octdown: pitch_octdown --------------------------------------------------------
struct OctDown final : ModuleDsp {
  float st[3] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = st[2] = 0; }
  void process(ProcessArgs& a) override {
    for (int n = 0; n < a.frames; ++n) a.out[0][n] = rpdspx86::pitch_octdown(a.in[0][n], a.p[0], st);
  }
};

// --- shape.shift: FrequencyShifter (control rate) or fx_freqshift (audio rate) -----------
struct Shift final : ModuleDsp {
  rpdspx86::FrequencyShifter fixed;
  float st[35] = {};
  void prepare(float sr) override {
    fixed.prepare(sr);
    reset();
  }
  void reset() override {
    fixed.reset();
    for (float& s : st) s = 0;
  }
  void process(ProcessArgs& a) override {
    // rpDSPx86's convention: positive shifts down. The module's knob shifts up for positive values.
    const float mix = a.p[2];
    if (a.connected[1]) {
      for (int n = 0; n < a.frames; ++n) {
        const float hz = a.p[0] + a.in[1][n] * a.p[1];
        const float y = rpdspx86::fx_freqshift(a.in[0][n], -hz / a.sampleRate, st);
        a.out[0][n] = a.in[0][n] * (1.f - mix) + y * mix;
      }
    } else {
      fixed.setShiftHz(-a.p[0]);
      for (int n = 0; n < a.frames; ++n) a.out[0][n] = a.in[0][n] * (1.f - mix) + fixed.process(a.in[0][n]) * mix;
    }
  }
};

}  // namespace

void registerFilters(std::vector<ModuleDef>& r) {
  const char* F = "Filters";
  const char* S = "Shapers";
  {
    auto params = cutoffParams(1200);
    params.push_back(PE("mode", "Mode", {"LP24", "LP12", "BP24", "BP12", "HP24", "HP12"}, 0));
    params.push_back(P("res", "Resonance", 0, 1.8f, 0.3f));
    params.push_back(P("drive", "Drive", 0, 4, 1));
    params.push_back(P("pbg", "Passband gain", 0, 0.5f, 0.25f));
    r.push_back(def<Ladder>("filt.ladder", "Ladder", F, "LadderFilter",
                            "4x oversampled ladder with six responses, drive and self-oscillation.", Rate::Voice,
                            filterInputs(), {Out("out", "Out")}, params));
  }
  {
    auto params = cutoffParams(1200);
    params.push_back(PE("mode", "Mode", {"LP24", "LP12", "BP24", "BP12", "HP24", "HP12"}, 0));
    params.push_back(P("res", "Resonance", 0, 1.2f, 0.3f));
    params.push_back(P("drive", "Drive", 0.1f, 8, 1, Curve::Exp));
    params.push_back(P("comp", "Bass compensation", 0, 1, 0.5f));
    params.push_back(PE("quality", "Oversampling", {"2x", "4x", "8x"}, 1));
    params.back().modulatable = false;
    params.push_back(P("level", "Level", 0, 4, 1));
    r.push_back(def<MoogDesktop>(
        "filt.moog", "Desktop Moog Ladder", F, "DesktopMoogLadder",
        "Nonlinear zero-delay-feedback transistor ladder, half-band oversampled, audio-rate cutoff. "
        "Resonance 1 self-oscillates at the cutoff.",
        Rate::Voice, filterInputs(), {Out("out", "Out")}, params));
  }
  {
    auto params = cutoffParams(1500);
    params.push_back(P("res", "Resonance", 0, 0.98f, 0.3f));
    r.push_back(def<Svf>("filt.svf", "State Variable", F, "StateVariableFilter",
                         "Low, band and high outputs at once.", Rate::Voice, filterInputs(),
                         {Out("lp", "Low"), Out("bp", "Band"), Out("hp", "High")}, params));
  }
  {
    auto params = cutoffParams(2000);
    params.push_back(P("q", "Q", 0.1f, 20, 0.707f, Curve::Exp));
    r.push_back(def<Biquad>("filt.biquad", "Biquad LP", F, "BiquadLowpass", "Clean 12 dB low-pass.", Rate::Voice,
                            filterInputs(), {Out("out", "Out")}, params));
  }
  {
    auto d = def<OnePole>("filt.onepole", "One Pole", F, "OnePoleLowpass, DcBlocker",
                          "Gentle 6 dB low-pass and high-pass (the DC blocker, tuned).", Rate::Voice, filterInputs(),
                          {Out("lp", "Low"), Out("hp", "High")}, cutoffParams(800));
    d.rateSelectable = true;
    r.push_back(d);
  }
  {
    auto params = cutoffParams(900);
    params.push_back(P("res", "Resonance", 0, 1, 0.6f));
    params.push_back(PE("range", "Cutoff range", {"Classic", "Extended"}));
    r.push_back(def<Diode>("filt.diode", "Diode SVF", F, "filt_diodesvf recipe",
                            "Soft-clipped resonance: a mellow acid low-pass. Extended range opens up the cutoff.",
                            Rate::Voice, filterInputs(),
                            {Out("out", "Out")}, params));
  }
  r.push_back(def<Vowel>("filt.vowel", "Vowel", F, "filt_vowel recipe", "Two formants that morph a-e-i-o-u and shift together.",
                          Rate::Voice, {In("in", "In"), In("cv", "Vowel CV", PortKind::Cv)}, {Out("out", "Out")},
                          {P("vowel", "Vowel", 0, 4, 1), P("gain", "Gain", 0, 4, 1.5f),
                           P("shift", "Formant shift", -12, 12, 0, Curve::Linear, "st")}));
  r.push_back(def<Comb>("filt.comb", "Tuned Comb", F, "CombFilter, AllpassFilter",
                        "Comb tuned to the note with an allpass smear: metallic and flanged colours.", Rate::Voice,
                        {In("in", "In"), PitchIn(), In("fbcv", "Feedback CV", PortKind::Cv)}, {Out("out", "Out")},
                        {P("tune", "Tune", -24, 24, 0, Curve::Int, "st"), P("fb", "Feedback", -0.99f, 0.99f, 0.8f),
                         P("apfb", "Allpass feedback", -0.9f, 0.9f, 0.4f), P("apLen", "Allpass length", 0.05f, 1, 0.37f),
                         P("mix", "Mix", 0, 1, 1)}));
  r.push_back(def<Drive>("shape.drive", "Drive", S, "Waveshaper", "Loudness-normalised tanh drive.", Rate::Voice,
                         {In("in", "In"), In("cv", "Drive CV", PortKind::Cv)}, {Out("out", "Out")},
                         {P("drive", "Drive", 0.1f, 20, 2, Curve::Exp), P("gain", "Output", 0, 2, 1)}));
  r.push_back(def<Fold>("shape.fold", "Memory Fold", S, "fx_memoryfold recipe",
                        "Wavefolder around a bias that remembers recent input.", Rate::Voice,
                        {In("in", "In"), In("cv", "Drive CV", PortKind::Cv)}, {Out("out", "Out")},
                        {P("drive", "Drive", 1, 8, 2.5f), P("memory", "Memory", 0, 1, 0.3f),
                         P("tau", "Memory time", 0.0005f, 1, 0.02f, Curve::Exp, "s")}));
  r.push_back(def<Ring>("shape.ring", "Diode Ring", S, "ringmod_diode recipe",
                        "Transformer-style ring mod with carrier bleed.", Rate::Voice,
                        {In("in", "In"), In("carrier", "Carrier"), In("bias", "Bias CV", PortKind::Cv)},
                        {Out("out", "Out")}, {P("bias", "Bias", 0, 1, 0.3f), P("gain", "Gain", 0, 4, 1)}));
  r.push_back(def<OctDown>("shape.octdown", "Octave Down", S, "pitch_octdown recipe",
                           "Analog-style sub octave that follows the input's envelope.", Rate::Voice, {In("in", "In")},
                           {Out("out", "Out")}, {P("mix", "Sub mix", 0, 1, 0.5f)}));
  {
    auto d = def<Shift>("shape.shift", "Frequency Shift", S, "FrequencyShifter, fx_freqshift recipe",
                        "Single-sideband shift. Patch the CV input for audio-rate shifting.", Rate::Voice,
                        {In("in", "In"), In("cv", "Shift CV", PortKind::Cv)}, {Out("out", "Out")},
                        {P("hz", "Shift", -2000, 2000, 7, Curve::Linear, "Hz"), P("cvHz", "CV range", 0, 2000, 200, Curve::Linear, "Hz"),
                         P("mix", "Mix", 0, 1, 1)});
    d.rateSelectable = true;
    r.push_back(d);
  }
}

}  // namespace alembic::mods
