// Physical models and complete voices: the rpDSPx86 waveguides, modal resonators
// and the TriggeredSynthVoice.

#include <cmath>

#include "core/modules_common.h"
#include "rpdspx86/DSPFunctions.h"
#include "rpdspx86/voice.h"
#include "rpdspx86/waveguide.h"

namespace alembic::mods {
namespace {

constexpr size_t kStringCapacity = 8192;  // 20 Hz at 96 kHz still fits after clamping

std::vector<PortSpec> pluckInputs() {
  return {PitchIn(), GateIn(), VelIn()};
}
inline float pitchHz(const ProcessArgs& a, int n, float tuneSemis) {
  return clampHz(hzFromVoct(a.in[0][n] + tuneSemis / 12.f), a.sampleRate);
}

// --- phys.ks: KarplusStrongVoice ------------------------------------------------
struct Ks final : ModuleDsp {
  rpdspx86::KarplusStrongVoice<kStringCapacity> v;
  Edge gate;
  void prepare(float sr) override {
    v.prepare(sr);
    reset();
  }
  void reset() override {
    v.reset();
    gate = {};
  }
  void process(ProcessArgs& a) override {
    const float releaseDecay = a.p[0] + (0.85f - a.p[0]) * a.p[3];
    for (int n = 0; n < a.frames; ++n) {
      const int edge = gate.step(a.in[1][n]);
      // Apply release damping on the gate edge, not at a block boundary.
      if (n == 0 || edge != 0) v.setDecay(gate.high ? a.p[0] : releaseDecay);
      if (edge > 0) v.pluck(std::max(20.f, pitchHz(a, n, a.p[2])), std::clamp(a.in[2][n], 0.05f, 1.f) * a.p[1]);
      a.out[0][n] = v.process();
    }
  }
};

// --- phys.string: PluckedStringVoice ----------------------------------------------
struct PluckedString final : ModuleDsp {
  rpdspx86::PluckedStringVoice<kStringCapacity> v;
  Edge gate;
  float sr = 48000, damper = 1;
  void prepare(float rate) override {
    sr = rate;
    v.prepare(rate);
    reset();
  }
  void reset() override {
    v.reset();
    gate = {};
    damper = 1;
  }
  void process(ProcessArgs& a) override {
    // Releasing the key damps the string (Release mute), as on the KS voice.
    // The loop's low-frequency content can outlast the shortened T60, so the
    // output also fades at the release rate.
    const float releaseT60 = a.p[0] <= 0.12f ? a.p[0] : a.p[0] + (0.12f - a.p[0]) * a.p[7];
    const float fade = a.p[7] <= 0.f ? 1.f : std::pow(10.f, -3.f / (std::max(0.05f, releaseT60) * sr));
    v.setBrightness(std::clamp(a.p[1] + blockInputMean(a, 3), 0.f, 1.f));
    v.setPickPosition(a.p[2]);
    v.setPickHardness(a.p[3]);
    v.setStiffness(a.p[4]);
    v.setDetuneCents(a.p[5]);
    for (int n = 0; n < a.frames; ++n) {
      const int edge = gate.step(a.in[1][n]);
      if (n == 0 || edge != 0) v.setDecayTimeSeconds(gate.high ? a.p[0] : releaseT60);
      if (edge > 0) {
        v.pluck(std::max(20.f, pitchHz(a, n, 0)), std::clamp(a.in[2][n], 0.05f, 1.f) * a.p[6]);
        damper = 1;
      }
      damper = gate.high ? 1.f : damper * fade;
      a.out[0][n] = v.process() * damper;
    }
  }
};

// --- phys.eks: ExtendedKarplusStrongVoice -----------------------------------------
struct ExtendedKs final : ModuleDsp {
  rpdspx86::ExtendedKarplusStrongVoice<kStringCapacity> v;
  Edge gate;
  void prepare(float sr) override {
    v.prepare(sr);
    reset();
  }
  void reset() override {
    v.reset();
    gate = {};
  }
  void process(ProcessArgs& a) override {
    const float releaseDecay = a.p[0] + (0.85f - a.p[0]) * a.p[10];
    v.setBrightness(std::clamp(a.p[1] + blockInputMean(a, 3), 0.f, 1.f));
    v.setPickPosition(a.p[2]);
    v.setExcitation(static_cast<rpdspx86::ExtendedKarplusStrongVoice<kStringCapacity>::Excitation>(int(a.p[3])));
    v.setExcitationTone(a.p[4]);
    v.setSympatheticDetune(a.p[5]);
    v.setSympatheticLevel(a.p[6]);
    v.setBodyFrequency(a.p[7]);
    v.setBodyAmount(a.p[8]);
    for (int n = 0; n < a.frames; ++n) {
      const int edge = gate.step(a.in[1][n]);
      if (n == 0 || edge != 0) v.setDecay(gate.high ? a.p[0] : releaseDecay);
      if (edge > 0) v.pluck(std::max(20.f, pitchHz(a, n, 0)), std::clamp(a.in[2][n], 0.05f, 1.f) * a.p[9]);
      a.out[0][n] = v.process();
    }
  }
};

// Shared exciter for the resonator recipes: the audio input plus, optionally, a
// short velocity-scaled click on each new gate so the resonator plays by itself.
struct Strike {
  Edge gate;
  int remaining = 0;
  float amp = 0;
  void reset() {
    gate = {};
    remaining = 0;
    amp = 0;
  }
  float next(const ProcessArgs& a, int n, bool enabled, int gateIdx, int velIdx) {
    if (gate.step(a.in[gateIdx][n]) > 0 && enabled) {
      remaining = 3;
      amp = std::clamp(a.in[velIdx][n], 0.05f, 1.f);
    }
    if (remaining > 0) {
      --remaining;
      return amp * (remaining == 2 ? 1.f : (remaining == 1 ? -0.6f : 0.25f));
    }
    return 0.f;
  }
};

// --- phys.braid: res_braid ------------------------------------------------------
struct Braid final : ModuleDsp {
  float st[4] = {};
  Strike strike;
  GainRamp gain;
  void prepare(float) override { reset(); }
  void reset() override {
    st[0] = st[1] = st[2] = st[3] = 0;
    strike.reset();
    gain.reset();
  }
  void process(ProcessArgs& a) override {
    const float sr = a.sampleRate;
    const float f1 = std::clamp(hzFromVoct(blockInputMean(a, 1)), 10.f, sr * 0.249f);
    const float f2 = std::clamp(f1 * a.p[0], 10.f, sr * 0.249f);
    const float g1 = std::clamp(std::tan(rpdspx86::kPi * f1 / sr), 0.f, 1.f);
    const float g2 = std::clamp(std::tan(rpdspx86::kPi * f2 / sr), 0.f, 1.f);
    const float t60 = a.p[1];
    const float loss = std::clamp(1.f - std::exp(std::log(0.001f) / (t60 * sr)), 0.00001f, 1.f);
    const float couple = std::clamp(a.p[2] + blockInputMean(a, 4) * 0.1f, -0.1f, 0.1f);
    const bool click = a.p[4] > 0.5f;
    gain.setTarget(a.p[3], a.fullFrames());
    for (int n = 0; n < a.frames; ++n) {
      const float x = a.in[0][n] * 0.1f + strike.next(a, n, click, 2, 3) * 0.2f;
      a.out[0][n] = rpdspx86::res_braid(x, g1, g2, loss, couple, st) * gain.next();
    }
  }
};

// --- phys.tension: res_tension --------------------------------------------------
struct Tension final : ModuleDsp {
  float st[3] = {};
  Strike strike;
  GainRamp gain;
  void prepare(float) override { reset(); }
  void reset() override {
    st[0] = st[1] = st[2] = 0;
    strike.reset();
    gain.reset();
  }
  void process(ProcessArgs& a) override {
    const bool click = a.p[3] > 0.5f;
    gain.setTarget(a.p[2], a.fullFrames());
    for (int n = 0; n < a.frames; ++n) {
      const float w = std::clamp(rpdspx86::kTwoPi * hzFromVoct(a.in[1][n]) / a.sampleRate, 0.f, 1.19f);
      const float x = a.in[0][n] * 0.2f + strike.next(a, n, click, 2, 3) * 4.f;
      a.out[0][n] = rpdspx86::res_tension(x, w, a.p[0], a.p[1], st) * gain.next();
    }
  }
};

// --- phys.gtrfb: gtr_feedback ---------------------------------------------------
struct GuitarFeedback final : ModuleDsp {
  float st[4] = {};
  void prepare(float) override { reset(); }
  void reset() override { st[0] = st[1] = st[2] = st[3] = 0; }
  void process(ProcessArgs& a) override {
    for (int n = 0; n < a.frames; ++n) {
      const float w = std::clamp(rpdspx86::kTwoPi * hzFromVoct(a.in[1][n] + a.p[1] / 12.f) / a.sampleRate, 0.f, 1.2f);
      const float bloom = std::max(0.f, a.p[0] + a.in[2][n]);
      a.out[0][n] = rpdspx86::gtr_feedback(a.in[0][n], w, bloom, st);
    }
  }
};

// --- synth.voice: TriggeredSynthVoice<3> -------------------------------------------
struct TriggeredVoice final : ModuleDsp {
  rpdspx86::TriggeredSynthVoice<3> v;
  Edge gate;
  int preset = -1;
  bool seeded = false;
  void prepare(float sr) override {
    v.prepare(sr);
    reset();
  }
  void reset() override {
    v.reset();
    gate = {};
  }
  void process(ProcessArgs& a) override {
    const int want = int(a.p[0]);
    if (want != preset) {
      preset = want;
      if (want == 0) {
        v.applyPreset(rpdspx86::classicThreeSawSubtractivePreset());
      } else {
        // The one-oscillator noise pluck fits the three-slot voice (unused slots stay silent).
        const auto src = rpdspx86::noisePluckPreset();
        rpdspx86::TriggeredSynthVoicePreset<3> p;
        p.oscillatorCount = src.oscillatorCount;
        for (size_t i = 0; i < src.oscillatorCount; ++i) p.oscillators[i] = src.oscillators[i];
        p.ampEnvelope = src.ampEnvelope;
        p.filter = src.filter;
        p.noiseLevel = src.noiseLevel;
        p.gain = src.gain;
        p.resetPhaseOnTrigger = src.resetPhaseOnTrigger;
        v.applyPreset(p);
      }
    }
    if (!seeded) {
      v.setNoiseSeed(laneSeed(a, 23));
      seeded = true;
    }
    v.setFilterCutoff(a.p[1] * exp2Fast(blockInputMean(a, 3) * 4.f));
    v.setFilterResonance(a.p[2]);
    v.setNoiseLevel(a.p[3]);
    v.setGain(a.p[4]);
    rpdspx86::VoiceEnvelopeSettings env;
    env.attackSeconds = a.p[5];
    env.decaySeconds = a.p[6];
    env.sustain = a.p[7];
    env.releaseSeconds = a.p[8];
    v.setAmpEnvelope(env);
    for (int n = 0; n < a.frames; ++n) {
      const int e = gate.step(a.in[1][n]);
      if (e > 0) v.noteOnHz(hzFromVoct(a.in[0][n]), std::clamp(a.in[2][n], 0.05f, 1.f));
      else if (e < 0) v.noteOff();
      a.out[0][n] = v.process();
    }
  }
};

}  // namespace

void registerPhysical(std::vector<ModuleDef>& r) {
  const char* C = "Physical";
  r.push_back(def<Ks>("phys.ks", "Karplus-Strong", C, "KarplusStrongVoice",
                      "The classic plucked string. Plucks on each gate, at the pitch of that moment.",
                      Rate::Voice, pluckInputs(), {Out("out", "Out")},
                      {P("decay", "Decay", 0.9f, 0.9999f, 0.996f), P("level", "Level", 0, 1, 0.8f),
                       P("tune", "Tune", -24, 24, 0, Curve::Int, "st"), P("mute", "Release mute", 0, 1, 0.6f)}));
  r.push_back(def<PluckedString>("phys.string", "Plucked String", C, "PluckedStringVoice",
                                 "Two-string course with pick position, hardness and stiffness.", Rate::Voice,
                                 {PitchIn(), GateIn(), VelIn(), In("bright", "Bright CV", PortKind::Cv)},
                                 {Out("out", "Out")},
                                 {P("t60", "Decay T60", 0.05f, 10, 2.5f, Curve::Exp, "s"),
                                  P("bright", "Brightness", 0, 1, 0.6f), P("pick", "Pick position", 0.02f, 0.5f, 0.18f),
                                  P("hard", "Pick hardness", 0, 1, 0.5f), P("stiff", "Stiffness", 0, 1, 0.1f),
                                  P("detune", "Course detune", 0, 30, 3, Curve::Linear, "ct"),
                                  P("level", "Level", 0, 1, 0.8f), P("mute", "Release mute", 0, 1, 0.6f)}));
  r.push_back(def<ExtendedKs>("phys.eks", "Extended String", C, "ExtendedKarplusStrongVoice",
                              "String with excitation shapes, sympathetic strings and a body resonance.",
                              Rate::Voice, {PitchIn(), GateIn(), VelIn(), In("bright", "Bright CV", PortKind::Cv)},
                              {Out("out", "Out")},
                              {P("decay", "Decay", 0.9f, 0.9999f, 0.997f), P("bright", "Brightness", 0, 1, 0.5f),
                               P("pick", "Pick position", 0.02f, 0.5f, 0.2f),
                               PE("excite", "Excitation", {"Noise", "Filtered noise", "Pulse", "Impulse"}, 1),
                               P("tone", "Excitation tone", 0, 1, 0.5f), P("symDetune", "Sympathetic detune", 0, 1, 0.2f),
                               P("symLevel", "Sympathetic level", 0, 1, 0.2f),
                               P("bodyHz", "Body frequency", 50, 500, 180, Curve::Exp, "Hz"),
                               P("body", "Body amount", 0, 1, 0.3f), P("level", "Level", 0, 1, 0.8f),
                               P("mute", "Release mute", 0, 1, 0.6f)}));
  r.push_back(def<Braid>("phys.braid", "Braided Modes", C, "res_braid recipe",
                         "Two coupled modes that beat and split. Strikes itself on each gate, or patch an exciter.",
                         Rate::Voice,
                         {In("in", "Exciter"), PitchIn(), GateIn(), VelIn(), In("couple", "Couple CV", PortKind::Cv)},
                         {Out("out", "Out")},
                         {P("ratio", "Mode ratio", 0.5f, 4, 1.5f), P("t60", "Decay", 0.05f, 10, 1.5f, Curve::Exp, "s"),
                          P("couple", "Coupling", -0.1f, 0.1f, 0.02f), P("level", "Level", 0, 2, 0.6f),
                          PT("strike", "Strike on gate", true)}));
  r.push_back(def<Tension>("phys.tension", "Tension Mode", C, "res_tension recipe",
                           "Modal string that sharpens as it rings louder.", Rate::Voice,
                           {In("in", "Exciter"), PitchIn(), GateIn(), VelIn()}, {Out("out", "Out")},
                           {P("damp", "Damping", 0.001f, 0.05f, 0.004f, Curve::Exp), P("stretch", "Tension", 0, 0.3f, 0.1f),
                            P("level", "Level", 0, 2, 1.f), PT("strike", "Strike on gate", true)}));
  r.push_back(def<GuitarFeedback>("phys.gtrfb", "Amp Feedback", C, "gtr_feedback recipe",
                                  "Input slowly blooms into a feeding-back string at the note.", Rate::Voice,
                                  {In("in", "In"), PitchIn(), In("bloom", "Bloom CV", PortKind::Cv)},
                                  {Out("out", "Out")},
                                  {P("bloom", "Bloom", 0, 2, 0.8f), P("harm", "Feedback note", -12, 24, 12, Curve::Int, "st")}));
  r.push_back(def<TriggeredVoice>("synth.voice", "Classic Voice", C, "TriggeredSynthVoice, classicThreeSawSubtractivePreset, noisePluckPreset",
                                  "A complete three-saw subtractive voice (or noise pluck) in one module.",
                                  Rate::Voice, {PitchIn(), GateIn(), VelIn(), In("cutoff", "Cutoff CV (oct)", PortKind::Cv)},
                                  {Out("out", "Out")},
                                  {PE("preset", "Preset", {"Three saws", "Noise pluck"}, 0),
                                   P("cutoff", "Cutoff", 40, 16000, 1800, Curve::Exp, "Hz"), P("res", "Resonance", 0, 1, 0.2f),
                                   P("noise", "Noise", 0, 1, 0), P("gain", "Gain", 0, 1, 0.25f),
                                   P("a", "Attack", 0.001f, 4, 0.005f, Curve::Exp, "s"), P("d", "Decay", 0.005f, 4, 0.2f, Curve::Exp, "s"),
                                   P("s", "Sustain", 0, 1, 0.6f), P("r", "Release", 0.005f, 8, 0.3f, Curve::Exp, "s")}));
}

}  // namespace alembic::mods
