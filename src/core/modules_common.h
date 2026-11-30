#pragma once
// Shared helpers for the module implementations (modules_*.cpp). Internal.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "core/module.h"
#include "rpdsp/algorithm.h"
#include "rpdsp/realtime.h"

namespace alembic::mods {

inline ParamSpec P(const char* key, const char* name, float min, float max, float def,
                   Curve curve = Curve::Linear, const char* unit = "") {
  ParamSpec p;
  p.key = key;
  p.name = name;
  p.min = min;
  p.max = max;
  p.def = def;
  p.curve = curve;
  p.unit = unit;
  return p;
}
inline ParamSpec PE(const char* key, const char* name, std::vector<std::string> labels, int def = 0) {
  ParamSpec p;
  p.key = key;
  p.name = name;
  p.min = 0;
  p.max = float(labels.size() - 1);
  p.def = float(def);
  p.curve = Curve::Enum;
  p.labels = std::move(labels);
  return p;
}
inline ParamSpec PT(const char* key, const char* name, bool def = false) {
  ParamSpec p;
  p.key = key;
  p.name = name;
  p.min = 0;
  p.max = 1;
  p.def = def ? 1.f : 0.f;
  p.curve = Curve::Toggle;
  return p;
}
inline ParamSpec PI(const char* key, const char* name, int min, int max, int def, const char* unit = "") {
  return P(key, name, float(min), float(max), float(def), Curve::Int, unit);
}

inline PortSpec In(const char* key, const char* name, PortKind kind = PortKind::Audio,
                   Normal normal = Normal::Zero) {
  return PortSpec{key, name, kind, normal};
}
inline PortSpec Out(const char* key, const char* name, PortKind kind = PortKind::Audio) {
  return PortSpec{key, name, kind, Normal::Zero};
}

// Common port shapes.
inline PortSpec PitchIn() { return In("pitch", "Pitch", PortKind::Pitch, Normal::Pitch); }
inline PortSpec GateIn() { return In("gate", "Gate", PortKind::Gate, Normal::Gate); }
inline PortSpec VelIn() { return In("vel", "Velocity", PortKind::Cv, Normal::Velocity); }

template <typename T>
ModuleDef def(const char* type, const char* name, const char* category, const char* wraps,
              const char* help, Rate rate, std::vector<PortSpec> inputs,
              std::vector<PortSpec> outputs, std::vector<ParamSpec> params) {
  ModuleDef d;
  d.type = type;
  d.name = name;
  d.category = category;
  d.wraps = wraps;
  d.help = help;
  d.rate = rate;
  d.inputs = std::move(inputs);
  d.outputs = std::move(outputs);
  d.params = std::move(params);
  d.make = [] { return std::unique_ptr<ModuleDsp>(new T()); };
  return d;
}

// Rising-edge detector for gate/trigger inputs (> 0.5 is high).
struct Edge {
  bool high = false;
  // Returns +1 on a rising edge, -1 on a falling edge, 0 otherwise.
  int step(float g) {
    const bool h = g > 0.5f;
    const int r = (h && !high) ? 1 : ((!h && high) ? -1 : 0);
    high = h;
    return r;
  }
};

// A gain that moves from last block's value to this block's across the block.
// Parameters (and mod routes into them) change once per 32-sample block, so a
// level, pan or mix jump would otherwise land as a step in the audio: a click.
// begin() gives the value at the block's first sample and the per-sample step;
// the step is 0 when nothing moved, so still blocks pay for one compare. The
// first block after reset() starts at the target (a voice that was silent has
// nothing to ramp from).
struct GainRamp {
  float cur = 0;
  bool primed = false;
  void reset() { primed = false; }
  // Returns the step; `start` is the gain for sample 0 (the ramp ends on the
  // target at the last sample).
  // Pin the gain without a ramp (a channel that is skipped while silent).
  void hold(float v) {
    cur = v;
    primed = true;
  }
  bool silentAt(float target) const { return primed && cur == 0.f && target == 0.f; }
  float begin(float target, int frames, float& start) {
    if (!primed) {
      cur = target;
      primed = true;
    }
    const float step = (target - cur) / float(frames);
    start = cur + step;
    cur = target;
    return step;
  }
};

// Velocity scale for an envelope (1 - amt + amt * velocity), eased over ~2 ms
// while the envelope is up. A note struck again on a voice that is still
// sounding (a repeated note, a stolen voice, a legato change) brings a new
// velocity mid-envelope; scaled straight away that is a step in level. From
// silence it snaps, so a fresh note's level is exact from its first sample.
struct EasedVelocity {
  float g = -1, k = 0.01f;
  void prepare(float sampleRate) { k = 1.f - std::exp(-1.f / (0.002f * sampleRate)); }
  void reset() { g = -1; }
  float next(float target, float envLevel) {
    if (g < 0 || envLevel <= 1e-4f) g = target;
    else g += (target - g) * k;
    return g;
  }
};

// Fast 2^x for pitch maths (accurate to ~1e-4 relative, plenty for oscillators
// driven per sample). Falls back to std::exp2 out of range.
inline float exp2Fast(float x) {
  if (x < -30.f || x > 30.f) return std::exp2(x);
  const float fi = std::floor(x);
  const float f = x - fi;
  // 5th order minimax for 2^f on [0,1)
  const float p = 1.0f + f * (0.693147181f + f * (0.240226507f + f * (0.0555041087f +
                  f * (0.00961812911f + f * 0.00133335581f))));
  return std::ldexp(p, int(fi));
}
inline float hzFromVoct(float voct) { return kC4Hz * exp2Fast(voct); }

inline float clampHz(float hz, float sr) { return std::clamp(hz, 0.0f, sr * 0.49f); }

inline float blockMean(const float* x, int n) {
  float s = 0;
  for (int i = 0; i < n; ++i) s += x[i];
  return n > 0 ? s / float(n) : 0.f;
}

// One-pole coefficient (0..1, bigger = faster) for a time constant in seconds.
inline float rateForSeconds(float seconds, float sr) {
  if (seconds <= 0.f) return 1.f;
  return 1.f - std::exp(-1.f / (seconds * sr));
}

// Lane seed, so polyphonic copies of a random source decorrelate.
inline uint32_t laneSeed(const ProcessArgs& a, uint32_t salt) {
  const uint32_t lane = a.lane ? uint32_t(a.lane->index + 1) : 0u;
  return 0x9E3779B9u * (lane + 1) ^ (salt * 0x85EBCA6Bu) ^ 0x2545F491u;
}

}  // namespace alembic::mods
