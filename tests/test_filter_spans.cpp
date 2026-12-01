// Direct registry tests: subdivisions must not change a logical block's CV windows.
#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>

#include "core/module.h"
#include "test_main.h"

using namespace alembic;

namespace {
using Buffers = std::array<std::array<float, kBlock>, kMaxPorts>;
constexpr float kTolerance = 1e-6f;

struct Fixture {
  const ModuleDef* def;
  std::unique_ptr<ModuleDsp> dsp;
  std::array<float, kMaxParams> params{};
  Buffers input{}, live{}, output{};
  LaneInfo lane;
  GlobalInfo global;
  float sampleRate;

  explicit Fixture(const char* type, float sr = 48000.f) : def(findModule(type)), sampleRate(sr) {
    CHECK_MSG(def != nullptr, "missing module %s", type);
    if (!def) return;
    dsp = def->make();
    for (size_t p = 0; p < def->params.size(); ++p) params[p] = def->params[p].def;
    lane.index = 3;
    global.sampleRate = sr;
    dsp->prepare(sr);
  }

  void set(const char* key, float value) {
    const int p = def->paramIndex(key);
    CHECK_MSG(p >= 0, "%s missing parameter %s", def->type.c_str(), key);
    if (p >= 0) params[size_t(p)] = value;
  }

  void fill(int block) {
    for (int p = 0; p < kMaxPorts; ++p)
      for (int n = 0; n < kBlock; ++n)
        input[size_t(p)][size_t(n)] = 0.23f * std::sin(float(block * kBlock + n) * (0.071f + p * 0.043f));
    if (def->category == "Sources") {
      for (int n = 0; n < kBlock; ++n) {
        input[0][size_t(n)] += 0.6f;
        input[3][size_t(n)] = (n >= 1 && n < 5) || (n >= 19 && n < 29) ? 1.f : 0.f;
      }
    }
    global.blockIndex = uint64_t(block);
    if (def->paramIndex("cutoff") >= 0) {
      set("cutoff", block % 2 ? 7000.f : 250.f);
      set("track", 0.7f);
    }
    if (def->type == "filt.biquad") set("q", block % 2 ? 9.f : 0.3f);
    if (def->paramIndex("fine") >= 0) set("fine", block % 2 ? 70.f : -30.f);
  }

  void begin() {
    live = input;
    for (auto& port : output) port.fill(std::numeric_limits<float>::quiet_NaN());
  }

  void span(int offset, int count, int total = kBlock, bool split = true, int aliasPort = -1) {
    ProcessArgs a;
    a.sampleRate = sampleRate;
    a.frames = count;
    a.blockFrames = split ? total : 0;
    a.blockOffset = offset;
    a.p = params.data();
    a.lane = &lane;
    a.global = &global;
    for (int p = 0; p < kMaxPorts; ++p) {
      a.in[p] = live[size_t(p)].data() + offset;
      a.blockIn[p] = split ? input[size_t(p)].data() : nullptr;
      a.out[p] = output[size_t(p)].data() + offset;
      a.connected[p] = p < def->dspInputCount();
    }
    if (aliasPort >= 0) a.out[0] = live[size_t(aliasPort)].data() + offset;
    dsp->process(a);
    if (aliasPort >= 0)
      std::copy_n(a.out[0], count, output[0].data() + offset);
  }

  void render(std::initializer_list<int> spans, int aliasPort = -1) {
    begin();
    int total = 0;
    for (int count : spans) total += count;
    int offset = 0;
    for (int count : spans) {
      span(offset, count, total, spans.size() > 1, aliasPort);
      offset += count;
    }
  }
};

void checkSame(const Fixture& actual, const Fixture& expected, int count = kBlock) {
  for (size_t p = 0; p < actual.def->outputs.size(); ++p) {
    for (int n = 0; n < count; ++n) {
      const float a = actual.output[p][size_t(n)], b = expected.output[p][size_t(n)];
      const bool ok = std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= kTolerance;
      CHECK_MSG(ok, "%s sr %.0f block %llu port %zu sample %d: %.9g != %.9g",
                actual.def->type.c_str(), actual.sampleRate,
                static_cast<unsigned long long>(actual.global.blockIndex), p, n, a, b);
      if (!ok) return;
    }
  }
}

void checkPartitions(const ModuleDef& def, float sr) {
  Fixture full(def.type.c_str(), sr), split(def.type.c_str(), sr), aliased(def.type.c_str(), sr);
  if (!full.dsp || !split.dsp || !aliased.dsp) return;
  for (int block = 0; block < 32; ++block) {
    full.fill(block);
    split.fill(block);
    aliased.fill(block);
    full.render({32});
    split.render({1, 7, 24});
    // Overwrite already-consumed CV (or source pitch) to exercise immutable blockIn.
    const int aliasPort = def.category == "Sources" ? 0 : 1;
    aliased.render({1, 2, 6, 10, 13}, aliasPort);
    checkSame(split, full);
    checkSame(aliased, full);
  }
  // A short logical block has a short final CV cell, not a padded eight-sample one.
  for (Fixture* f : {&full, &split, &aliased}) f->fill(32);
  full.render({29});
  split.render({1, 7, 21});
  aliased.render({3, 10, 1, 15});
  checkSame(split, full, 29);
  checkSame(aliased, full, 29);
}
}  // namespace

TEST(filter_spans_preserve_cv_windows_and_block_means) {
  for (const auto& def : moduleRegistry()) {
    if (def.category != "Filters" && def.category != "Shapers") continue;
    for (float sr : {44100.f, 48000.f, 96000.f}) checkPartitions(def, sr);
  }
}

TEST(filter_spans_sources_preserve_block_controls_and_sample_gates) {
  for (const auto& def : moduleRegistry()) {
    if (def.category != "Sources") continue;
    for (float sr : {44100.f, 48000.f, 96000.f}) checkPartitions(def, sr);
  }
}

TEST(filter_spans_biquad_slew_waits_for_original_control_tick) {
  Fixture edge("filt.biquad"), tick("filt.biquad");
  if (!edge.dsp || !tick.dsp) return;
  for (int block = 0; block < 16; ++block) {
    edge.fill(block);
    tick.fill(block);
    edge.begin();
    tick.begin();
    edge.span(0, 1);
    tick.span(0, 8);
    // Even a large gate-driven jump must not buy extra slew steps at 1 or 3.
    for (Fixture* f : {&edge, &tick}) {
      f->set("cutoff", block % 2 ? 20.f : 20000.f);
      f->set("q", block % 2 ? 0.1f : 20.f);
    }
    edge.span(1, 2);
    edge.span(3, 5);
    edge.span(8, 24);
    tick.span(8, 24);
    checkSame(edge, tick);
  }
}

TEST(filter_spans_parameter_edges_apply_inside_cv_cells) {
  for (const char* type : {"filt.ladder", "filt.svf", "filt.onepole", "filt.diode", "filt.vowel"}) {
    Fixture edge(type), granular(type), unchanged(type);
    if (!edge.dsp || !granular.dsp || !unchanged.dsp) continue;
    for (Fixture* f : {&edge, &granular, &unchanged}) {
      f->fill(0);
      f->begin();
      f->span(0, 1);
    }
    const char* param = edge.def->type == "filt.vowel" ? "vowel" : "cutoff";
    const float target = edge.def->type == "filt.vowel" ? 4.f : 6000.f;
    edge.set(param, target);
    granular.set(param, target);
    edge.span(1, 7);
    granular.span(1, 3);
    granular.span(4, 4);
    unchanged.span(1, 7);
    for (Fixture* f : {&edge, &granular, &unchanged}) f->span(8, 24);
    checkSame(edge, granular);
    float difference = 0;
    for (int n = 1; n < 8; ++n) difference += std::fabs(edge.output[0][size_t(n)] - unchanged.output[0][size_t(n)]);
    CHECK_MSG(difference > 1e-6f, "%s ignored the parameter edge inside a CV cell", type);
  }
}

TEST(filter_spans_hypersaw_uses_block_pitch_with_current_span_tuning) {
  Fixture edge("osc.hypersaw"), reference("osc.hypersaw");
  if (!edge.dsp || !reference.dsp) return;
  edge.fill(0);
  reference.fill(0);
  // Only the original sample-zero pitch and FM should matter to this oscillator.
  reference.input[0].fill(edge.input[0][0]);
  reference.input[1].fill(edge.input[1][0]);
  for (Fixture* f : {&edge, &reference}) {
    f->begin();
    f->span(0, 1);
  }
  edge.set("semi", 12.f);
  // Independently express the tuning change as a block-rate input pitch change.
  reference.input[0].fill(reference.input[0][0] + 1.f);
  reference.live[0] = reference.input[0];
  edge.span(1, 7);
  edge.span(8, 24);
  reference.span(1, 31);
  checkSame(edge, reference);
}

TEST(filter_spans_hypersaw_detects_interior_gate_and_does_not_retrigger_held_gate) {
  Fixture full("osc.hypersaw"), single("osc.hypersaw"), noGate("osc.hypersaw");
  if (!full.dsp || !single.dsp || !noGate.dsp) return;
  for (Fixture* f : {&full, &single, &noGate}) {
    f->input[3].fill(0.f);
    // Both edges are inside the [1,7,24] spans rather than at a span boundary.
    for (int n = 5; n < 12; ++n) f->input[3][size_t(n)] = 1.f;
    for (int n = 19; n < kBlock; ++n) f->input[3][size_t(n)] = 1.f;
  }
  noGate.input[3].fill(0.f);
  full.render({32});
  single.begin();
  for (int n = 0; n < kBlock; ++n) single.span(n, 1);
  noGate.render({32});
  checkSame(full, single);
  for (int n = 0; n < 5; ++n) CHECK(full.output[0][size_t(n)] == noGate.output[0][size_t(n)]);
  float difference = 0;
  for (int n = 5; n < kBlock; ++n) difference += std::fabs(full.output[0][size_t(n)] - noGate.output[0][size_t(n)]);
  CHECK(difference > 1e-4f);
  // A held gate in the next block must not consume another randomized phase spread.
  full.input[3].fill(1.f);
  single.input[3].fill(1.f);
  single.set("retrig", 0.f);
  full.render({1, 7, 24});
  single.render({32});
  checkSame(full, single);
}

TEST(filter_spans_hypersaw_clears_gate_on_reset_and_prepare) {
  for (bool prepare : {false, true}) {
    Fixture held("osc.hypersaw"), released("osc.hypersaw");
    if (!held.dsp || !released.dsp) continue;
    // Identical triggers/random state, but different final gate-detector state.
    held.input[3].fill(1.f);
    released.input[3].fill(1.f);
    released.input[3][kBlock - 1] = 0.f;
    held.render({32});
    released.render({32});
    checkSame(held, released);
    for (Fixture* f : {&held, &released}) {
      if (prepare) f->dsp->prepare(f->sampleRate);
      else f->dsp->reset();
      f->input[3].fill(1.f);
      f->render({1, 7, 24});
    }
    checkSame(held, released);
  }
}
