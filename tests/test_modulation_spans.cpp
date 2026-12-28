// Direct DSP regression tests: partitioning one logical block must not change its clock or CV window.
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "core/module.h"
#include "rpdspx86/transport.h"
#include "test_main.h"

using namespace alembic;

namespace {
constexpr float kSr = 48000.f;
constexpr float kTolerance = 2e-6f;

struct Fixture {
  const ModuleDef* def;
  std::unique_ptr<ModuleDsp> dsp;
  std::array<float, kMaxParams> params{};
  float input[kMaxPorts][kBlock] = {};
  float snapshot[kMaxPorts][kBlock] = {};
  float output[kMaxPorts][kBlock] = {};
  GlobalInfo global;
  LaneInfo lane;

  explicit Fixture(const char* type) : def(findModule(type)) {
    CHECK_MSG(def != nullptr, "%s missing", type);
    if (!def) return;
    for (size_t i = 0; i < def->params.size(); ++i) params[i] = def->params[i].def;
    dsp = def->make();
    dsp->prepare(kSr);
    global.sampleRate = kSr;
    global.running = true;
    lane.index = 2;
    lane.velocity = 0.8f;
  }

  void set(const char* key, float value) {
    const int index = def->paramIndex(key);
    CHECK_MSG(index >= 0, "%s.%s missing", def->type.c_str(), key);
    if (index >= 0) params[size_t(index)] = value;
  }

  void begin(int block) {
    global.blockIndex = uint64_t(block);
    const float beatsPerSample = global.tempoBpm / (60.f * kSr);
    global.beatPosition = double(block * kBlock) * double(beatsPerSample);
    lane.triggered = block % 7 == 0;
    for (int k = 0; k < kMaxPorts; ++k) {
      std::copy(input[k], input[k] + kBlock, snapshot[k]);
      std::fill(output[k], output[k] + kBlock, std::numeric_limits<float>::quiet_NaN());
    }
  }

  void span(int offset, int count, int full = kBlock, bool context = true) {
    ProcessArgs a;
    a.sampleRate = kSr;
    a.frames = count;
    a.blockFrames = context ? full : 0;
    a.blockOffset = offset;
    a.p = params.data();
    LaneInfo localLane = lane;
    localLane.triggered = lane.triggered && offset == 0;
    localLane.pitchBlock = snapshot[12] + offset;
    localLane.pressureBlock = snapshot[13] + offset;
    localLane.timbreBlock = snapshot[14] + offset;
    GlobalInfo localGlobal = global;
    localGlobal.lastPitchBlock = snapshot[12] + offset;
    localGlobal.anyGateBlock = snapshot[15] + offset;
    const float beatsPerSample = global.tempoBpm / (60.f * kSr);
    localGlobal.beatPosition += double(offset) * double(beatsPerSample);
    a.lane = def->rate == Rate::Voice ? &localLane : nullptr;
    a.global = &localGlobal;
    for (int k = 0; k < kMaxPorts; ++k) {
      a.in[k] = input[k] + offset;
      a.blockIn[k] = context ? snapshot[k] : nullptr;
      a.out[k] = output[k] + offset;
      a.connected[k] = k < def->dspInputCount();
    }
    dsp->process(a);
  }

  void render(bool split) {
    if (split) {
      span(0, 1);
      span(1, 7);
      span(8, 24);
    } else {
      span(0, kBlock);
    }
  }
};

bool same(const Fixture& whole, const Fixture& split, int block, int frames = kBlock) {
  for (size_t k = 0; k < whole.def->outputs.size(); ++k)
    for (int n = 0; n < frames; ++n) {
      const float x = whole.output[k][n], y = split.output[k][n];
      if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x - y) > kTolerance) {
        CHECK_MSG(false, "%s block %d port %zu sample %d: whole %.9g split %.9g",
                  whole.def->type.c_str(), block, k, n, x, y);
        return false;
      }
    }
  return true;
}

void varyingInputs(Fixture& f, int block) {
  for (int k = 0; k < f.def->dspInputCount(); ++k)
    for (int n = 0; n < kBlock; ++n) {
      const auto& port = f.def->inputs[size_t(k)];
      if (port.kind == PortKind::Gate)
        f.input[k][n] = ((block * kBlock + n) % 113 >= 8 && (block * kBlock + n) % 113 < 83) ? 1.f : 0.f;
      else
        f.input[k][n] = 0.25f + 0.2f * std::sin(float(block * kBlock + n + k * 17) * 0.13f);
    }
}

struct TransportScope {
  rpdspx86::transport::State saved = rpdspx86::transport::read();
  uint32_t ppqn = rpdspx86::transport::ppqn();
  float sr = rpdspx86::transport::sampleRate();
  TransportScope() {
    rpdspx86::transport::configure(96, kSr);
    rpdspx86::transport::setRunning(true);
  }
  ~TransportScope() {
    rpdspx86::transport::configure(ppqn, sr);
    rpdspx86::transport::publish(saved.tick, saved.micros, saved.shuffleTicks);
    rpdspx86::transport::setRunning(saved.running);
  }
};
}  // namespace

TEST(modulation_spans_physical_voices_keep_full_cv_windows_and_gain_ramps) {
  for (const char* type : {"phys.ks", "phys.string", "phys.eks", "phys.braid", "phys.tension", "synth.voice"}) {
    Fixture whole(type), split(type);
    if (!whole.dsp || !split.dsp) return;
    for (int b = 0; b < 100; ++b) {
      varyingInputs(whole, b);
      varyingInputs(split, b);
      if (b == 30 || b == 60) {
        const float level = b == 30 ? 0.15f : 0.7f;
        const char* param = whole.def->paramIndex("level") >= 0 ? "level" : "gain";
        whole.set(param, level);
        split.set(param, level);
      }
      whole.begin(b);
      split.begin(b);
      whole.render(false);
      split.render(true);
      if (!same(whole, split, b)) return;
    }
  }
}

TEST(modulation_spans_continuous_inputs_keep_the_full_block_window) {
  for (const char* type : {"mod.lfo", "mod.randcubic", "mod.hesitate", "mod.lorenz",
                           "env.follow", "util.cv", "util.slew", "util.quant", "util.sh"}) {
    Fixture whole(type), split(type);
    if (!whole.dsp || !split.dsp) return;
    for (int b = 0; b < 160; ++b) {
      varyingInputs(whole, b);
      varyingInputs(split, b);
      whole.begin(b);
      split.begin(b);
      whole.render(false);
      split.render(true);
      if (!same(whole, split, b)) return;
    }
  }
}

TEST(modulation_spans_synced_lfo_uses_span_beat_position) {
  Fixture whole("mod.lfo"), split("mod.lfo");
  if (!whole.dsp || !split.dsp) return;
  whole.set("sync", 1);
  split.set("sync", 1);
  for (int b = 0; b < 100; ++b) {
    whole.begin(b);
    split.begin(b);
    whole.render(false);
    split.render(true);
    if (!same(whole, split, b)) return;
  }
}

TEST(modulation_spans_wander_advances_once_per_original_block) {
  Fixture whole("mod.wander"), split("mod.wander"), legacy("mod.wander");
  if (!whole.dsp || !split.dsp || !legacy.dsp) return;
  float peak = 0;
  for (int b = 0; b < 160; ++b) {
    for (Fixture* f : {&whole, &split, &legacy}) {
      f->set("depth", b % 3 == 0 ? 0.3f : 0.8f);
      f->begin(b);
    }
    whole.render(false);
    split.render(true);
    legacy.span(0, kBlock, kBlock, false);
    if (!same(whole, split, b) || !same(whole, legacy, b)) return;
    for (float v : whole.output[0]) peak = std::max(peak, std::fabs(v));
  }
  CHECK(peak > 0.001f);
}

TEST(modulation_spans_gain_ramps_use_original_block_duration) {
  for (const char* type : {"util.vca", "util.mix"}) {
    Fixture whole(type), split(type);
    if (!whole.dsp || !split.dsp) return;
    const bool vca = whole.def->type == "util.vca";
    for (int b = 0; b < 4; ++b) {
      const float target = b == 0 ? 1.f : (b == 1 ? 0.f : 0.5f);
      for (Fixture* f : {&whole, &split}) {
        std::fill(f->input[0], f->input[0] + kBlock, 1.f);
        if (vca) std::fill(f->input[1], f->input[1] + kBlock, 1.f);
        f->set(vca ? "level" : "master", target);
        f->begin(b);
      }
      whole.render(false);
      split.render(true);
      if (!same(whole, split, b)) return;
      const float previous = b == 1 ? 1.f : (b == 2 ? 0.f : target);
      for (int n = 0; n < kBlock; ++n) {
        const float expected = previous + (target - previous) * float(n + 1) / float(kBlock);
        CHECK(std::fabs(split.output[0][n] - expected) < kTolerance);
      }
    }
  }
}

TEST(modulation_spans_motion_preserves_record_and_playback_cadence) {
  Fixture whole("seq.motion"), split("seq.motion");
  if (!whole.dsp || !split.dsp) return;
  whole.set("interval", 5);
  split.set("interval", 5);
  float peak = 0;
  for (int b = 0; b < 112; ++b) {
    for (Fixture* f : {&whole, &split}) {
      f->set("rec", b < 56 ? 1.f : 0.f);
      varyingInputs(*f, b);
      f->begin(b);
    }
    whole.render(false);
    split.render(true);
    if (!same(whole, split, b)) return;
    // 5 ms quantises to seven original 32-sample blocks, as before span processing.
    CHECK(split.dsp->readout(1) == float(std::min(b + 1, 56) / 7));
    CHECK(split.dsp->readout(0) == (b < 56 ? 1.f : 2.f));
    CHECK(whole.dsp->readout(1) == split.dsp->readout(1));
    for (float v : split.output[0]) peak = std::max(peak, std::fabs(v));
  }
  CHECK(peak > 0.01f);
}

TEST(modulation_spans_motion_record_edges_are_not_deferred_to_next_block) {
  Fixture f("seq.motion");
  if (!f.dsp) return;
  f.set("interval", 5);
  f.set("rec", 1);
  for (int b = 0; b < 7; ++b) {
    f.begin(b);
    f.render(true);
  }
  CHECK(f.dsp->readout(1) == 1.f);
  f.begin(7);
  f.span(0, 1);
  f.set("rec", 0);
  f.span(1, 7);
  CHECK(f.dsp->readout(0) == 2.f);
  CHECK(f.dsp->readout(1) == 1.f);
  f.set("rec", 1);
  f.span(8, 24);
  CHECK(f.dsp->readout(0) == 1.f);
  CHECK(f.dsp->readout(1) == 0.f);
}

TEST(modulation_spans_sequencer_trigger_is_eight_samples_not_first_span) {
  TransportScope transport;
  Fixture whole("seq.gates"), split("seq.gates");
  if (!whole.dsp || !split.dsp) return;
  for (Fixture* f : {&whole, &split}) {
    f->set("custom", 1);
    f->set("mask", 65535);
    f->set("div", float(rpdspx86::transport::Division::Sixteenth));
  }
  for (int b = 0; b < 12; ++b) {
    // Two original blocks per step: only the first may trigger.
    rpdspx86::transport::publish(uint32_t(b / 2 * 24), uint32_t(b * 667));
    whole.begin(b);
    split.begin(b);
    whole.render(false);
    split.render(true);
    if (!same(whole, split, b)) return;
    for (int n = 0; n < kBlock; ++n) CHECK(split.output[3][n] == (b % 2 == 0 && n < 8 ? 1.f : 0.f));
  }
  // Preserve the old short-block truncation, rather than carrying a trigger into the next block.
  rpdspx86::transport::publish(144, 9000);
  whole.begin(12);
  split.begin(12);
  whole.span(0, 4, 4);
  split.span(0, 1, 4);
  split.span(1, 3, 4);
  CHECK(same(whole, split, 12, 4));
  whole.begin(13);
  split.begin(13);
  whole.render(false);
  split.render(true);
  CHECK(same(whole, split, 13));
  for (float v : split.output[3]) CHECK(v == 0.f);
}

TEST(modulation_spans_sequencer_pattern_cv_uses_full_input) {
  TransportScope transport;
  Fixture whole("seq.gates"), split("seq.gates");
  if (!whole.dsp || !split.dsp) return;
  for (int b = 0; b < 32; ++b) {
    rpdspx86::transport::publish(uint32_t(b * 24), uint32_t(b * 667));
    for (Fixture* f : {&whole, &split}) {
      std::fill(f->input[0], f->input[0] + kBlock, 1.f);
      f->input[0][0] = 0.f;
      f->begin(b);
    }
    whole.render(false);
    split.render(true);
    if (!same(whole, split, b)) return;
  }
}

TEST(modulation_spans_envelopes_keep_attack_release_and_retrigger_state) {
  for (const char* type : {"env.adsr", "env.analog", "env.rc", "env.loopad"}) {
    Fixture whole(type), split(type);
    if (!whole.dsp || !split.dsp) return;
    for (Fixture* f : {&whole, &split}) {
      f->set("a", 0.001f);
      f->set("d", 0.005f);
      f->set("velAmt", 0.8f);
      if (f->def->paramIndex("r") >= 0) f->set("r", 0.005f);
    }
    float peak = 0;
    for (int b = 0; b < 120; ++b) {
      for (Fixture* f : {&whole, &split}) {
        for (int n = 0; n < kBlock; ++n) {
          const int sample = b * kBlock + n;
          // Edges at span boundaries, inside spans, and a one-sample low during attack.
          const bool high = (sample >= 1 && sample < 24) || (sample >= 25 && sample < 328) ||
                            (sample >= 391 && sample < 808);
          f->input[0][n] = high ? 1.f : 0.f;
          f->input[1][n] = sample < 391 ? 0.9f : 0.3f;
        }
        f->begin(b);
      }
      whole.render(false);
      split.render(true);
      if (!same(whole, split, b)) return;
      for (float v : split.output[0]) peak = std::max(peak, std::fabs(v));
    }
    CHECK(peak > 0.1f);
  }
}

TEST(modulation_spans_adsr_slope_cv_changes_shape_without_changing_timing) {
  for (float slope : {-1.f, 0.f, 1.f}) {
    Fixture whole("env.adsr"), split("env.adsr");
    if (!whole.dsp || !split.dsp) return;
    const int cv = whole.def->inputIndex("slope");
    CHECK(cv >= 0 && cv < whole.def->dspInputCount());
    if (cv < 0 || cv >= whole.def->dspInputCount()) return;
    CHECK(whole.def->inputs[size_t(cv)].kind == PortKind::Cv);
    for (Fixture* f : {&whole, &split}) {
      if (slope != 0.f) f->set("slope", slope * 0.25f);
      f->set("a", 0.001f);
      f->set("d", 0.001f);
      f->set("s", 0.4f);
      f->set("r", 0.001f);
    }
    constexpr int kStage = 48;
    constexpr int kGate = 112;
    const double bend = -5.0 * slope;
    const float mid = slope == 0.f ? 0.5f : float(std::expm1(bend * 0.5) / std::expm1(bend));
    for (int b = 0; b < (kGate + kStage) / kBlock; ++b) {
      for (Fixture* f : {&whole, &split}) {
        for (int n = 0; n < kBlock; ++n) {
          f->input[0][n] = b * kBlock + n < kGate ? 1.f : 0.f;
          f->input[cv][n] = slope * (n % 2 ? 1.f : 0.5f);
        }
        f->begin(b);
      }
      whole.render(false);
      split.render(true);
      if (!same(whole, split, b)) return;
      for (int n = 0; n < kBlock; ++n) {
        const int sample = b * kBlock + n;
        float expected;
        if (sample == kStage / 2 - 1) expected = mid;
        else if (sample == kStage - 1) expected = 1.f;
        else if (sample == kStage + kStage / 2 - 1) expected = 1.f - 0.6f * mid;
        else if (sample >= 2 * kStage - 1 && sample < kGate) expected = 0.4f;
        else if (sample == kGate + kStage / 2 - 1) expected = 0.4f * (1.f - mid);
        else if (sample == kGate + kStage - 1) expected = 0.f;
        else continue;
        CHECK(std::fabs(split.output[0][n] - expected) < kTolerance);
        CHECK(std::fabs(split.output[1][n] - (1.f - expected)) < kTolerance);
      }
    }
  }
}

TEST(modulation_spans_adsr_velocity_stays_continuous_through_release_and_retrigger) {
  for (float velocity : {0.f, 0.75f}) {
    Fixture f("env.adsr");
    if (!f.dsp) return;
    f.set("a", 0.001f);
    f.set("s", 1.f);
    f.set("r", 0.004f);
    f.set("velAmt", 1.f);
    std::fill_n(f.input[0], kBlock, 1.f);
    std::fill_n(f.input[1], kBlock, velocity);
    for (int b = 0; b < 2; ++b) {
      f.begin(b);
      f.render(false);
    }
    CHECK(f.output[0][kBlock - 1] == velocity);

    f.input[0][0] = 0.f;
    std::fill_n(f.input[1], kBlock, 1.f);
    f.begin(2);
    f.render(true);
    CHECK(std::fabs(f.output[0][0] - velocity * (191.f / 192.f)) < kTolerance);
    CHECK(std::fabs(f.output[0][1] - f.output[0][0]) < 0.02f);
  }
}
