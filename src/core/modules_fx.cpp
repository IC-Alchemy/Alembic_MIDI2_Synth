// Global effects, dynamics, analysis and the I/O modules that connect a patch
// to the instrument (notes in, voices out, controllers, macros, master out).

#include <array>
#include <atomic>
#include <memory>

#include "core/modules_common.h"
#include "core/patch.h"
#include "rpdsp/DSPFunctions.h"
#include "rpdsp/analysis.h"
#include "rpdsp/bbd_delay.h"
#include "rpdsp/dark_reverb.h"
#include "rpdsp/dynamics.h"
#include "rpdsp/effects.h"
#include "rpdsp/tape_delay.h"
#include "rpdsp/transport.h"

namespace alembic::mods {
namespace {

std::vector<PortSpec> stereoIn() { return {In("l", "In L"), In("r", "In R (normalled to L)")}; }
std::vector<PortSpec> stereoOut() { return {Out("l", "Out L"), Out("r", "Out R")}; }
inline const float* rightIn(const ProcessArgs& a) { return a.connected[1] ? a.in[1] : a.in[0]; }

// --- io.note: what the voice lane is playing --------------------------------------
struct NoteIn final : ModuleDsp {
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    const LaneInfo* l = a.lane;
    if (!l) {
      for (int k = 0; k < 8; ++k)
        for (int n = 0; n < a.frames; ++n) a.out[k][n] = 0;
      return;
    }
    const float gate = l->gate ? 1.f : 0.f;
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = l->pitchBlock ? l->pitchBlock[n] : l->pitchVoct;
      // A retrigger (new note on a lane still gated) drops the gate for the first sample.
      a.out[1][n] = (l->triggered && n == 0) ? 0.f : gate;
      a.out[2][n] = l->velocity;
      a.out[3][n] = l->pressureBlock ? l->pressureBlock[n] : l->pressure;
      a.out[4][n] = l->timbreBlock ? l->timbreBlock[n] : l->timbre;
      a.out[5][n] = l->perNoteMod;
      a.out[6][n] = l->random;
      a.out[7][n] = l->releaseVelocity;
    }
  }
};

// --- io.lastnote: the newest note, for global modules ---------------------------------
struct LastNote final : ModuleDsp {
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    const GlobalInfo* g = a.global;
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = g->lastPitchBlock ? g->lastPitchBlock[n] : 0.f;
      a.out[1][n] = g->anyGateBlock ? g->anyGateBlock[n] : 0.f;
      a.out[2][n] = g->lastVelocity;
      a.out[3][n] = g->maxPressure;
    }
  }
};

// --- io.voice: per-voice level and pan, summed into the global L/R ------------------
struct VoiceOut final : ModuleDsp {
  // Level and pan change once per block, and a note struck again on a voice
  // that is still sounding brings its own spread position and per-note volume;
  // both sides ease across the block instead of stepping.
  GainRamp left, right;
  void prepare(float) override {}
  void reset() override {
    left.reset();
    right.reset();
  }
  void process(ProcessArgs& a) override {
    const LaneInfo* l = a.lane;
    const float vol = l ? l->perNoteVolume : 1.f;
    const float notePan = l ? l->perNotePan : 0.f;
    const float spread = l ? l->random * a.p[2] : 0.f;
    const float pan = std::clamp(a.p[1] + notePan + spread + blockMean(a.in[1], a.frames), -1.f, 1.f);
    const float level = a.p[0] * vol;
    float gl, gr;
    const float stepL = left.begin(level * rpdsp::equalPowerPanLeft(pan), a.frames, gl);
    const float stepR = right.begin(level * rpdsp::equalPowerPanRight(pan), a.frames, gr);
    const bool cv = a.connected[2];
    for (int n = 0; n < a.frames; ++n) {
      const float x = a.in[0][n] * (cv ? std::clamp(a.in[2][n], 0.f, 2.f) : 1.f);
      a.out[0][n] = x * gl;
      a.out[1][n] = x * gr;
      gl += stepL;
      gr += stepR;
    }
  }
};

// --- io.controls: channel-wide performance controls ----------------------------------
struct Controls final : ModuleDsp {
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    const GlobalInfo* g = a.global;
    const float v[8] = {g->modWheel,
                        g->breath,
                        g->expression,
                        g->channelPressure,
                        g->pitchBendSemis / 12.f,
                        g->sustain,
                        float(std::fmod(g->beatPosition, 1.0)),
                        g->running ? 1.f : 0.f};
    for (int k = 0; k < 8; ++k)
      for (int n = 0; n < a.frames; ++n) a.out[k][n] = v[k];
  }
};

// --- io.macros: eight of the 32 macros (one page) ------------------------------------
struct Macros final : ModuleDsp {
  void prepare(float) override {}
  void process(ProcessArgs& a) override {
    const int base = std::clamp(int(a.p[0] + 0.5f), 0, kMacroPages - 1) * 8;
    for (int k = 0; k < 8; ++k) {
      const float v = a.global->macros[size_t(base + k)];
      for (int n = 0; n < a.frames; ++n) a.out[k][n] = v;
    }
  }
};

struct StereoMeter {
  rpdsp::RmsPeakMeter meterL, meterR;
  int blocks = 0;
  std::atomic<float> rmsL{0}, rmsR{0}, peakL{0}, peakR{0};
  void process(float l, float r) {
    meterL.process(l);
    meterR.process(r);
  }
  bool publish() {
    // Publish roughly every 50 ms at 48 kHz.
    if (++blocks < 75) return false;
    rmsL.store(meterL.rms(), std::memory_order_relaxed);
    rmsR.store(meterR.rms(), std::memory_order_relaxed);
    peakL.store(meterL.peak(), std::memory_order_relaxed);
    peakR.store(meterR.peak(), std::memory_order_relaxed);
    meterL.reset();
    meterR.reset();
    blocks = 0;
    return true;
  }
  float readout(int i) const {
    switch (i) {
      case 0: return rmsL.load(std::memory_order_relaxed);
      case 1: return rmsR.load(std::memory_order_relaxed);
      case 2: return peakL.load(std::memory_order_relaxed);
      default: return peakR.load(std::memory_order_relaxed);
    }
  }
};

// --- io.out: a preset's metered stereo output -----------------------------------------
struct OutputDsp final : ModuleDsp {
  StereoMeter meter;
  StereoPeakMeter mixerMeter;
  GainRamp rampL, rampR;  // volume, balance and mute glide across the block
  void prepare(float) override {}
  void reset() override {
    rampL.reset();
    rampR.reset();
  }
  void process(ProcessArgs& a) override {
    const float gain = a.p[0] <= -60.f || a.p[3] > 0.5f ? 0.f : rpdsp::dbToGain(a.p[0]);
    const bool clip = a.p[1] > 0.5f;
    float gainL, gainR;
    const float stepL = rampL.begin(gain * std::min(1.f, 1.f - a.p[2]), a.frames, gainL);
    const float stepR = rampR.begin(gain * std::min(1.f, 1.f + a.p[2]), a.frames, gainR);
    const float* r = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      float l = a.in[0][n] * gainL, rr = r[n] * gainR;
      gainL += stepL;
      gainR += stepR;
      mixerMeter.process(l, rr);
      if (clip) {
        l = rpdsp::softClip(l);
        rr = rpdsp::softClip(rr);
      }
      a.out[0][n] = l;
      a.out[1][n] = rr;
      meter.process(l, rr);
    }
    if (meter.publish()) mixerMeter.publish();
  }
  float readout(int i) const override { return meter.readout(i); }
  StereoPeaks mixerPeaks(int channel) const override { return channel == 0 ? mixerMeter.peaks() : StereoPeaks{}; }
};

// --- io.final: stereo mixer and sound card output ------------------------------------
struct FinalOut final : ModuleDsp {
  static constexpr int channels = Patch::kFinalChannels;
  // Parameter layout: lvl1..8, pan1..8, mute1..8, vol, clip, then the bus
  // compressor on the summed mix: comp, thresh, ratio, atk, rel, makeup.
  static constexpr int kVol = 3 * channels, kClip = kVol + 1, kComp = kVol + 2;
  StereoMeter meter;
  std::array<StereoPeakMeter, channels> mixerMeters{};
  // Every gain glides across the block, so a fader, balance or mute change
  // (stepped once per 32-sample block) lands without a click.
  std::array<GainRamp, channels> rampL{}, rampR{};
  GainRamp master, compMix;
  rpdsp::Compressor comp;
  float compSet[5] = {1e9f, 0, 0, 0, 0};  // last threshold/ratio/attack/release/makeup sent

  void prepare(float sr) override {
    comp.prepare(sr);
    comp.setKneeWidthDb(6.f);
    reset();
  }
  void reset() override {
    for (auto& ramp : rampL) ramp.reset();
    for (auto& ramp : rampR) ramp.reset();
    master.reset();
    compMix.reset();
    comp.reset();
  }
  void process(ProcessArgs& a) override {
    // Mix into local buffers: an input cabled from this module's own output reads
    // the output buffer, so nothing may be written there before all inputs are read.
    float l[kBlock] = {}, r[kBlock] = {};
    for (int k = 0; k < channels; ++k) {
      if (!a.connected[2 * k] && !a.connected[2 * k + 1]) {
        rampL[size_t(k)].reset();
        rampR[size_t(k)].reset();
        continue;
      }
      const bool off = a.p[k] <= -60.f || a.p[2 * channels + k] > 0.5f;
      const float gain = off ? 0.f : rpdsp::dbToGain(a.p[k]);
      const float pan = a.p[channels + k];
      const float targetL = gain * std::min(1.f, 1.f - pan);
      const float targetR = gain * std::min(1.f, 1.f + pan);
      auto& rl = rampL[size_t(k)];
      auto& rr = rampR[size_t(k)];
      if (off && (rl.silentAt(0.f) || !rl.primed) && (rr.silentAt(0.f) || !rr.primed)) {
        rl.hold(0.f);  // stays silent: skip the channel, and fade in from 0 when it comes back
        rr.hold(0.f);
        continue;
      }
      float gainL, gainR;
      const float stepL = rl.begin(targetL, a.frames, gainL);
      const float stepR = rr.begin(targetR, a.frames, gainR);
      const float* inL = a.in[2 * k];
      const float* inR = a.connected[2 * k + 1] ? a.in[2 * k + 1] : inL;
      auto& channelMeter = mixerMeters[size_t(k)];
      for (int n = 0; n < a.frames; ++n) {
        const float left = inL[n] * gainL, right = inR[n] * gainR;
        gainL += stepL;
        gainR += stepR;
        l[n] += left;
        r[n] += right;
        channelMeter.process(left, right);
      }
    }
    compress(a, l, r);
    float gain;
    const float step = master.begin(rpdsp::dbToGain(a.p[kVol]), a.frames, gain);
    const bool clip = a.p[kClip] > 0.5f;
    for (int n = 0; n < a.frames; ++n) {
      l[n] *= gain;
      r[n] *= gain;
      gain += step;
      if (clip) {
        l[n] = rpdsp::softClip(l[n]);
        r[n] = rpdsp::softClip(r[n]);
      }
      meter.process(l[n], r[n]);
      a.out[0][n] = l[n];
      a.out[1][n] = r[n];
    }
    if (meter.publish())
      for (auto& channelMeter : mixerMeters) channelMeter.publish();
  }

  // Linked-stereo bus compressor on the summed mix, before the master volume.
  // Switching it fades between the dry and compressed mix across one block.
  // Off and faded out, it costs one compare per block.
  void compress(ProcessArgs& a, float* l, float* r) {
    const bool on = a.p[kComp] > 0.5f;
    if (!on && compMix.silentAt(0.f)) return;
    if (!on && !compMix.primed) {
      compMix.hold(0.f);
      return;
    }
    if (on && compMix.silentAt(0.f)) comp.reset();  // coming back on: no stale gain reduction
    const float* p = a.p + kComp + 1;
    if (p[0] != compSet[0]) comp.setThresholdDb(compSet[0] = p[0]);
    if (p[1] != compSet[1]) comp.setRatio(compSet[1] = p[1]);
    if (p[2] != compSet[2] || p[3] != compSet[3]) comp.setAttackRelease(compSet[2] = p[2], compSet[3] = p[3]);
    if (p[4] != compSet[4]) comp.setMakeupGainDb(compSet[4] = p[4]);
    float mix;
    const float step = compMix.begin(on ? 1.f : 0.f, a.frames, mix);
    if (step == 0.f) {  // fully on
      comp.processStereo(l, r, size_t(a.frames));
      return;
    }
    float wl[kBlock], wr[kBlock];
    std::copy(l, l + a.frames, wl);
    std::copy(r, r + a.frames, wr);
    comp.processStereo(wl, wr, size_t(a.frames));
    for (int n = 0; n < a.frames; ++n) {
      l[n] += (wl[n] - l[n]) * mix;
      r[n] += (wr[n] - r[n]) * mix;
      mix += step;
    }
  }
  float readout(int i) const override {
    if (i < 0 || i >= 4 + channels) return 0.f;
    if (i < 4) return meter.readout(i);
    const auto peaks = mixerPeaks(i - 4);
    return std::max(peaks.left, peaks.right);
  }
  StereoPeaks mixerPeaks(int channel) const override {
    return channel >= 0 && channel < channels ? mixerMeters[size_t(channel)].peaks() : StereoPeaks{};
  }
};

// --- io.analyzer: YIN + zero-crossing pitch, RMS/peak ----------------------------------
struct Analyzer final : ModuleDsp {
  rpdsp::YinPitchDetector<1024, 512> yin;
  rpdsp::ZeroCrossingPitchDetector zc;
  rpdsp::RmsPeakMeter meter;
  rpdsp::OnePoleLowpass levelSmooth;
  std::atomic<float> ro[5] = {};
  int blocks = 0;
  float heldVoct = 0;
  void prepare(float sr) override {
    yin.prepare(sr);
    yin.setFreqRange(50.f, 1500.f);
    yin.setUpdateIntervalSamples(1024);
    zc.prepare(sr);
    levelSmooth.prepare(sr);
    levelSmooth.setCutoff(20.f);
  }
  void reset() override {
    yin.reset();
    zc.reset();
    meter.reset();
  }
  void process(ProcessArgs& a) override {
    yin.setThreshold(a.p[0]);
    for (int n = 0; n < a.frames; ++n) {
      const float x = a.in[0][n];
      yin.process(x);
      zc.process(x);
      meter.process(x);
      a.out[2][n] = levelSmooth.process(std::fabs(x)) * 1.6f;
    }
    if (yin.hasPitch() && yin.confidence() >= a.p[1]) heldVoct = hzToVoct(yin.frequencyHz());
    const float gate = (yin.hasPitch() && yin.confidence() >= a.p[1]) ? 1.f : 0.f;
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = heldVoct;
      a.out[1][n] = gate;
    }
    if (++blocks >= 75) {
      ro[0].store(yin.frequencyHz(), std::memory_order_relaxed);
      ro[1].store(yin.confidence(), std::memory_order_relaxed);
      ro[2].store(zc.frequencyHz(), std::memory_order_relaxed);
      ro[3].store(meter.rms(), std::memory_order_relaxed);
      ro[4].store(meter.peak(), std::memory_order_relaxed);
      meter.reset();
      blocks = 0;
    }
  }
  float readout(int i) const override { return (i >= 0 && i < 5) ? ro[i].load(std::memory_order_relaxed) : 0.f; }
};

// --- fx.dark: DarkReverb ----------------------------------------------------------------
struct DarkVerb final : ModuleDsp {
  // Float storage on the desktop; 64k samples covers the tank at 96 kHz.
  std::unique_ptr<rpdsp::DarkReverb<65536, rpdsp::DarkReverbStorage::Float>> rv =
      std::make_unique<rpdsp::DarkReverb<65536, rpdsp::DarkReverbStorage::Float>>();
  void prepare(float sr) override { rv->prepare(sr); }
  void reset() override { rv->reset(); }
  void process(ProcessArgs& a) override {
    rv->setDecaySeconds(a.p[0]);
    rv->setDampingHz(a.p[1]);
    rv->setLowCutHz(a.p[2]);
    rv->setDiffusion(a.p[3]);
    rv->setModDepth(a.p[4]);
    rv->setModRateHz(a.p[5]);
    const bool freeze = a.p[6] > 0.5f || blockMean(a.in[2], a.frames) > 0.5f;
    if (freeze != rv->frozen()) rv->setFreeze(freeze);
    rv->setMix(a.p[7]);
    rv->setWidth(a.p[8]);
    const float* r = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const auto y = rv->process(a.in[0][n], r[n]);
      a.out[0][n] = y[0];
      a.out[1][n] = y[1];
    }
  }
};

// --- fx.room: StereoSchroederReverb -------------------------------------------------------
struct Room final : ModuleDsp {
  std::unique_ptr<rpdsp::StereoSchroederReverb> rv = std::make_unique<rpdsp::StereoSchroederReverb>();
  void prepare(float sr) override {
    rv->prepare(sr);
    rv->setRightPreDelaySamples(size_t(0.0037f * sr));
  }
  void reset() override { rv->reset(); }
  void process(ProcessArgs& a) override {
    rv->setRoomSize(a.p[0]);
    rv->setMix(a.p[1]);
    rv->setWidth(a.p[2]);
    rv->setCrossfeed(a.p[3]);
    const float* r = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const auto y = rv->process(a.in[0][n], r[n]);
      a.out[0][n] = y[0];
      a.out[1][n] = y[1];
    }
  }
};

// Delay time: free in ms, or a tempo division.
inline float delayMs(const ProcessArgs& a, int msIdx, int syncIdx, int divIdx) {
  if (a.p[syncIdx] > 0.5f && a.global && a.global->tempoBpm > 0) {
    const int d = std::clamp(int(a.p[divIdx]), 0, int(rpdsp::transport::kDivisionCount) - 1);
    const float beats = float(rpdsp::transport::kDivisionNumerator[d]) / float(rpdsp::transport::kDivisionDenominator[d]);
    return beats * 60000.f / a.global->tempoBpm;
  }
  return a.p[msIdx];
}
std::vector<std::string> divisionLabels() {
  std::vector<std::string> v;
  for (size_t i = 0; i < rpdsp::transport::kDivisionCount; ++i) v.push_back(rpdsp::transport::kDivisionNames[i]);
  return v;
}

// --- fx.delay: two Delay<> lines with cross-feed ("ping-pong") -------------------------
constexpr size_t kDelayCapacity = size_t(1) << 18;  // 2.7 s at 96 kHz
struct StereoDelay final : ModuleDsp {
  std::unique_ptr<rpdsp::Delay<kDelayCapacity>> l = std::make_unique<rpdsp::Delay<kDelayCapacity>>();
  std::unique_ptr<rpdsp::Delay<kDelayCapacity>> r = std::make_unique<rpdsp::Delay<kDelayCapacity>>();
  void prepare(float sr) override {
    l->prepare(sr);
    r->prepare(sr);
  }
  void reset() override {
    l->reset();
    r->reset();
  }
  void process(ProcessArgs& a) override {
    const float ms = delayMs(a, 0, 1, 2);
    l->setDelayMilliseconds(ms);
    r->setDelayMilliseconds(ms * a.p[5]);
    l->setFeedback(a.p[3]);
    r->setFeedback(a.p[3]);
    l->setMix(1.f);
    r->setMix(1.f);
    const float mix = a.p[4];
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float wl = l->process(a.in[0][n]);
      const float wr = r->process(in2[n]);
      a.out[0][n] = a.in[0][n] * (1.f - mix) + wl * mix;
      a.out[1][n] = in2[n] * (1.f - mix) + wr * mix;
    }
  }
};

// --- fx.tape: TapeDelay ---------------------------------------------------------------------
struct Tape final : ModuleDsp {
  std::unique_ptr<rpdsp::TapeDelay<kDelayCapacity>> l = std::make_unique<rpdsp::TapeDelay<kDelayCapacity>>();
  std::unique_ptr<rpdsp::TapeDelay<kDelayCapacity>> r = std::make_unique<rpdsp::TapeDelay<kDelayCapacity>>();
  float sr = 48000;
  void prepare(float s) override {
    sr = s;
    l->prepare(s);
    r->prepare(s);
  }
  void reset() override {
    l->reset();
    r->reset();
  }
  void process(ProcessArgs& a) override {
    const float samples = std::clamp(delayMs(a, 0, 1, 2) * 0.001f * sr, 8.f, float(kDelayCapacity - 8));
    l->setDelaySamples(samples);
    r->setDelaySamples(samples * 1.013f);
    const float wow = std::min(a.p[3] * 0.002f * sr, samples - 2.f);
    l->setWowSamples(wow);
    r->setWowSamples(wow);
    l->setFeedback(a.p[4]);
    r->setFeedback(a.p[4]);
    const float mix = a.p[5];
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = a.in[0][n] * (1.f - mix) + l->process(a.in[0][n]) * mix;
      a.out[1][n] = in2[n] * (1.f - mix) + r->process(in2[n]) * mix;
    }
  }
};

// --- fx.bbd: BbdDelay --------------------------------------------------------------------------
constexpr size_t kBbdStages = 4096;
struct Bbd final : ModuleDsp {
  rpdsp::BbdDelay<kBbdStages> l, r;
  float sr = 48000;
  void prepare(float s) override {
    sr = s;
    l.prepare(s);
    r.prepare(s);
  }
  void reset() override {
    l.reset();
    r.reset();
  }
  void process(ProcessArgs& a) override {
    // Delay is about stages / clock samples, so the clock follows the requested time.
    const float ms = delayMs(a, 0, 1, 2) * exp2Fast(blockMean(a.in[2], a.frames));
    const float clock = std::clamp(float(kBbdStages) / std::max(1.f, ms * 0.001f * sr), 0.05f, 1.f);
    l.setClock(clock);
    r.setClock(std::clamp(clock * 0.97f, 0.05f, 1.f));
    l.setFeedback(a.p[3]);
    r.setFeedback(a.p[3]);
    const float mix = a.p[4];
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = a.in[0][n] * (1.f - mix) + l.process(a.in[0][n]) * mix;
      a.out[1][n] = in2[n] * (1.f - mix) + r.process(in2[n]) * mix;
    }
  }
};

// --- fx.chorus: two Chorus<> lines at offset rates --------------------------------------------
struct StereoChorus final : ModuleDsp {
  rpdsp::Chorus<4096> l, r;
  void prepare(float sr) override {
    l.prepare(sr);
    r.prepare(sr);
  }
  void reset() override {
    l.reset();
    r.reset();
  }
  void process(ProcessArgs& a) override {
    l.setRate(a.p[0]);
    r.setRate(a.p[0] * 1.17f);
    l.setDepthMilliseconds(a.p[1]);
    r.setDepthMilliseconds(a.p[1]);
    l.setBaseDelayMilliseconds(a.p[2]);
    r.setBaseDelayMilliseconds(a.p[2] * 1.1f);
    l.setMix(a.p[3]);
    r.setMix(a.p[3]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = l.process(a.in[0][n]);
      a.out[1][n] = r.process(in2[n]);
    }
  }
};

// --- fx.swarm: fx_swarm ----------------------------------------------------------------------
struct Swarm final : ModuleDsp {
  float sl[5] = {}, sr2[5] = {};
  void prepare(float) override { reset(); }
  void reset() override {
    for (int i = 0; i < 5; ++i) sl[i] = sr2[i] = 0;
  }
  void process(ProcessArgs& a) override {
    const float mix = a.p[2];
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float color = std::clamp(a.p[0] + a.in[2][n], 0.f, 1.f);
      a.out[0][n] = a.in[0][n] * (1.f - mix) + rpdsp::fx_swarm(a.in[0][n], color, a.p[1], sl) * mix;
      a.out[1][n] = in2[n] * (1.f - mix) + rpdsp::fx_swarm(in2[n], std::clamp(color * 0.93f + 0.03f, 0.f, 1.f), a.p[1], sr2) * mix;
    }
  }
};

// --- fx.diffuse: fx_diffuse ----------------------------------------------------------------
constexpr int kDiffuseLen = 4096;
struct Diffuse final : ModuleDsp {
  std::vector<float> bl = std::vector<float>(kDiffuseLen), br = std::vector<float>(kDiffuseLen);
  float sl[1] = {}, sr2[1] = {};
  void prepare(float) override { reset(); }
  void reset() override {
    std::fill(bl.begin(), bl.end(), 0.f);
    std::fill(br.begin(), br.end(), 0.f);
    sl[0] = sr2[0] = 0;
  }
  void process(ProcessArgs& a) override {
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = rpdsp::fx_diffuse(a.in[0][n], bl.data(), kDiffuseLen, a.p[0], a.p[1], sl);
      a.out[1][n] = rpdsp::fx_diffuse(in2[n], br.data(), kDiffuseLen, a.p[0] * 0.91f, a.p[1], sr2);
    }
  }
};

// --- fx.grain: gran_cloud ------------------------------------------------------------------
constexpr int kGrainLen = 1 << 16;
struct Grain final : ModuleDsp {
  std::vector<float> bl = std::vector<float>(kGrainLen), br = std::vector<float>(kGrainLen);
  float sl[4] = {}, sr2[4] = {};
  uint32_t rl = 1, rr = 977;
  void prepare(float) override { reset(); }
  void reset() override {
    std::fill(bl.begin(), bl.end(), 0.f);
    std::fill(br.begin(), br.end(), 0.f);
    for (int i = 0; i < 4; ++i) sl[i] = sr2[i] = 0;
  }
  void process(ProcessArgs& a) override {
    const float spread = std::clamp(a.p[0] * float(kGrainLen - 5), 0.f, float(kGrainLen - 5));
    const float mix = a.p[1];
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = a.in[0][n] * (1.f - mix) + rpdsp::gran_cloud(a.in[0][n], bl.data(), kGrainLen, spread, &rl, sl) * mix;
      a.out[1][n] = in2[n] * (1.f - mix) + rpdsp::gran_cloud(in2[n], br.data(), kGrainLen, spread, &rr, sr2) * mix;
    }
  }
};

// --- dyn.comp: Compressor (linked stereo) -------------------------------------------------
struct Comp final : ModuleDsp {
  rpdsp::Compressor c;
  void prepare(float sr) override {
    c.prepare(sr);
    c.reset();
  }
  void reset() override { c.reset(); }
  void process(ProcessArgs& a) override {
    c.setThresholdDb(a.p[0]);
    c.setRatio(a.p[1]);
    c.setKneeWidthDb(a.p[2]);
    c.setAttackRelease(a.p[3], a.p[4]);
    c.setMakeupGainDb(a.p[5]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = a.in[0][n];
      a.out[1][n] = in2[n];
    }
    c.processStereo(a.out[0], a.out[1], size_t(a.frames));
  }
};

// --- dyn.fbcomp: comp_feedback --------------------------------------------------------------
struct FbComp final : ModuleDsp {
  rpdsp::FeedbackCompressorCoefficients coeff{};
  float sl[2] = {}, sr2[2] = {};
  void prepare(float sr) override {
    coeff = rpdsp::make_comp_feedback_coefficients(sr);
    reset();
  }
  void reset() override { sl[0] = sl[1] = sr2[0] = sr2[1] = 0; }
  void process(ProcessArgs& a) override {
    const float makeup = rpdsp::dbToGain(a.p[2]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      a.out[0][n] = rpdsp::comp_feedback(a.in[0][n], a.p[0], a.p[1], coeff, sl) * makeup;
      a.out[1][n] = rpdsp::comp_feedback(in2[n], a.p[0], a.p[1], coeff, sr2) * makeup;
    }
  }
};

}  // namespace

void registerEffects(std::vector<ModuleDef>& r) {
  const char* IO = "I/O";
  const char* FX = "Effects";
  const char* DY = "Dynamics";
  {
    std::vector<std::string> channels{"All"}, groups{"Any"};
    for (int i = 1; i <= 16; ++i) {
      channels.push_back(std::to_string(i));
      groups.push_back(std::to_string(i));
    }
    auto d = def<NoteIn>("io.note", "Note In", IO, "(engine) MIDI 2.0 note + per-note controllers",
                         "MIDI notes and per-note expression for one part, filtered by input, group and channel.", Rate::Voice, {},
                         {Out("pitch", "Pitch", PortKind::Pitch), Out("gate", "Gate", PortKind::Gate),
                          Out("vel", "Velocity", PortKind::Cv), Out("press", "Pressure", PortKind::Cv),
                          Out("timbre", "Timbre", PortKind::Cv), Out("mod", "Per-note mod", PortKind::Cv),
                          Out("rand", "Random", PortKind::Cv), Out("relvel", "Release vel", PortKind::Cv)},
                         {PE("channel", "Channel", std::move(channels)), PE("group", "Group", std::move(groups)),
                          PI("voices", "Voices", 0, 16, 0),
                          PE("mode", "Mode", {"Patch", "Poly", "Mono", "Legato", "Drone"}),
                          P("glide", "Glide", 0, 2, 0, Curve::Linear, "s"),
                          PI("bend", "Bend range", 0, 96, 0, "st")});
    for (auto& param : d.params) param.modulatable = false;
    r.push_back(d);
  }
  {
    auto d = def<LastNote>("io.lastnote", "Last Note", IO, "(engine) newest note for global modules",
                           "The most recent note as one signal: pitch, a gate that is high while any key is held, "
                           "its velocity and the strongest pressure. For global modules such as a sequencer or a drone.",
                           Rate::Global, {},
                           {Out("pitch", "Pitch", PortKind::Pitch), Out("gate", "Any gate", PortKind::Gate),
                            Out("vel", "Velocity", PortKind::Cv), Out("press", "Pressure", PortKind::Cv)},
                           {});
    r.push_back(d);
  }
  r.push_back(def<VoiceOut>("io.voice", "Voice Out", IO, "equalPowerPanLeft/Right",
                            "Per-voice level and pan, with MIDI 2.0 per-note volume and pan. Sum its outputs into effects.",
                            Rate::Voice, {In("in", "In"), In("pan", "Pan CV", PortKind::Cv), In("level", "Level CV", PortKind::Cv)},
                            {Out("l", "L"), Out("r", "R")},
                            {P("level", "Level", 0, 2, 0.5f), P("pan", "Pan", -1, 1, 0), P("spread", "Random spread", 0, 1, 0.3f)}));
  r.push_back(def<Controls>("io.controls", "Controls", IO, "(engine)",
                            "Mod wheel, breath, expression, channel pressure, bend, sustain and the beat.", Rate::Global, {},
                            {Out("mod", "Mod wheel", PortKind::Cv), Out("breath", "Breath", PortKind::Cv),
                             Out("expr", "Expression", PortKind::Cv), Out("press", "Channel pressure", PortKind::Cv),
                             Out("bend", "Bend (oct)", PortKind::Pitch), Out("sustain", "Sustain", PortKind::Gate),
                             Out("beat", "Beat ramp", PortKind::Cv), Out("run", "Running", PortKind::Gate)},
                            {}));
  r.push_back(def<Macros>("io.macros", "Macros", IO, "KnobBank<4, 8>, PickupKnob (in the engine)",
                          "Eight macros (one of four pages). Driven by the UI, MIDI 2.0 assignable controllers and CC 16-23.",
                          Rate::Global, {},
                          {Out("m1", "M1", PortKind::Cv), Out("m2", "M2", PortKind::Cv), Out("m3", "M3", PortKind::Cv),
                           Out("m4", "M4", PortKind::Cv), Out("m5", "M5", PortKind::Cv), Out("m6", "M6", PortKind::Cv),
                           Out("m7", "M7", PortKind::Cv), Out("m8", "M8", PortKind::Cv)},
                          {PE("page", "Page", {"A (1-8)", "B (9-16)", "C (17-24)", "D (25-32)"}, 0)}));
  {
    auto d = def<OutputDsp>("io.out", "Output", IO, "RmsPeakMeter, softClip, dbToGain",
                            "Stereo output with level, balance, mute, and metering.",
                            Rate::Global, stereoIn(), stereoOut(),
                            {P("vol", "Volume", -60, 12, -3, Curve::Linear, "dB"), PT("clip", "Soft clip", true),
                             P("pan", "Pan", -1, 1, 0), PT("mute", "Mute")});
    d.params[2].modulatable = false;
    d.params[3].modulatable = false;
    d.readouts = 4;
    r.push_back(d);
  }
  {
    std::vector<PortSpec> inputs;
    std::vector<ParamSpec> params;
    for (int k = 1; k <= FinalOut::channels; ++k) {
      const auto n = std::to_string(k);
      inputs.push_back({"l" + n, n + " L", PortKind::Audio});
      inputs.push_back({"r" + n, n + " R", PortKind::Audio});
    }
    for (int k = 1; k <= FinalOut::channels; ++k) {
      const auto n = std::to_string(k);
      params.push_back(P(("lvl" + n).c_str(), (n + " Level").c_str(), -60, 12, 0, Curve::Linear, "dB"));
    }
    for (int k = 1; k <= FinalOut::channels; ++k) {
      const auto n = std::to_string(k);
      params.push_back(P(("pan" + n).c_str(), (n + " Pan").c_str(), -1, 1, 0));
    }
    for (int k = 1; k <= FinalOut::channels; ++k)
      params.push_back(PT(("mute" + std::to_string(k)).c_str(), (std::to_string(k) + " Mute").c_str()));
    params.push_back(P("vol", "Volume", -60, 12, 0, Curve::Linear, "dB"));
    params.push_back(PT("clip", "Soft clip", true));
    // Bus compressor on the summed mix (gentle glue by default).
    params.push_back(PT("comp", "Compressor", true));
    params.push_back(P("thresh", "Comp threshold", -40, 0, -12, Curve::Linear, "dB"));
    params.push_back(P("ratio", "Comp ratio", 1, 20, 2, Curve::Exp));
    params.push_back(P("atk", "Comp attack", 0.1f, 200, 15, Curve::Exp, "ms"));
    params.push_back(P("rel", "Comp release", 5, 2000, 180, Curve::Exp, "ms"));
    params.push_back(P("makeup", "Comp makeup", 0, 24, 0, Curve::Linear, "dB"));
    for (size_t i = FinalOut::channels; i < params.size(); ++i) params[i].modulatable = false;
    auto d = def<FinalOut>("io.final", "Final Output", IO, "RmsPeakMeter, Compressor, softClip, dbToGain",
                           "Mixes eight stereo channels with level, balance and mute, then a bus compressor, into the sound card.",
                           Rate::Global, std::move(inputs), stereoOut(), std::move(params));
    d.singleton = true;
    d.readouts = 4 + FinalOut::channels;
    r.push_back(std::move(d));
  }
  {
    auto d = def<Analyzer>("io.analyzer", "Analyzer", IO, "YinPitchDetector, ZeroCrossingPitchDetector, RmsPeakMeter, OnePoleLowpass",
                           "Tracks pitch and level of any signal: a tuner, or pitch CV from audio.", Rate::Global,
                           {In("in", "In")},
                           {Out("pitch", "Pitch", PortKind::Pitch), Out("gate", "Pitched", PortKind::Gate),
                            Out("level", "Level", PortKind::Cv)},
                           {P("thresh", "YIN threshold", 0.02f, 0.95f, 0.15f), P("conf", "Min confidence", 0, 1, 0.6f)});
    d.readouts = 5;
    r.push_back(d);
  }
  {
    auto in = stereoIn();
    in.push_back(In("freeze", "Freeze gate", PortKind::Gate));
    r.push_back(def<DarkVerb>("fx.dark", "Dark Reverb", FX, "DarkReverb",
                              "Long, dark, modulated tank with freeze.", Rate::Global, in, stereoOut(),
                              {P("decay", "Decay", 0.3f, 60, 4, Curve::Exp, "s"), P("damp", "Damping", 200, 16000, 3500, Curve::Exp, "Hz"),
                               P("lowcut", "Low cut", 10, 1000, 80, Curve::Exp, "Hz"), P("diff", "Diffusion", 0, 1, 0.7f),
                               P("mdepth", "Mod depth", 0, 1, 0.5f), P("mrate", "Mod rate", 0.01f, 5, 0.5f, Curve::Exp, "Hz"),
                               PT("freeze", "Freeze", false), P("mix", "Mix", 0, 1, 0.3f), P("width", "Width", 0, 2, 1)}));
  }
  r.push_back(def<Room>("fx.room", "Room", FX, "StereoSchroederReverb (SchroederReverb, CombFilter, AllpassFilter)",
                        "Classic Schroeder room.", Rate::Global, stereoIn(), stereoOut(),
                        {P("size", "Room size", 0, 1, 0.5f), P("mix", "Mix", 0, 1, 0.25f), P("width", "Width", 0, 2, 1),
                         P("xfeed", "Cross-feed", 0, 0.7f, 0.1f)}));
  r.push_back(def<StereoDelay>("fx.delay", "Delay", FX, "Delay, DelayLine (cubic reads)", "Clean stereo delay, free or tempo-synced.",
                               Rate::Global, stereoIn(), stereoOut(),
                               {P("ms", "Time", 1, 2000, 350, Curve::Exp, "ms"), PT("sync", "Tempo sync", true),
                                PE("div", "Division", divisionLabels(), 5), P("fb", "Feedback", -0.95f, 0.95f, 0.4f),
                                P("mix", "Mix", 0, 1, 0.3f), P("ratio", "Right time ratio", 0.5f, 2, 1.5f)}));
  r.push_back(def<Tape>("fx.tape", "Tape Delay", FX, "TapeDelay (delay_tape recipe)", "Wow, flutter and oxide-dark repeats.",
                        Rate::Global, stereoIn(), stereoOut(),
                        {P("ms", "Time", 20, 2000, 420, Curve::Exp, "ms"), PT("sync", "Tempo sync", false),
                         PE("div", "Division", divisionLabels(), 4), P("wow", "Wow", 0, 1, 0.3f), P("fb", "Feedback", 0, 1.1f, 0.45f),
                         P("mix", "Mix", 0, 1, 0.3f)}));
  {
    auto in = stereoIn();
    in.push_back(In("time", "Time CV (oct)", PortKind::Cv));
    r.push_back(def<Bbd>("fx.bbd", "BBD Delay", FX, "BbdDelay (delay_bbd recipe)",
                         "Bucket brigade: time changes glide in pitch and slow clocks darken.", Rate::Global, in, stereoOut(),
                         {P("ms", "Time", 90, 1600, 300, Curve::Exp, "ms"), PT("sync", "Tempo sync", false),
                          PE("div", "Division", divisionLabels(), 4), P("fb", "Feedback", 0, 0.95f, 0.5f), P("mix", "Mix", 0, 1, 0.35f)}));
  }
  r.push_back(def<StereoChorus>("fx.chorus", "Chorus", FX, "Chorus", "Two modulated lines at offset rates.", Rate::Global,
                                stereoIn(), stereoOut(),
                                {P("rate", "Rate", 0.05f, 8, 0.6f, Curve::Exp, "Hz"), P("depth", "Depth", 0, 10, 3, Curve::Linear, "ms"),
                                 P("base", "Base delay", 1, 30, 12, Curve::Linear, "ms"), P("mix", "Mix", 0, 1, 0.4f)}));
  {
    auto in = stereoIn();
    in.push_back(In("color", "Colour CV", PortKind::Cv));
    r.push_back(def<Swarm>("fx.swarm", "Allpass Swarm", FX, "fx_swarm recipe", "Metallic bloom held at the edge of feedback.",
                           Rate::Global, in, stereoOut(),
                           {P("color", "Colour", 0, 1, 0.5f), P("regen", "Regeneration", 0, 1.2f, 0.8f), P("mix", "Mix", 0, 1, 0.4f)}));
  }
  r.push_back(def<Diffuse>("fx.diffuse", "Diffuser", FX, "fx_diffuse recipe", "Four prime taps: instant ambience.", Rate::Global,
                           stereoIn(), stereoOut(), {P("size", "Size", 0, 1, 0.6f), P("mix", "Wet", 0, 1, 0.5f)}));
  r.push_back(def<Grain>("fx.grain", "Grain Cloud", FX, "gran_cloud recipe", "Three wandering taps smear anything into a cloud.",
                         Rate::Global, stereoIn(), stereoOut(), {P("spread", "Spread", 0, 1, 0.3f), P("mix", "Mix", 0, 1, 0.4f)}));
  r.push_back(def<Comp>("dyn.comp", "Compressor", DY, "Compressor (CompressorStaticCurve, GainReductionSmoother, EnvelopeFollower)",
                        "Linked stereo feed-forward compressor.", Rate::Global, stereoIn(), stereoOut(),
                        {P("thresh", "Threshold", -60, 0, -18, Curve::Linear, "dB"), P("ratio", "Ratio", 1, 20, 4, Curve::Exp),
                         P("knee", "Knee", 0, 24, 6, Curve::Linear, "dB"), P("atk", "Attack", 0.1f, 200, 10, Curve::Exp, "ms"),
                         P("rel", "Release", 5, 2000, 150, Curve::Exp, "ms"), P("makeup", "Makeup", 0, 24, 3, Curve::Linear, "dB")}));
  r.push_back(def<FbComp>("dyn.fbcomp", "FET Compressor", DY, "comp_feedback recipe",
                          "Feedback compressor with program-dependent release.", Rate::Global, stereoIn(), stereoOut(),
                          {P("thresh", "Threshold", 0.01f, 1, 0.3f, Curve::Exp), P("amount", "Amount", 0, 20, 4),
                           P("makeup", "Makeup", 0, 24, 4, Curve::Linear, "dB")}));
}

}  // namespace alembic::mods
