// Every registered module: valid spec, builds, runs at voice and global rate,
// stays finite under random input and every parameter extreme.
#include <cmath>
#include <set>

#include "core/module.h"
#include "test_main.h"

using namespace alembic;

namespace {
struct Rng {
  uint32_t s = 12345;
  float next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return float(s) / 4294967296.f * 2.f - 1.f;
  }
};

// Runs `blocks` blocks with the given parameter values; returns the max |output|,
// or -1 if anything was not finite.
float runModule(const ModuleDef& d, const std::vector<float>& params, int blocks, bool voice, Rng& rng,
                bool randomIn, float sr = 48000) {
  auto dsp = d.make();
  dsp->prepare(sr);
  dsp->reset();
  float inBuf[kMaxPorts][kBlock];
  float outBuf[kMaxPorts][kBlock];
  float pitch[kBlock], press[kBlock], timbre[kBlock];
  LaneInfo lane;
  lane.gate = true;
  lane.triggered = true;
  lane.velocity = 0.8f;
  lane.pitchBlock = pitch;
  lane.pressureBlock = press;
  lane.timbreBlock = timbre;
  GlobalInfo g;
  g.sampleRate = sr;
  g.running = true;
  ProcessArgs a;
  a.sampleRate = sr;
  a.frames = kBlock;
  a.p = params.data();
  a.lane = voice ? &lane : nullptr;
  a.global = &g;
  float peak = 0;
  const int nativeInputs = d.dspInputCount();
  for (int b = 0; b < blocks; ++b) {
    lane.gate = (b % 200) < 150;
    lane.triggered = (b % 200) == 0;
    for (int n = 0; n < kBlock; ++n) {
      pitch[n] = 0.25f;
      press[n] = 0.5f;
      timbre[n] = 0.5f;
    }
    for (int k = 0; k < kMaxPorts; ++k) {
      const bool has = k < nativeInputs;
      // Without random inputs the module is fed as if cabled from Note In.
      a.connected[k] = has && (randomIn || (voice && d.inputs[size_t(k)].normal != Normal::Zero &&
                                            d.inputs[size_t(k)].normal != Normal::One));
      for (int n = 0; n < kBlock; ++n) {
        float v = 0;
        if (has) {
          const auto& ps = d.inputs[size_t(k)];
          if (randomIn) {
            v = ps.kind == PortKind::Gate ? ((b / 20) % 2 ? 1.f : 0.f) : (ps.kind == PortKind::Pitch ? 0.1f : rng.next() * 0.5f);
          } else if (voice) {
            switch (ps.normal) {
              case Normal::Pitch: v = 0.25f; break;
              case Normal::Gate: v = lane.gate ? 1.f : 0.f; break;
              case Normal::Velocity: v = 0.8f; break;
              case Normal::One: v = 1.f; break;
              default: v = 0;
            }
          }
        }
        inBuf[k][n] = v;
        outBuf[k][n] = 0;
      }
      a.in[k] = inBuf[k];
      a.out[k] = outBuf[k];
    }
    g.blockIndex = uint64_t(b);
    g.beatPosition = b * kBlock / sr * 2.0;
    dsp->process(a);
    for (int k = 0; k < int(d.outputs.size()); ++k)
      for (int n = 0; n < kBlock; ++n) {
        const float v = outBuf[k][n];
        if (!std::isfinite(v)) return -1;
        peak = std::max(peak, std::fabs(v));
      }
  }
  for (int i = 0; i < d.readouts; ++i)
    if (!std::isfinite(dsp->readout(i))) return -1;
  return peak;
}
}  // namespace

TEST(registry_specs_are_valid) {
  const auto& r = moduleRegistry();
  CHECK(r.size() >= 60);
  std::set<std::string> types;
  for (const auto& d : r) {
    const int nativeInputs = d.dspInputCount();
    CHECK_MSG(types.insert(d.type).second, "duplicate type %s", d.type.c_str());
    CHECK_MSG(nativeInputs <= kMaxPorts, "%s DSP inputs", d.type.c_str());
    CHECK_MSG(d.outputs.size() <= size_t(kMaxPorts), "%s outputs", d.type.c_str());
    CHECK_MSG(d.params.size() <= size_t(kMaxParams), "%s params", d.type.c_str());
    CHECK_MSG(!d.outputs.empty(), "%s has no outputs", d.type.c_str());
    CHECK_MSG(bool(d.make), "%s has no factory", d.type.c_str());
    CHECK_MSG(!d.wraps.empty(), "%s wraps nothing", d.type.c_str());
    std::set<std::string> keys;
    for (const auto& p : d.params) {
      CHECK_MSG(keys.insert(p.key).second, "%s duplicate param %s", d.type.c_str(), p.key.c_str());
      CHECK_MSG(p.def >= std::min(p.min, p.max) && p.def <= std::max(p.min, p.max), "%s.%s default out of range",
                d.type.c_str(), p.key.c_str());
      if (p.curve == Curve::Exp) CHECK_MSG(p.min > 0, "%s.%s exp min", d.type.c_str(), p.key.c_str());
      if (p.curve == Curve::Enum) CHECK_MSG(!p.labels.empty(), "%s.%s labels", d.type.c_str(), p.key.c_str());
      // Norm round-trip.
      const float back = p.fromNorm(p.toNorm(p.def));
      CHECK_MSG(std::fabs(back - p.def) <= 1e-3f * std::max(1.f, std::fabs(p.def)), "%s.%s round trip %f -> %f",
                d.type.c_str(), p.key.c_str(), p.def, back);
    }
    std::set<std::string> in, out;
    for (const auto& p : d.inputs) CHECK_MSG(in.insert(p.key).second, "%s dup input %s", d.type.c_str(), p.key.c_str());
    for (const auto& p : d.outputs) CHECK_MSG(out.insert(p.key).second, "%s dup output %s", d.type.c_str(), p.key.c_str());
    for (int i = 0; i < nativeInputs; ++i)
      CHECK_MSG(d.inputs[size_t(i)].paramIndex < 0, "%s DSP input %d is a parameter", d.type.c_str(), i);
    int nextInput = nativeInputs;
    for (size_t i = 0; i < d.params.size(); ++i) {
      const std::string key = "param:" + d.params[i].key;
      const int input = d.inputIndex(key);
      const int expected = d.params[i].modulatable ? nextInput++ : -1;
      CHECK_MSG(input == expected, "%s unexpected parameter input %s", d.type.c_str(), key.c_str());
      if (input >= 0) {
        const auto& port = d.inputs[size_t(input)];
        CHECK_MSG(port.kind == PortKind::Cv && port.normal == Normal::Zero && port.paramIndex == int(i),
                  "%s invalid parameter input %s", d.type.c_str(), key.c_str());
      }
    }
    CHECK_MSG(d.inputs.size() == size_t(nextInput), "%s input count", d.type.c_str());
  }
  CHECK(findModule("io.out") != nullptr);
  CHECK(findModule("io.note") != nullptr);
  CHECK(findModule("nope") == nullptr);
}

TEST(every_module_runs_finite_with_defaults) {
  Rng rng;
  for (const auto& d : moduleRegistry()) {
    std::vector<float> p(kMaxParams, 0.f);
    for (size_t i = 0; i < d.params.size(); ++i) p[i] = d.params[i].def;
    const bool voiceOk = d.rate == Rate::Voice || d.rateSelectable;
    const bool globalOk = d.rate == Rate::Global || d.rateSelectable;
    if (voiceOk) {
      CHECK_MSG(runModule(d, p, 600, true, rng, false) >= 0, "%s voice/normals", d.type.c_str());
      CHECK_MSG(runModule(d, p, 600, true, rng, true) >= 0, "%s voice/random", d.type.c_str());
    }
    if (globalOk) CHECK_MSG(runModule(d, p, 600, false, rng, true) >= 0, "%s global/random", d.type.c_str());
  }
}

TEST(every_module_survives_parameter_extremes) {
  Rng rng;
  for (const auto& d : moduleRegistry()) {
    for (int corner = 0; corner < 3; ++corner) {
      std::vector<float> p(kMaxParams, 0.f);
      for (size_t i = 0; i < d.params.size(); ++i) {
        const auto& s = d.params[i];
        p[i] = corner == 0 ? s.min : corner == 1 ? s.max : s.fromNorm(0.5f + 0.5f * rng.next());
      }
      const bool voice = d.rate == Rate::Voice;
      for (float sr : {44100.f, 96000.f}) {
        const float peak = runModule(d, p, 400, voice, rng, true, sr);
        CHECK_MSG(peak >= 0, "%s corner %d sr %.0f not finite", d.type.c_str(), corner, sr);
        CHECK_MSG(peak < 1e4f, "%s corner %d sr %.0f peak %g", d.type.c_str(), corner, sr, peak);
      }
    }
  }
}

// filt.moog's Level is a plain gain after the filter: twice the level, twice the
// output, from the first block (the knob is primed, not ramped, at the start).
TEST(moog_level_scales_the_output) {
  const ModuleDef* d = nullptr;
  for (const auto& m : moduleRegistry())
    if (m.type == "filt.moog") d = &m;
  CHECK(d != nullptr);
  if (!d) return;
  int level = -1;
  std::vector<float> p(kMaxParams, 0.f);
  for (size_t i = 0; i < d->params.size(); ++i) {
    p[i] = d->params[i].def;
    if (d->params[i].key == "level") level = int(i);
  }
  CHECK(level >= 0);
  if (level < 0) return;
  CHECK(p[size_t(level)] == 1.f);
  Rng r1, r2;
  const float unity = runModule(*d, p, 60, true, r1, true);
  p[size_t(level)] = 2.f;
  const float doubled = runModule(*d, p, 60, true, r2, true);
  CHECK_MSG(unity > 0.01f, "silent filter (peak %g)", unity);
  CHECK_MSG(std::fabs(doubled - 2.f * unity) <= 1e-5f * unity, "level 2 peak %g vs level 1 peak %g", doubled, unity);
}

TEST(ring_oversampling_reduces_foldback_in_both_modes) {
  const auto* d = findModule("shape.ring");
  CHECK(d != nullptr);
  if (!d) return;
  const int modeParam = d->paramIndex("mode"), qualityParam = d->paramIndex("quality");
  CHECK(modeParam >= 0 && qualityParam >= 0);
  if (modeParam < 0 || qualityParam < 0) return;
  const auto& modeSpec = d->params[size_t(modeParam)];
  const auto& qualitySpec = d->params[size_t(qualityParam)];
  CHECK((modeSpec.labels == std::vector<std::string>{"Diode", "Multiply"}));
  CHECK((qualitySpec.labels == std::vector<std::string>{"1x", "2x", "4x", "8x"}));
  CHECK(!modeSpec.modulatable && !qualitySpec.modulatable);
  CHECK(modeSpec.def == 0.f && qualitySpec.def == 0.f);

  auto ring = d->make();
  ring->prepare(48000);
  float params[kMaxParams]{};
  for (size_t i = 0; i < d->params.size(); ++i) params[i] = d->params[i].def;
  float x[kBlock], carrier[kBlock], bias[kBlock]{}, out[kBlock];
  ProcessArgs a;
  a.p = params;
  a.in[0] = x;
  a.in[1] = carrier;
  a.in[2] = bias;
  a.out[0] = out;
  constexpr double tau = 6.283185307179586;
  constexpr double roundTripDelay[] = {0, 41, 46.5, 48.75};
  for (int mode = 0; mode < 2; ++mode) {
    params[modeParam] = float(mode);
    double baseAlias = 0;
    for (int quality = 0; quality < 4; ++quality) {
      params[qualityParam] = float(quality);
      double aliasCos = 0, aliasSin = 0, wanted = 0;
      for (int start = 0; start < 96 * kBlock; start += kBlock) {
        for (int i = 0; i < kBlock; ++i) {
          const double t = (start + i) * tau / a.sampleRate;
          x[i] = float(std::sin(10000 * t));
          carrier[i] = float(std::sin(20000 * t));
        }
        ring->process(a);
        if (start < 6 * kBlock) continue;  // discard filter startup
        for (int i = 0; i < kBlock; ++i) {
          const double t = (start + i) * tau / a.sampleRate;
          const double delayed = (start + i - roundTripDelay[quality]) * tau / a.sampleRate;
          aliasCos += out[i] * std::cos(18000 * t);
          aliasSin += out[i] * std::sin(18000 * t);
          wanted += out[i] * std::cos(10000 * delayed);
        }
      }
      const double norm = 2.0 / (90 * kBlock);
      const double alias = norm * std::hypot(aliasCos, aliasSin);
      if (quality == 0) {
        baseAlias = alias;
        CHECK_MSG(baseAlias > 0.1, "mode %d: expected 18 kHz foldback, got %g", mode, baseAlias);
      } else {
        CHECK_MSG(alias < baseAlias * 0.1, "mode %d, %dx: 18 kHz %g vs 1x %g", mode, 1 << quality, alias, baseAlias);
      }
      if (mode == 1) {
        CHECK_MSG(std::fabs(norm * wanted - 0.5) < 0.002, "%dx: 10 kHz amplitude/phase mismatch", 1 << quality);
      }
    }
  }
}

TEST(ring_oversampled_bias_cv_stays_aligned) {
  const auto* d = findModule("shape.ring");
  CHECK(d != nullptr);
  if (!d) return;
  auto ring = d->make();
  ring->prepare(48000);
  float x[kBlock], carrier[kBlock], bias[kBlock], out[kBlock];
  float params[] = {0.3f, 1.f, 0.f, 3.f};  // Diode, 8x
  ProcessArgs a;
  a.p = params;
  a.in[0] = x;
  a.in[1] = carrier;
  a.in[2] = bias;
  a.out[0] = out;
  constexpr double omega = 6.283185307179586 * 4000 / 48000;
  double maxError = 0;
  for (int start = 0; start < 500; start += a.frames) {
    a.frames = (start % 2 == 0) ? 13 : 19;
    for (int i = 0; i < a.frames; ++i) {
      x[i] = 0.25f;
      carrier[i] = 0.65f;
      bias[i] = float(0.2 * std::sin(omega * (start + i)));
    }
    ring->process(a);
    if (start < 160) continue;
    for (int i = 0; i < a.frames; ++i) {
      // Both diode branches conduct here: y = 4*x*(carrier - (0.2 - 0.15*bias)).
      const double expected = 0.495 + 0.03 * std::sin(omega * (start + i - 48.75));
      maxError = std::max(maxError, std::fabs(out[i] - expected));
    }
  }
  CHECK_MSG(maxError < 0.0002, "misaligned bias CV: max error %g", maxError);
}

TEST(sound_sources_make_sound_when_cabled_to_note_in) {
  Rng rng;
  int checked = 0;
  for (const auto& d : moduleRegistry()) {
    if (d.category != "Sources" && d.category != "Physical") continue;
    if (d.rate != Rate::Voice) continue;
    if (d.type == "phys.gtrfb") continue;  // a processor: blooms from its input, not the gate
    std::vector<float> p(kMaxParams, 0.f);
    for (size_t i = 0; i < d.params.size(); ++i) p[i] = d.params[i].def;
    const float peak = runModule(d, p, 400, true, rng, false);
    // Resonators need an exciter on "in"; they still strike on the gate.
    CHECK_MSG(peak > 0.01f, "%s silent when cabled to Note In (peak %g)", d.type.c_str(), peak);
    ++checked;
  }
  CHECK(checked >= 15);
}
