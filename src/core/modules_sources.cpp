// Sources: rpDSPx86 oscillator classes and recipes as modules.

#include "core/modules_common.h"
#include "rpdspx86/DSPFunctions.h"
#include "rpdspx86/filter.h"
#include "rpdspx86/hypersaw.h"
#include "rpdspx86/oscillator.h"

namespace alembic::mods {
namespace {

// Shared pitch handling: pitch input (normalled to the note) + octave/semi/fine
// + exponential FM input scaled by the FM amount (octaves per unit).
std::vector<ParamSpec> tuneParams() {
  return {PI("oct", "Octave", -4, 4, 0), P("semi", "Semitone", -12, 12, 0, Curve::Int, "st"),
          P("fine", "Fine", -100, 100, 0, Curve::Linear, "ct"),
          P("fmAmt", "FM amount", 0, 4, 1, Curve::Linear, "oct")};
}
constexpr int kTuneParams = 4;

inline float tunedVoct(const ProcessArgs& a, int n) {
  const float* p = a.p;
  return a.in[0][n] + p[0] + p[1] / 12.f + p[2] / 1200.f + a.in[1][n] * p[3];
}
inline float tunedInc(const ProcessArgs& a, int n) {
  return std::clamp(hzFromVoct(tunedVoct(a, n)) / a.sampleRate, 0.f, 0.49f);
}

std::vector<PortSpec> tuneInputs(std::initializer_list<PortSpec> more = {}) {
  std::vector<PortSpec> v{PitchIn(), In("fm", "FM (V/oct)", PortKind::Cv)};
  v.insert(v.end(), more.begin(), more.end());
  return v;
}

// --- osc.basic: Phasor, Sine, Triangle, Saw, Square -----------------------------
struct BasicOsc final : ModuleDsp {
  rpdspx86::SineOscillator sine;
  rpdspx86::TriangleOscillator tri;
  rpdspx86::SawOsc saw;
  rpdspx86::SquareOsc square;
  rpdspx86::Phasor ramp;
  rpdspx86::BSplineSawOsc bandLimitedSaw;
  bool bandLimitedSawActive = false;
  static float pulseEdge(float phase, float inc) {
    if (phase < inc) {
      const float t = phase / inc - 1.f;
      return -t * t;
    }
    if (phase > 1.f - inc) {
      const float t = (phase - 1.f) / inc + 1.f;
      return t * t;
    }
    return 0.f;
  }
  void prepare(float sr) override {
    sine.prepare(sr);
    tri.prepare(sr);
    saw.prepare(sr);
    square.prepare(sr);
    ramp.prepare(sr);
    bandLimitedSaw.prepare(sr);
  }
  void reset() override {
    sine.reset();
    tri.reset();
    saw.reset();
    square.reset();
    ramp.reset();
    bandLimitedSawActive = false;
  }
  void process(ProcessArgs& a) override {
    const int wave = int(a.p[kTuneParams]);
    const float pw = a.p[kTuneParams + 1];
    const bool bandLimited = a.p[kTuneParams + 2] > 0.5f;
    if (bandLimited && wave == 2 && !bandLimitedSawActive) bandLimitedSaw.reset(ramp.phase());
    bandLimitedSawActive = bandLimited && wave == 2;
    for (int n = 0; n < a.frames; ++n) {
      const float hz = clampHz(hzFromVoct(tunedVoct(a, n)), a.sampleRate);
      ramp.setFreq(hz);
      const float phase = ramp.process();
      float y = 0;
      switch (wave) {
        case 0: sine.setFreq(hz); y = sine.process(); break;
        case 1: tri.setFreq(hz); y = tri.process(); break;
        case 2:
          if (bandLimited) {
            bandLimitedSaw.setFreq(hz);
            y = bandLimitedSaw.process();
          } else {
            saw.setFreq(hz);
            y = saw.process();
          }
          break;
        default: {
          const float width = std::clamp(pw + a.in[2][n] * 0.5f, 0.01f, 0.99f);
          if (bandLimited) {
            // A stateless PolyBLEP correction cannot accumulate missed edges under fast PWM.
            const float inc = hz / a.sampleRate;
            const float falling = phase - width;
            y = (falling < 0.f ? 1.f : -1.f) + pulseEdge(phase, inc) -
                pulseEdge(falling < 0.f ? falling + 1.f : falling, inc);
          } else {
            square.setFreq(hz);
            square.setPWM(width);
            y = square.process();
          }
          break;
        }
      }
      a.out[0][n] = y;
      a.out[1][n] = phase;
    }
  }
};

// --- osc.bspline: band-limited BSplineSawOsc / BSplineSquareOsc -----------------
struct BSplineOsc final : ModuleDsp {
  rpdspx86::BSplineSawOsc saw;
  rpdspx86::BSplineSquareOsc square;
  void prepare(float sr) override {
    saw.prepare(sr);
    square.prepare(sr);
    reset();
  }
  void reset() override {
    saw.reset();
    square.reset();
  }
  void process(ProcessArgs& a) override {
    const bool sq = a.p[kTuneParams] > 0.5f;
    saw.setLeak(a.p[kTuneParams + 2]);
    for (int n = 0; n < a.frames; ++n) {
      const float hz = clampHz(hzFromVoct(tunedVoct(a, n)), a.sampleRate);
      if (sq) {
        square.setFreq(hz);
        square.setPWM(std::clamp(a.p[kTuneParams + 1] + a.in[2][n] * 0.5f, 0.01f, 0.99f));
        a.out[0][n] = square.process();
      } else {
        saw.setFreq(hz);
        a.out[0][n] = saw.process();
      }
    }
  }
};

// --- osc.sync: HardSyncSaw -----------------------------------------------------
struct SyncOsc final : ModuleDsp {
  rpdspx86::HardSyncSaw osc;
  void prepare(float sr) override {
    osc.prepare(sr);
    osc.reset();
  }
  void reset() override { osc.reset(); }
  void process(ProcessArgs& a) override {
    const float ratio = a.p[kTuneParams];
    for (int n = 0; n < a.frames; ++n) {
      const float v = tunedVoct(a, n);
      const float master = clampHz(hzFromVoct(v), a.sampleRate);
      const float slave = clampHz(hzFromVoct(v + (ratio + a.in[2][n] * 12.f) / 12.f), a.sampleRate);
      osc.setMasterFrequency(master);
      osc.setSlaveFrequency(slave);
      a.out[0][n] = osc.process();
    }
  }
};

// --- osc.hypersaw: Hypersaw ----------------------------------------------------
struct HypersawOsc final : ModuleDsp {
  rpdspx86::Hypersaw osc;
  Edge gate;
  bool seeded = false;
  void prepare(float sr) override {
    osc.prepare(sr);
    gate = {};
  }
  void reset() override {
    osc.reset();
    gate = {};
  }
  void process(ProcessArgs& a) override {
    if (!seeded) {
      osc.reseed(laneSeed(a, 7));
      osc.trigger();
      seeded = true;
    }
    osc.setDetune(std::clamp(a.p[kTuneParams] + blockInputMean(a, 2), 0.f, 1.f));
    osc.setMix(a.p[kTuneParams + 1]);
    // Keep block-rate input pitch/FM, but apply the current span's tuning.
    // Hypersaw recomputes seven increments per setFreq.
    const float voct = a.fullInput(0)[0] + a.p[0] + a.p[1] / 12.f + a.p[2] / 1200.f +
                       a.fullInput(1)[0] * a.p[3];
    osc.setFreq(clampHz(hzFromVoct(voct), a.sampleRate));
    for (int n = 0; n < a.frames; ++n) {
      if (gate.step(a.in[3][n]) > 0 && a.p[kTuneParams + 2] > 0.5f) osc.trigger();
      a.out[0][n] = osc.process();
    }
  }
};

// --- osc.noise: NoiseOscillator + OnePoleLowpass ---------------------------------
struct NoiseSrc final : ModuleDsp {
  rpdspx86::NoiseOscillator noise;
  rpdspx86::OnePoleLowpass lp;
  bool seeded = false;
  void prepare(float sr) override {
    lp.prepare(sr);
    lp.reset();
  }
  void process(ProcessArgs& a) override {
    if (!seeded) {
      noise.reseed(laneSeed(a, 11));
      seeded = true;
    }
    lp.setCutoff(a.p[0]);
    const float lvl = a.p[1];
    for (int n = 0; n < a.frames; ++n) {
      const float w = noise.process() * lvl;
      a.out[0][n] = w;
      a.out[1][n] = lp.process(w) * 2.0f;
    }
  }
};

// --- Recipe oscillators ----------------------------------------------------------
struct PdMorph final : ModuleDsp {
  float st[1] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = 0; }
  void process(ProcessArgs& a) override {
    const auto c = rpdspx86::make_osc_pdmorph_coefficients(
        std::clamp(a.p[kTuneParams] + blockInputMean(a, 2), 0.f, 1.f));
    for (int n = 0; n < a.frames; ++n) a.out[0][n] = rpdspx86::osc_pdmorph(tunedInc(a, n), c, st);
  }
};

struct FbFm final : ModuleDsp {
  float st[3] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = st[2] = 0; }
  void process(ProcessArgs& a) override {
    const float fb = a.p[kTuneParams];
    const float idx = a.p[kTuneParams + 1];
    for (int n = 0; n < a.frames; ++n) {
      const float fbk = fb + a.in[3][n];
      a.out[0][n] = rpdspx86::osc_fbfm(tunedInc(a, n), fbk, a.in[2][n] * idx, st);
    }
  }
};

struct ChaosDrift final : ModuleDsp {
  float st[2] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = 0; }
  void process(ProcessArgs& a) override {
    for (int n = 0; n < a.frames; ++n)
      a.out[0][n] = rpdspx86::osc_chaosdrift(tunedInc(a, n), std::clamp(a.p[kTuneParams] + a.in[2][n], 0.f, 1.f), st);
  }
};

struct MorphTsq final : ModuleDsp {
  float st[1] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = 0; }
  void process(ProcessArgs& a) override {
    for (int n = 0; n < a.frames; ++n) {
      const float skew = std::clamp(a.p[kTuneParams] + a.in[2][n], -1.f, 1.f);
      const float drive = std::max(0.f, a.p[kTuneParams + 1] + a.in[3][n] * 4.f);
      a.out[0][n] = rpdspx86::osc_morphtsq(tunedInc(a, n), skew, drive, st);
    }
  }
};

struct TzFm final : ModuleDsp {
  float st[2] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = 0; }
  void process(ProcessArgs& a) override {
    const float index = a.p[kTuneParams];
    for (int n = 0; n < a.frames; ++n)
      a.out[0][n] = rpdspx86::osc_tzfm(tunedInc(a, n), a.in[2][n] * index, st);
  }
};

struct Dsf final : ModuleDsp {
  float st[2] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = 0; }
  void process(ProcessArgs& a) override {
    const float ratio = a.p[kTuneParams + 2] > 0.5f ? -a.p[kTuneParams] : a.p[kTuneParams];
    for (int n = 0; n < a.frames; ++n) {
      const float bright = std::clamp(a.p[kTuneParams + 1] + a.in[2][n], 0.f, 0.94f);
      a.out[0][n] = rpdspx86::osc_dsf(tunedInc(a, n), ratio, bright, st) * 0.7f;
    }
  }
};

struct Formant final : ModuleDsp {
  float st[4] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = st[2] = st[3] = 0; }
  void process(ProcessArgs& a) override {
    const float formantVoct = hzToVoct(a.p[kTuneParams]);
    const float track = a.p[kTuneParams + 2];
    for (int n = 0; n < a.frames; ++n) {
      const float v = tunedVoct(a, n);
      const float inc = std::clamp(hzFromVoct(v) / a.sampleRate, 0.f, 0.49f);
      const float fv = formantVoct + a.in[2][n] + track * a.in[0][n];
      const float finc = std::clamp(hzFromVoct(fv) / a.sampleRate, 0.f, 0.49f);
      a.out[0][n] = rpdspx86::osc_formant(inc, finc, a.p[kTuneParams + 1], st);
    }
  }
};

struct RevSync final : ModuleDsp {
  float st[3] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = st[2] = 0; }
  void process(ProcessArgs& a) override {
    for (int n = 0; n < a.frames; ++n) {
      const float ratio = std::max(0.f, a.p[kTuneParams] + a.in[2][n] * 4.f);
      a.out[0][n] = rpdspx86::osc_revsync(tunedInc(a, n), ratio, st);
    }
  }
};

struct Prism final : ModuleDsp {
  float st[1] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = 0; }
  void process(ProcessArgs& a) override {
    const float focus = std::clamp(a.p[kTuneParams] + blockInputMean(a, 2), 0.f, 1.f);
    const auto c = rpdspx86::make_osc_prism_coefficients(focus, a.p[kTuneParams + 1]);
    for (int n = 0; n < a.frames; ++n) a.out[0][n] = rpdspx86::osc_prism(tunedInc(a, n), c, st);
  }
};

std::vector<ParamSpec> withTune(std::initializer_list<ParamSpec> more) {
  auto v = tuneParams();
  v.insert(v.end(), more.begin(), more.end());
  return v;
}

}  // namespace

void registerSources(std::vector<ModuleDef>& r) {
  const char* S = "Sources";
  {
    auto params = withTune({PE("wave", "Wave", {"Sine", "Triangle", "Saw", "Square"}, 0),
                            P("pw", "Pulse width", 0.01f, 0.99f, 0.5f),
                            PE("quality", "Quality", {"Classic", "Band-limited"})});
    params.back().modulatable = false;
    r.push_back(def<BasicOsc>("osc.basic", "Basic Osc", S,
                              "Phasor, SineOscillator, TriangleOscillator, SawOsc, SquareOsc, BSplineSawOsc",
                              "Basic waveforms and a 0..1 ramp. Band-limited quality reduces saw and pulse aliasing.",
                              Rate::Voice, tuneInputs({In("pwm", "PWM", PortKind::Cv)}),
                              {Out("out", "Out"), Out("ramp", "Ramp", PortKind::Cv)}, std::move(params)));
  }
  r.push_back(def<BSplineOsc>("osc.bspline", "B-Spline Osc", S, "BSplineSawOsc, BSplineSquareOsc",
                              "Band-limited saw and pulse (B-spline step correction).", Rate::Voice,
                              tuneInputs({In("pwm", "PWM", PortKind::Cv)}), {Out("out", "Out")},
                              withTune({PE("wave", "Wave", {"Saw", "Pulse"}, 0),
                                        P("pw", "Pulse width", 0.01f, 0.99f, 0.5f),
                                        P("leak", "Saw leak", 0.99f, 1.0f, 0.9999f)})));
  r.push_back(def<SyncOsc>("osc.sync", "Hard Sync", S, "HardSyncSaw",
                           "Band-limited hard-sync saw. Ratio sets the slave above the note.", Rate::Voice,
                           tuneInputs({In("sweep", "Ratio CV (oct)", PortKind::Cv)}), {Out("out", "Out")},
                           withTune({P("ratio", "Ratio", 0, 48, 12, Curve::Linear, "st")})));
  r.push_back(def<HypersawOsc>("osc.hypersaw", "Hypersaw", S, "Hypersaw (7 BSplineSawOsc)",
                               "Seven detuned band-limited saws. Phases re-randomise on each note.", Rate::Voice,
                               tuneInputs({In("detune", "Detune CV", PortKind::Cv), GateIn()}), {Out("out", "Out")},
                               withTune({P("detune", "Detune", 0, 1, 0.35f), P("mix", "Side mix", 0, 1, 0.6f),
                                         PT("retrig", "Re-phase on note", true)})));
  {
    auto d = def<NoiseSrc>("osc.noise", "Noise", S, "NoiseOscillator (XorShift32), OnePoleLowpass",
                           "White noise and a darker low-passed copy.", Rate::Voice, {},
                           {Out("white", "White"), Out("dark", "Dark")},
                           {P("tone", "Dark cutoff", 50, 8000, 600, Curve::Exp, "Hz"), P("level", "Level", 0, 1, 1)});
    d.rateSelectable = true;
    r.push_back(d);
  }
  r.push_back(def<PdMorph>("osc.pdmorph", "PD Morph", S, "osc_pdmorph recipe",
                           "Phase-distortion sine that morphs to bright sync-like spectra.", Rate::Voice,
                           tuneInputs({In("shape", "Shape CV", PortKind::Cv)}), {Out("out", "Out")},
                           withTune({P("shape", "Shape", 0, 1, 0.3f)})));
  r.push_back(def<FbFm>("osc.fbfm", "Feedback FM", S, "osc_fbfm recipe",
                        "Sine operator with self-feedback and an audio-rate phase-mod input.", Rate::Voice,
                        tuneInputs({In("mod", "Phase mod", PortKind::Audio), In("fbk", "Feedback CV", PortKind::Cv)}),
                        {Out("out", "Out")},
                        withTune({P("fbk", "Feedback", -1.5f, 1.5f, 0.3f), P("index", "Mod index", 0, 4, 1)})));
  r.push_back(def<ChaosDrift>("osc.chaos", "Chaos Drift", S, "osc_chaosdrift recipe",
                              "Sine whose period is nudged by a logistic map each cycle.", Rate::Voice,
                              tuneInputs({In("chaos", "Chaos CV", PortKind::Cv)}), {Out("out", "Out")},
                              withTune({P("chaos", "Chaos", 0, 1, 0.5f)})));
  r.push_back(def<MorphTsq>("osc.morph", "Tri-Square Morph", S, "osc_morphtsq recipe",
                            "Triangle bends to saw (skew) and squares up (drive).", Rate::Voice,
                            tuneInputs({In("skew", "Skew CV", PortKind::Cv), In("drive", "Drive CV", PortKind::Cv)}),
                            {Out("out", "Out")},
                            withTune({P("skew", "Skew", -1, 1, 0), P("drive", "Drive", 0, 8, 1)})));
  r.push_back(def<TzFm>("osc.tzfm", "Through-Zero FM", S, "osc_tzfm recipe",
                        "Linear through-zero FM sine with a pitch servo. Patch an oscillator into FM in.",
                        Rate::Voice, tuneInputs({In("tzfm", "TZ FM in", PortKind::Audio)}), {Out("out", "Out")},
                        withTune({P("index", "FM index", 0, 8, 1)})));
  r.push_back(def<Dsf>("osc.dsf", "DSF", S, "osc_dsf recipe",
                        "Band-limited partial series with upper or lower spacing. Non-integer ratios go inharmonic.",
                        Rate::Voice,
                        tuneInputs({In("bright", "Bright CV", PortKind::Cv)}), {Out("out", "Out")},
                        withTune({P("ratio", "Partial ratio", 0, 16, 1), P("bright", "Brightness", 0, 0.94f, 0.6f),
                                  PE("spectrum", "Spectrum", {"Upper", "Lower"})})));
  r.push_back(def<Formant>("osc.formant", "Formant", S, "osc_formant recipe",
                           "FOF-style grains: pitch and formant move independently.", Rate::Voice,
                           tuneInputs({In("fcv", "Formant CV (V/oct)", PortKind::Cv)}), {Out("out", "Out")},
                           withTune({P("formant", "Formant", 150, 4000, 800, Curve::Exp, "Hz"),
                                     P("decay", "Decay", 0.99f, 0.9999f, 0.997f), P("track", "Key track", 0, 1, 0)})));
  r.push_back(def<RevSync>("osc.revsync", "Reverse Sync", S, "osc_revsync recipe",
                            "The slave reverses direction at the exact master cycle boundary instead of resetting.",
                            Rate::Voice,
                           tuneInputs({In("ratio", "Ratio CV", PortKind::Cv)}), {Out("out", "Out")},
                           withTune({P("ratio", "Ratio", 0, 16, 2.5f)})));
  r.push_back(def<Prism>("osc.prism", "Prism", S, "osc_prism recipe",
                          "Six harmonics with a movable spectral focus and Nyquist fades.", Rate::Voice,
                         tuneInputs({In("focus", "Focus CV", PortKind::Cv)}), {Out("out", "Out")},
                         withTune({P("focus", "Focus", 0, 1, 0.2f), P("spread", "Spread", 0, 1, 0.3f)})));
}

}  // namespace alembic::mods
