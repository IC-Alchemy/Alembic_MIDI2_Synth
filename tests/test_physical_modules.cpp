#include <algorithm>
#include <cmath>
#include <vector>

#include "core/module.h"
#include "test_main.h"

using namespace alembic;

namespace {
struct PhysicalRig {
  const ModuleDef& def;
  std::unique_ptr<ModuleDsp> dsp;
  std::vector<float> params;
  float input[kMaxPorts][kBlock] = {};
  float output[kBlock] = {};
  ProcessArgs args;

  explicit PhysicalRig(const ModuleDef& d, float sampleRate = 48000.f)
      : def(d), dsp(d.make()), params(kMaxParams, 0.f) {
    for (size_t i = 0; i < d.params.size(); ++i) params[i] = d.params[i].def;
    args.sampleRate = sampleRate;
    args.p = params.data();
    for (int i = 0; i < kMaxPorts; ++i) args.in[i] = input[i];
    args.out[0] = output;
    std::fill_n(input[d.inputIndex("vel")], kBlock, 0.8f);
    dsp->prepare(sampleRate);
  }

  std::vector<float> render(const std::vector<float>& gates, int blockSize = kBlock) {
    std::vector<float> result(gates.size());
    const int gateIndex = def.inputIndex("gate");
    for (size_t offset = 0; offset < gates.size();) {
      args.frames = int(std::min(size_t(blockSize), gates.size() - offset));
      std::copy_n(gates.data() + offset, args.frames, input[gateIndex]);
      dsp->process(args);
      std::copy_n(output, args.frames, result.data() + offset);
      offset += size_t(args.frames);
    }
    return result;
  }

  void restart(bool prepare) {
    if (prepare) dsp->prepare(args.sampleRate);
    else dsp->reset();
  }
};

float peak(const std::vector<float>& samples) {
  float result = 0;
  for (float x : samples) {
    CHECK(std::isfinite(x));
    result = std::max(result, std::fabs(x));
  }
  return result;
}

float maxDifference(const std::vector<float>& a, const std::vector<float>& b) {
  CHECK(a.size() == b.size());
  float result = 0;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
    CHECK(std::isfinite(a[i]) && std::isfinite(b[i]));
    result = std::max(result, std::fabs(a[i] - b[i]));
  }
  return result;
}
}  // namespace

TEST(physical_reset_and_prepare_retrigger_held_gates) {
  for (const char* type : {"phys.ks", "phys.string", "phys.eks", "phys.braid", "phys.tension", "synth.voice"}) {
    const auto* d = findModule(type);
    CHECK(d != nullptr);
    if (!d) continue;
    for (bool prepare : {false, true}) {
      PhysicalRig rig(*d);
      const std::vector<float> held(1024, 1.f);
      CHECK_MSG(peak(rig.render(held)) > 1e-5f, "%s initial note", type);
      rig.restart(prepare);
      // No intervening low sample: stale edge state would swallow this note.
      CHECK_MSG(peak(rig.render(held)) > 1e-5f, "%s retrigger after %s", type, prepare ? "prepare" : "reset");
      rig.restart(prepare);
      CHECK_MSG(peak(rig.render(std::vector<float>(1024, 0.f))) == 0.f, "%s cleared voice", type);
    }
  }
}

TEST(physical_resonator_reset_and_prepare_clear_pending_strikes) {
  for (const char* type : {"phys.braid", "phys.tension"}) {
    const auto* d = findModule(type);
    CHECK(d != nullptr);
    if (!d) continue;
    for (bool prepare : {false, true}) {
      PhysicalRig rig(*d);
      rig.render({1.f});  // Two samples of the three-sample strike remain queued.
      rig.restart(prepare);
      CHECK_MSG(peak(rig.render(std::vector<float>(kBlock, 0.f))) == 0.f,
                "%s pending strike after %s", type, prepare ? "prepare" : "reset");

      rig.render({1.f});
      rig.restart(prepare);
      PhysicalRig fresh(*d);
      const std::vector<float> held(kBlock, 1.f);
      CHECK_MSG(maxDifference(rig.render(held), fresh.render(held)) < 1e-6f,
                "%s fresh strike after %s", type, prepare ? "prepare" : "reset");
    }
  }
}

TEST(physical_string_gate_release_is_block_partition_independent) {
  // Include short gates, multiple edges per block, boundary edges and retriggers
  // during release. Other CVs stay constant: only gate timing is under test.
  std::vector<float> gates(4096, 0.f);
  for (int n = 0; n < int(gates.size()); ++n)
    if (n < 13 || (n >= 21 && n < 32) || (n >= 63 && n < 269) || (n >= 701 && n < 725)) gates[size_t(n)] = 1.f;

  for (const char* type : {"phys.ks", "phys.string", "phys.eks"}) {
    const auto* d = findModule(type);
    CHECK(d != nullptr);
    if (!d) continue;
    for (float sr : {48000.f, 96000.f}) {
      for (float mute : {0.f, 0.6f, 1.f}) {
        PhysicalRig reference(*d, sr);
        reference.params[size_t(d->paramIndex("mute"))] = mute;
        const auto expected = reference.render(gates, 1);
        CHECK_MSG(peak(expected) > 1e-5f, "%s reference must sound", type);
        for (int blockSize : {7, kBlock}) {
          PhysicalRig rig(*d, sr);
          rig.params[size_t(d->paramIndex("mute"))] = mute;
          CHECK_MSG(maxDifference(rig.render(gates, blockSize), expected) < 1e-6f,
                    "%s sr %.0f mute %.1f block %d", type, sr, mute, blockSize);
        }
      }
    }
  }
}

TEST(physical_string_release_mute_preserves_held_audio_and_zero_mute) {
  constexpr int releaseSample = 269;
  const std::vector<float> held(2048, 1.f);
  auto released = held;
  std::fill(released.begin() + releaseSample, released.end(), 0.f);
  for (const char* type : {"phys.ks", "phys.string", "phys.eks"}) {
    const auto* d = findModule(type);
    CHECK(d != nullptr);
    if (!d) continue;
    for (float mute : {0.f, 1.f}) {
      PhysicalRig heldRig(*d), releasedRig(*d);
      heldRig.params[size_t(d->paramIndex("mute"))] = mute;
      releasedRig.params[size_t(d->paramIndex("mute"))] = mute;
      const auto heldAudio = heldRig.render(held);
      const auto releasedAudio = releasedRig.render(released);
      for (int n = 0; n < releaseSample; ++n)
        CHECK_MSG(heldAudio[size_t(n)] == releasedAudio[size_t(n)], "%s altered held sample %d", type, n);
      const float difference = maxDifference(heldAudio, releasedAudio);
      if (mute == 0.f) CHECK_MSG(difference < 1e-6f, "%s zero mute changed release", type);
      else CHECK_MSG(difference > 1e-5f, "%s release mute had no effect", type);
    }
  }
}

TEST(physical_resonator_output_gain_ramps_and_resets) {
  const std::vector<float> held(kBlock, 1.f);
  for (const char* type : {"phys.braid", "phys.tension"}) {
    const auto* d = findModule(type);
    CHECK(d != nullptr);
    if (!d) continue;
    const size_t level = size_t(d->paramIndex("level"));
    PhysicalRig reference(*d), ramped(*d);
    reference.params[level] = 1.f;
    ramped.params[level] = 1.f;
    reference.render(held);
    ramped.render(held);
    for (float target : {0.f, 1.f}) {
      const float start = 1.f - target;
      ramped.params[level] = target;
      const auto dry = reference.render(held);
      const auto actual = ramped.render(held);
      CHECK_MSG(peak(dry) > 1e-5f, "%s ramp reference must sound", type);
      for (int n = 0; n < kBlock; ++n) {
        const float gain = start + (target - start) * float(n + 1) / float(kBlock);
        CHECK_MSG(std::fabs(actual[size_t(n)] - dry[size_t(n)] * gain) < 1e-6f,
                  "%s target %.0f sample %d", type, target, n);
      }
    }
    for (bool prepare : {false, true}) {
      ramped.params[level] = 0.f;
      ramped.render(held);
      ramped.restart(prepare);
      ramped.params[level] = 1.f;
      PhysicalRig fresh(*d);
      fresh.params[level] = 1.f;
      CHECK_MSG(maxDifference(ramped.render(held), fresh.render(held)) < 1e-6f,
                "%s gain must start at target after %s", type, prepare ? "prepare" : "reset");
    }
  }
}
