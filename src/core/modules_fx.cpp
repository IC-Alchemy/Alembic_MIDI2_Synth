// Global effects, dynamics, analysis and the I/O modules that connect a patch
// to the instrument (notes in, voices out, controllers, macros, master out).

#include <array>
#include <atomic>
#include <memory>
#include <utility>

#include "core/modules_common.h"
#include "core/patch.h"
#include "rpdspx86/DSPFunctions.h"
#include "rpdspx86/analysis.h"
#include "rpdspx86/bbd_delay.h"
#include "rpdspx86/dark_reverb.h"
#include "rpdspx86/dynamics.h"
#include "rpdspx86/effects.h"
#include "rpdspx86/tape_delay.h"
#include "rpdspx86/transport.h"

namespace alembic::mods {
namespace {

std::vector<PortSpec> stereoIn() { return {In("l", "In L"), In("r", "In R (normalled to L)")}; }
std::vector<PortSpec> stereoOut() { return {Out("l", "Out L"), Out("r", "Out R")}; }
inline const float* rightIn(const ProcessArgs& a) { return a.connected[1] ? a.in[1] : a.in[0]; }

// Control fades, not audio filtering: preserve transients and make the transition
// duration independent of block size. Do not restart an unchanged target each block.
// A linear ramp for effect and mixer controls (5 ms by default). Each sample is
// computed from where the ramp started, not by adding a step per sample: a
// float step summed a few hundred times drifts by several 1e-6, enough to
// overshoot the target line of a fade.
struct FxControl {
  float cur = 0, from = 0, to = 0;
  int length = 1, pos = 0, total = 0;
  bool primed = false;
  void prepare(float sr, float milliseconds = 5.f) {
    const float rate = sr > 1.f ? sr : rpdspx86::kDefaultSampleRate;
    length = std::max(1, static_cast<int>((std::max(0.f, milliseconds) * 0.001f) * rate));
    reset();
  }
  void reset() { primed = false; }
  void hold(float value) {
    cur = from = to = value;
    pos = total = 0;
    primed = true;
  }
  // A new target starts a full-length ramp from the current value; repeating
  // the target leaves a ramp in progress alone.
  void setTarget(float value) {
    if (!primed) {
      hold(value);
    } else if (value != to) {
      from = cur;
      to = value;
      pos = 0;
      total = length;
    }
  }
  float next() {
    if (pos < total) {
      ++pos;
      cur = pos == total ? to : from + (to - from) * (float(pos) / float(total));
    }
    return cur;
  }
  bool settledAt(float value) const { return primed && pos >= total && cur == value; }
};

// Contain a broken upstream signal before it can poison compressor/meter state.
inline float finiteAudio(float x) { return std::isfinite(x) ? x : 0.f; }
inline float blendClip(float x, float mix) {
  return mix == 0.f ? x : (1.f - mix) * x + mix * rpdspx86::softClip(x);
}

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
      a.out[1][n] = (l->triggered && a.firstSpan() && n == 0) ? 0.f : gate;
      a.out[2][n] = l->velocity;
      a.out[3][n] = l->pressureBlock ? l->pressureBlock[n] : l->pressure;
      a.out[4][n] = l->timbreBlock ? l->timbreBlock[n] : l->timbre;
      a.out[5][n] = l->perNoteMod;
      a.out[6][n] = l->random;
      a.out[7][n] = l->releaseVelocity;
    }
  }
};

// --- io.pernote: one per-note controller, or the note's own bend --------------------
struct PerNote final : ModuleDsp {
  float k = 1, value = 0;
  bool fresh = true;
  void prepare(float sr) override { k = 1.f - std::exp(-1.f / (0.004f * sr)); }
  void reset() override { fresh = true; }
  void process(ProcessArgs& a) override {
    const LaneInfo* l = a.lane;
    const int kind = int(std::lround(a.p[0]));
    float target = 0;
    if (l && kind == 2) {
      target = std::clamp(l->noteBend / 12.f, -1.f, 1.f);
    } else if (l && l->perNote) {
      const size_t slot = size_t(perNoteSlot(kind == 0, int(std::lround(a.p[1]))));
      if (l->perNote->received[slot]) {
        target = l->perNote->value[slot];
        if (a.p[2] > 0.5f) target = target * 2.f - 1.f;
      }
    }
    if (fresh) value = target;  // a new voice starts at its value instead of sliding there
    fresh = false;
    for (int n = 0; n < a.frames; ++n) a.out[0][n] = value += k * (target - value);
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
  // Ease level/pan changes while leaving audio-rate Level CV (e.g. envelopes) intact.
  FxControl left, right;
  void prepare(float sr) override {
    left.prepare(sr);
    right.prepare(sr);
  }
  void reset() override {
    left.reset();
    right.reset();
  }
  void process(ProcessArgs& a) override {
    const LaneInfo* l = a.lane;
    const float vol = l ? l->perNoteVolume : 1.f;
    const float notePan = l ? l->perNotePan : 0.f;
    const float spread = l ? l->random * a.p[2] : 0.f;
    const float pan = std::clamp(a.p[1] + notePan + spread + blockInputMean(a, 1), -1.f, 1.f);
    const float level = a.p[0] * vol;
    left.setTarget(level * rpdspx86::equalPowerPanLeft(pan));
    right.setTarget(level * rpdspx86::equalPowerPanRight(pan));
    const bool cv = a.connected[2];
    for (int n = 0; n < a.frames; ++n) {
      const float x = a.in[0][n] * (cv ? std::clamp(a.in[2][n], 0.f, 2.f) : 1.f);
      a.out[0][n] = x * left.next();
      a.out[1][n] = x * right.next();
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
  rpdspx86::RmsPeakMeter meterL, meterR;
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
  FxControl rampL, rampR, clipMix;
  void prepare(float sr) override {
    rampL.prepare(sr);
    rampR.prepare(sr);
    clipMix.prepare(sr);
  }
  void reset() override {
    rampL.reset();
    rampR.reset();
    clipMix.reset();
  }
  void process(ProcessArgs& a) override {
    const float gain = a.p[0] <= -60.f || a.p[3] > 0.5f ? 0.f : rpdspx86::dbToGain(a.p[0]);
    clipMix.setTarget(a.p[1] > 0.5f ? 1.f : 0.f);
    const float pan = std::clamp(a.p[2], -1.f, 1.f);
    rampL.setTarget(gain * std::min(1.f, 1.f - pan));
    rampR.setTarget(gain * std::min(1.f, 1.f + pan));
    const float* r = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      float l = finiteAudio(a.in[0][n] * rampL.next());
      float rr = finiteAudio(r[n] * rampR.next());
      mixerMeter.process(l, rr);
      const float mix = clipMix.next();
      l = blendClip(l, mix);
      rr = blendClip(rr, mix);
      a.out[0][n] = l;
      a.out[1][n] = rr;
      meter.process(l, rr);
    }
    if (a.lastSpan() && meter.publish()) mixerMeter.publish();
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
  // Fader, balance, mute and bypass transitions take 5 ms at any sample rate.
  std::array<FxControl, channels> rampL{}, rampR{};
  FxControl master, compMix, compMakeup, clipMix;
  rpdspx86::Compressor comp;
  float compSet[4] = {1e9f, 0, 0, 0};  // last threshold/ratio/attack/release sent

  void prepare(float sr) override {
    for (auto& ramp : rampL) ramp.prepare(sr);
    for (auto& ramp : rampR) ramp.prepare(sr);
    master.prepare(sr);
    compMix.prepare(sr);
    compMakeup.prepare(sr);
    clipMix.prepare(sr);
    comp.prepare(sr);
    comp.setKneeWidthDb(6.f);
    comp.setMakeupGainDb(0.f);
    reset();
  }
  void reset() override {
    for (auto& ramp : rampL) ramp.reset();
    for (auto& ramp : rampR) ramp.reset();
    master.reset();
    compMix.reset();
    compMakeup.reset();
    clipMix.reset();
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
      const float gain = off ? 0.f : rpdspx86::dbToGain(a.p[k]);
      const float pan = std::clamp(a.p[channels + k], -1.f, 1.f);
      const float targetL = gain * std::min(1.f, 1.f - pan);
      const float targetR = gain * std::min(1.f, 1.f + pan);
      auto& rl = rampL[size_t(k)];
      auto& rr = rampR[size_t(k)];
      rl.setTarget(targetL);
      rr.setTarget(targetR);
      if (off && rl.settledAt(0.f) && rr.settledAt(0.f)) continue;
      const float* inL = a.in[2 * k];
      const float* inR = a.connected[2 * k + 1] ? a.in[2 * k + 1] : inL;
      auto& channelMeter = mixerMeters[size_t(k)];
      for (int n = 0; n < a.frames; ++n) {
        const float left = finiteAudio(inL[n] * rl.next());
        const float right = finiteAudio(inR[n] * rr.next());
        l[n] += left;
        r[n] += right;
        channelMeter.process(left, right);
      }
    }
    for (int n = 0; n < a.frames; ++n) {
      l[n] = finiteAudio(l[n]);
      r[n] = finiteAudio(r[n]);
    }
    compress(a, l, r);
    master.setTarget(a.p[kVol] <= -60.f ? 0.f : rpdspx86::dbToGain(a.p[kVol]));
    clipMix.setTarget(a.p[kClip] > 0.5f ? 1.f : 0.f);
    for (int n = 0; n < a.frames; ++n) {
      const float gain = master.next();
      const float mix = clipMix.next();
      l[n] = blendClip(finiteAudio(l[n] * gain), mix);
      r[n] = blendClip(finiteAudio(r[n] * gain), mix);
      meter.process(l[n], r[n]);
      a.out[0][n] = l[n];
      a.out[1][n] = r[n];
    }
    if (a.lastSpan() && meter.publish())
      for (auto& channelMeter : mixerMeters) channelMeter.publish();
  }

  // Linked-stereo bus compressor on the summed mix, before the master volume.
  // Fade the bypass and post-compression makeup independently; makeup must not
  // affect the dry path. Skip the compressor only after its bypass fade completes.
  void compress(ProcessArgs& a, float* l, float* r) {
    const bool on = a.p[kComp] > 0.5f;
    if (on && compMix.settledAt(0.f)) comp.reset();  // coming back on: no stale gain reduction
    compMix.setTarget(on ? 1.f : 0.f);
    if (compMix.settledAt(0.f)) return;
    const float* p = a.p + kComp + 1;
    if (p[0] != compSet[0]) comp.setThresholdDb(compSet[0] = p[0]);
    if (p[1] != compSet[1]) comp.setRatio(compSet[1] = p[1]);
    if (p[2] != compSet[2] || p[3] != compSet[3]) comp.setAttackRelease(compSet[2] = p[2], compSet[3] = p[3]);
    compMakeup.setTarget(rpdspx86::dbToGain(p[4]));
    if (compMix.settledAt(1.f)) {
      comp.processStereo(l, r, size_t(a.frames));
      for (int n = 0; n < a.frames; ++n) {
        const float makeup = compMakeup.next();
        l[n] *= makeup;
        r[n] *= makeup;
      }
      return;
    }
    float wl[kBlock], wr[kBlock];
    std::copy(l, l + a.frames, wl);
    std::copy(r, r + a.frames, wr);
    comp.processStereo(wl, wr, size_t(a.frames));
    for (int n = 0; n < a.frames; ++n) {
      const float mix = compMix.next();
      const float makeup = compMakeup.next();
      l[n] = (1.f - mix) * l[n] + mix * wl[n] * makeup;
      r[n] = (1.f - mix) * r[n] + mix * wr[n] * makeup;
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
  rpdspx86::YinPitchDetector<1024, 512> yin;
  rpdspx86::ZeroCrossingPitchDetector zc;
  rpdspx86::RmsPeakMeter meter;
  rpdspx86::OnePoleLowpass levelSmooth;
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
      const bool pitched = yin.hasPitch() && yin.confidence() >= a.p[1];
      if (pitched) heldVoct = hzToVoct(yin.frequencyHz());
      a.out[0][n] = heldVoct;
      a.out[1][n] = pitched ? 1.f : 0.f;
    }
    if (a.lastSpan() && ++blocks >= 75) {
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
  enum Param { kDecay, kDamp, kLowCut, kDiffusion, kModDepth, kModRate, kMix, kWidth,
               kVoicing, kBassDecay, kTrebleDecay };
  // This scale keeps the legacy Character ring timing at 48 kHz. The actual
  // delay storage is sized for the host rate in prepare(), off the audio thread.
  rpdspx86::DarkReverb<65536, rpdspx86::DarkReverbStorage::Float> rv;
  static constexpr int kTankStep = 16;
  std::array<FxControl, kMix> tank;
  std::array<float, kMix> applied{};
  int untilTankStep = 0;
  FxControl mix, width;
  void prepare(float sr) override {
    rv.prepare(sr);
    for (auto& control : tank) control.prepare(rpdspx86::safeSampleRate(sr) / kTankStep, 30.f);
    applied.fill(-1.f);
    untilTankStep = 0;
    mix.prepare(sr);
    width.prepare(sr);
  }
  void reset() override {
    rv.reset();
    for (auto& control : tank) control.reset();
    applied.fill(-1.f);
    untilTankStep = 0;
    mix.reset();
    width.reset();
  }
  void process(ProcessArgs& a) override {
    for (size_t i = 0; i < tank.size(); ++i) tank[i].setTarget(a.p[i]);
    mix.setTarget(a.p[kMix]);
    width.setTarget(a.p[kWidth]);
    // The library crossfades warm voicings without clearing their tails.
    rv.setVoicing(static_cast<rpdspx86::DarkReverbVoicing>(int(a.p[kVoicing])));
    const float* r = rightIn(a);
    for (int n = 0; n < a.frames;) {
      if (untilTankStep == 0) {
        // Keep nonlinear coefficient updates at a fixed cadence across spans.
        const auto changed = [this](Param p) {
          const float value = tank[p].next();
          return std::exchange(applied[p], value) != value;
        };
        if (changed(kDecay)) rv.setDecaySeconds(applied[kDecay]);
        if (changed(kDamp)) rv.setDampingHz(applied[kDamp]);
        if (changed(kLowCut)) rv.setLowCutHz(applied[kLowCut]);
        if (changed(kDiffusion)) rv.setDiffusion(applied[kDiffusion]);
        if (changed(kModRate)) rv.setModRateHz(applied[kModRate]);
        if (changed(kModDepth)) rv.setModDepth(applied[kModDepth]);
        rv.setDecayRatios(a.p[kBassDecay], a.p[kTrebleDecay]);  // shelves smooth internally
        untilTankStep = kTankStep;
      }
      const int count = std::min(a.frames - n, untilTankStep);
      untilTankStep -= count;
      for (const int end = n + count; n < end; ++n) {
        const float left = finiteAudio(a.in[0][n]), right = finiteAudio(r[n]);
        rv.setMix(mix.next());
        rv.setWidth(width.next());
        const auto y = rv.process(left, right);
        a.out[0][n] = y[0];
        a.out[1][n] = y[1];
      }
    }
  }
};

// --- fx.room: StereoSchroederReverb -------------------------------------------------------
struct Room final : ModuleDsp {
  std::unique_ptr<rpdspx86::StereoSchroederReverb> rv = std::make_unique<rpdspx86::StereoSchroederReverb>();
  FxControl size, mix, width, crossfeed;
  void prepare(float sr) override {
    rv->prepare(sr);
    rv->setRightPreDelaySamples(size_t(0.0037f * sr));
    size.prepare(sr);
    mix.prepare(sr);
    width.prepare(sr);
    crossfeed.prepare(sr);
  }
  void reset() override {
    rv->reset();
    size.reset();
    mix.reset();
    width.reset();
    crossfeed.reset();
  }
  void process(ProcessArgs& a) override {
    size.setTarget(a.p[0]);
    mix.setTarget(a.p[1]);
    width.setTarget(a.p[2]);
    crossfeed.setTarget(a.p[3]);
    const float* r = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = a.in[0][n], right = r[n];
      rv->setRoomSize(size.next());
      rv->setMix(mix.next());
      rv->setWidth(width.next());
      rv->setCrossfeed(crossfeed.next());
      const auto y = rv->process(left, right);
      a.out[0][n] = y[0];
      a.out[1][n] = y[1];
    }
  }
};

// Delay time: free in ms, or a tempo division.
inline float delayMs(const ProcessArgs& a, int msIdx, int syncIdx, int divIdx) {
  if (a.p[syncIdx] > 0.5f && a.global && a.global->tempoBpm > 0) {
    const int d = std::clamp(int(a.p[divIdx]), 0, int(rpdspx86::transport::kDivisionCount) - 1);
    const float beats = float(rpdspx86::transport::kDivisionNumerator[d]) / float(rpdspx86::transport::kDivisionDenominator[d]);
    return beats * 60000.f / a.global->tempoBpm;
  }
  return a.p[msIdx];
}
std::vector<std::string> divisionLabels() {
  std::vector<std::string> v;
  for (size_t i = 0; i < rpdspx86::transport::kDivisionCount; ++i) v.push_back(rpdspx86::transport::kDivisionNames[i]);
  return v;
}

// --- fx.delay: independent Delay<> lines with a right-time ratio -------------------------
constexpr size_t kDelayCapacity = size_t(1) << 18;  // 2.7 s at 96 kHz
struct StereoDelay final : ModuleDsp {
  std::unique_ptr<rpdspx86::Delay<kDelayCapacity>> l = std::make_unique<rpdspx86::Delay<kDelayCapacity>>();
  std::unique_ptr<rpdspx86::Delay<kDelayCapacity>> r = std::make_unique<rpdspx86::Delay<kDelayCapacity>>();
  FxControl timeL, timeR, feedback, mix;
  float sr = 48000;
  void prepare(float s) override {
    sr = rpdspx86::safeSampleRate(s);
    l->prepare(sr);
    r->prepare(sr);
    timeL.prepare(sr, 30.f);
    timeR.prepare(sr, 30.f);
    feedback.prepare(sr);
    mix.prepare(sr);
  }
  void reset() override {
    l->reset();
    r->reset();
    timeL.reset();
    timeR.reset();
    feedback.reset();
    mix.reset();
  }
  void process(ProcessArgs& a) override {
    const float samples = delayMs(a, 0, 1, 2) * 0.001f * sr;
    timeL.setTarget(std::clamp(samples, 0.f, float(kDelayCapacity - 2)));
    timeR.setTarget(std::clamp(samples * a.p[5], 0.f, float(kDelayCapacity - 2)));
    feedback.setTarget(std::clamp(a.p[3], -0.99f, 0.99f));
    mix.setTarget(a.p[4]);
    l->setMix(1.f);
    r->setMix(1.f);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = a.in[0][n], right = in2[n];
      const float fb = feedback.next(), wet = mix.next();
      l->setDelaySamples(timeL.next());
      r->setDelaySamples(timeR.next());
      l->setFeedback(fb);
      r->setFeedback(fb);
      const float wl = l->process(left);
      const float wr = r->process(right);
      a.out[0][n] = left * (1.f - wet) + wl * wet;
      a.out[1][n] = right * (1.f - wet) + wr * wet;
    }
  }
};

// --- fx.tape: TapeDelay ---------------------------------------------------------------------
struct Tape final : ModuleDsp {
  std::unique_ptr<rpdspx86::TapeDelay<kDelayCapacity>> l = std::make_unique<rpdspx86::TapeDelay<kDelayCapacity>>();
  std::unique_ptr<rpdspx86::TapeDelay<kDelayCapacity>> r = std::make_unique<rpdspx86::TapeDelay<kDelayCapacity>>();
  FxControl timeL, timeR, wowL, wowR, feedback, mix;
  float sr = 48000;
  void prepare(float s) override {
    sr = rpdspx86::safeSampleRate(s);
    l->prepare(sr);
    r->prepare(sr);
    timeL.prepare(sr, 30.f);
    timeR.prepare(sr, 30.f);
    wowL.prepare(sr, 30.f);
    wowR.prepare(sr, 30.f);
    feedback.prepare(sr);
    mix.prepare(sr);
  }
  void reset() override {
    l->reset();
    r->reset();
    timeL.reset();
    timeR.reset();
    wowL.reset();
    wowR.reset();
    feedback.reset();
    mix.reset();
  }
  void process(ProcessArgs& a) override {
    constexpr float maxDelay = float(kDelayCapacity - 2);
    const float samples = std::clamp(delayMs(a, 0, 1, 2) * 0.001f * sr, 8.f, float(kDelayCapacity - 8));
    const float rightSamples = std::clamp(samples * 1.013f, 1.f, maxDelay);
    const float wow = std::min(a.p[3] * 0.002f * sr, samples - 2.f);
    timeL.setTarget(samples);
    timeR.setTarget(rightSamples);
    wowL.setTarget(std::clamp(wow, 0.f, std::min(samples - 1.f, maxDelay - samples)));
    wowR.setTarget(std::clamp(wow, 0.f, std::min(rightSamples - 1.f, maxDelay - rightSamples)));
    feedback.setTarget(a.p[4]);
    mix.setTarget(a.p[5]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = a.in[0][n], right = in2[n];
      const float dl = timeL.next(), dr = timeR.next();
      const float fb = feedback.next(), wet = mix.next();
      l->setDelaySamples(dl);
      r->setDelaySamples(dr);
      // Recheck each moving read head's headroom when ramps are retargeted independently.
      l->setWowSamples(std::clamp(wowL.next(), 0.f, std::min(dl - 1.f, maxDelay - dl)));
      r->setWowSamples(std::clamp(wowR.next(), 0.f, std::min(dr - 1.f, maxDelay - dr)));
      l->setFeedback(fb);
      r->setFeedback(fb);
      a.out[0][n] = left * (1.f - wet) + l->process(left) * wet;
      a.out[1][n] = right * (1.f - wet) + r->process(right) * wet;
    }
  }
};

// --- fx.bbd: BbdDelay --------------------------------------------------------------------------
constexpr size_t kBbdStages = 4096;
struct Bbd final : ModuleDsp {
  rpdspx86::BbdDelay<kBbdStages> l, r;
  FxControl clockL, clockR, feedback, mix;
  float sr = 48000;
  void prepare(float s) override {
    sr = rpdspx86::safeSampleRate(s);
    l.prepare(sr);
    r.prepare(sr);
    clockL.prepare(sr, 30.f);
    clockR.prepare(sr, 30.f);
    feedback.prepare(sr);
    mix.prepare(sr);
  }
  void reset() override {
    l.reset();
    r.reset();
    clockL.reset();
    clockR.reset();
    feedback.reset();
    mix.reset();
  }
  void process(ProcessArgs& a) override {
    // Delay is about stages / clock samples, so the clock follows the requested time.
    const float ms = delayMs(a, 0, 1, 2) * exp2Fast(blockInputMean(a, 2));
    const float clock = std::clamp(float(kBbdStages) / std::max(1.f, ms * 0.001f * sr), 0.05f, 1.f);
    clockL.setTarget(clock);
    clockR.setTarget(std::clamp(clock * 0.97f, 0.05f, 1.f));
    feedback.setTarget(std::clamp(a.p[3], 0.f, 0.95f));
    mix.setTarget(a.p[4]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = a.in[0][n], right = in2[n];
      const float fb = feedback.next(), wet = mix.next();
      l.setClock(clockL.next());
      r.setClock(clockR.next());
      l.setFeedback(fb);
      r.setFeedback(fb);
      a.out[0][n] = left * (1.f - wet) + l.process(left) * wet;
      a.out[1][n] = right * (1.f - wet) + r.process(right) * wet;
    }
  }
};

// --- fx.chorus: two Chorus<> lines at offset rates --------------------------------------------
struct StereoChorus final : ModuleDsp {
  rpdspx86::Chorus<4096> l, r;
  FxControl rate, depth, base, mix;
  void prepare(float sr) override {
    l.prepare(sr);
    r.prepare(sr);
    rate.prepare(sr);
    depth.prepare(sr, 30.f);
    base.prepare(sr, 30.f);
    mix.prepare(sr);
  }
  void reset() override {
    l.reset();
    r.reset();
    rate.reset();
    depth.reset();
    base.reset();
    mix.reset();
  }
  void process(ProcessArgs& a) override {
    rate.setTarget(a.p[0]);
    depth.setTarget(a.p[1]);
    base.setTarget(a.p[2]);
    mix.setTarget(a.p[3]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = a.in[0][n], right = in2[n];
      const float hz = rate.next(), depthMs = depth.next(), baseMs = base.next(), wet = mix.next();
      l.setRate(hz);
      r.setRate(hz * 1.17f);
      l.setDepthMilliseconds(depthMs);
      r.setDepthMilliseconds(depthMs);
      l.setBaseDelayMilliseconds(baseMs);
      r.setBaseDelayMilliseconds(baseMs * 1.1f);
      l.setMix(wet);
      r.setMix(wet);
      a.out[0][n] = l.process(left);
      a.out[1][n] = r.process(right);
    }
  }
};

// --- fx.swarm: fx_swarm ----------------------------------------------------------------------
struct Swarm final : ModuleDsp {
  float sl[5] = {}, sr2[5] = {};
  FxControl color, regen, mix;
  void prepare(float sr) override {
    color.prepare(sr);
    regen.prepare(sr);
    mix.prepare(sr);
    reset();
  }
  void reset() override {
    for (int i = 0; i < 5; ++i) sl[i] = sr2[i] = 0;
    color.reset();
    regen.reset();
    mix.reset();
  }
  void process(ProcessArgs& a) override {
    color.setTarget(a.p[0]);
    regen.setTarget(a.p[1]);
    mix.setTarget(a.p[2]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = a.in[0][n], right = in2[n];
      const float shade = std::clamp(color.next() + a.in[2][n], 0.f, 1.f);
      const float fb = regen.next(), wet = mix.next();
      a.out[0][n] = left * (1.f - wet) + rpdspx86::fx_swarm(left, shade, fb, sl) * wet;
      a.out[1][n] = right * (1.f - wet) + rpdspx86::fx_swarm(right, std::clamp(shade * 0.93f + 0.03f, 0.f, 1.f), fb, sr2) * wet;
    }
  }
};

// --- fx.diffuse: fx_diffuse ----------------------------------------------------------------
constexpr int kDiffuseLen = 4096;
struct Diffuse final : ModuleDsp {
  std::vector<float> bl = std::vector<float>(kDiffuseLen), br = std::vector<float>(kDiffuseLen);
  float sl[1] = {}, sr2[1] = {};
  FxControl size, mix;
  void prepare(float sr) override {
    size.prepare(sr, 30.f);
    mix.prepare(sr);
    reset();
  }
  void reset() override {
    std::fill(bl.begin(), bl.end(), 0.f);
    std::fill(br.begin(), br.end(), 0.f);
    sl[0] = sr2[0] = 0;
    size.reset();
    mix.reset();
  }
  void process(ProcessArgs& a) override {
    size.setTarget(a.p[0]);
    mix.setTarget(a.p[1]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = a.in[0][n], right = in2[n];
      const float room = size.next(), wet = mix.next();
      // Keep the recipe's additive wet gain while gliding the fractional taps.
      a.out[0][n] = rpdspx86::fx_diffuse(left, bl.data(), kDiffuseLen, room, wet, sl);
      a.out[1][n] = rpdspx86::fx_diffuse(right, br.data(), kDiffuseLen, room * 0.91f, wet, sr2);
    }
  }
};

// --- fx.grain: gran_cloud ------------------------------------------------------------------
constexpr int kGrainLen = 1 << 16;
struct Grain final : ModuleDsp {
  std::vector<float> bl = std::vector<float>(kGrainLen), br = std::vector<float>(kGrainLen);
  float sl[4] = {}, sr2[4] = {};
  uint32_t rl = 1, rr = 977;
  FxControl mix;
  void prepare(float sr) override {
    mix.prepare(sr);
    reset();
  }
  void reset() override {
    std::fill(bl.begin(), bl.end(), 0.f);
    std::fill(br.begin(), br.end(), 0.f);
    for (int i = 0; i < 4; ++i) sl[i] = sr2[i] = 0;
    mix.reset();
  }
  void process(ProcessArgs& a) override {
    const float spread = std::clamp(a.p[0] * float(kGrainLen - 5), 0.f, float(kGrainLen - 5));
    mix.setTarget(a.p[1]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = a.in[0][n], right = in2[n];
      const float wet = mix.next();
      a.out[0][n] = left * (1.f - wet) + rpdspx86::gran_cloud(left, bl.data(), kGrainLen, spread, &rl, sl) * wet;
      a.out[1][n] = right * (1.f - wet) + rpdspx86::gran_cloud(right, br.data(), kGrainLen, spread, &rr, sr2) * wet;
    }
  }
};

// --- dyn.comp: Compressor (linked stereo) -------------------------------------------------
struct Comp final : ModuleDsp {
  rpdspx86::Compressor c;
  FxControl makeup;
  void prepare(float sr) override {
    makeup.prepare(sr);
    c.prepare(sr);
    c.setMakeupGainDb(0.f);
    reset();
  }
  void reset() override {
    c.reset();
    makeup.reset();
  }
  void process(ProcessArgs& a) override {
    c.setThresholdDb(a.p[0]);
    c.setRatio(a.p[1]);
    c.setKneeWidthDb(a.p[2]);
    c.setAttackRelease(a.p[3], a.p[4]);
    makeup.setTarget(rpdspx86::dbToGain(a.p[5]));
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      float left = finiteAudio(a.in[0][n]), right = finiteAudio(in2[n]);
      c.processStereo(left, right);
      const float gain = makeup.next();
      a.out[0][n] = left * gain;
      a.out[1][n] = right * gain;
    }
  }
};

// --- dyn.fbcomp: comp_feedback --------------------------------------------------------------
struct FbComp final : ModuleDsp {
  rpdspx86::FeedbackCompressorCoefficients coeff{};
  float sl[2] = {}, sr2[2] = {};
  FxControl makeup, threshold, amount;
  void prepare(float sr) override {
    makeup.prepare(sr);
    threshold.prepare(sr);
    amount.prepare(sr);
    coeff = rpdspx86::make_comp_feedback_coefficients(sr);
    reset();
  }
  void reset() override {
    sl[0] = sl[1] = sr2[0] = sr2[1] = 0;
    makeup.reset();
    threshold.reset();
    amount.reset();
  }
  void process(ProcessArgs& a) override {
    makeup.setTarget(rpdspx86::dbToGain(a.p[2]));
    threshold.setTarget(a.p[0]);
    amount.setTarget(a.p[1]);
    const float* in2 = rightIn(a);
    for (int n = 0; n < a.frames; ++n) {
      const float left = finiteAudio(a.in[0][n]), right = finiteAudio(in2[n]);
      const float gain = makeup.next(), thresh = threshold.next(), ratio = amount.next();
      a.out[0][n] = rpdspx86::comp_feedback(left, thresh, ratio, coeff, sl) * gain;
      a.out[1][n] = rpdspx86::comp_feedback(right, thresh, ratio, coeff, sr2) * gain;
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
                          PI("bend", "Bend range", 0, 96, 0, "st"),
                          PE("pcurve", "Pressure curve", {"Linear", "Firm"})});
    for (auto& param : d.params) param.modulatable = false;
    r.push_back(d);
  }
  {
    auto d = def<PerNote>("io.pernote", "Per-Note Controller", IO, "(engine) MIDI 2.0 per-note controllers",
                          "One MIDI 2.0 per-note controller, by number, or how far the note has been bent "
                          "(full scale is an octave). 0 until the note receives it.",
                          Rate::Voice, {}, {Out("out", "Out", PortKind::Cv)},
                          {PE("kind", "Kind", {"Registered", "Assignable", "Note bend"}),
                           PI("index", "Number", 0, 255, 1),
                           PE("range", "Range", {"0 to 100%", "Centered"})});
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
    r.push_back(def<DarkVerb>("fx.dark", "Dark Reverb", FX, "DarkReverb (Character, FDN 8, FDN 12)",
                              "Long, dark stereo reverb with three voicings and separate bass and treble decay trims.",
                              Rate::Global, stereoIn(), stereoOut(),
                              {P("decay", "Decay", 0.3f, 60, 4, Curve::Exp, "s"), P("damp", "Damping", 200, 16000, 3500, Curve::Exp, "Hz"),
                               P("lowcut", "Low cut", 10, 1000, 80, Curve::Exp, "Hz"), P("diff", "Diffusion", 0, 1, 0.7f),
                               P("mdepth", "Mod depth", 0, 1, 0.5f), P("mrate", "Mod rate", 0.01f, 5, 0.5f, Curve::Exp, "Hz"),
                               P("mix", "Mix", 0, 1, 0.3f), P("width", "Width", 0, 2, 1),
                               PE("voicing", "Voicing", {"Character", "FDN 8", "FDN 12"}),
                               P("bassdecay", "Bass decay", 0.1f, 1, 1, Curve::Linear, "x"),
                               P("trebledecay", "Treble decay", 0.1f, 1, 1, Curve::Linear, "x")}));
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
