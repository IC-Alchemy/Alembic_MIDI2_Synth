#include "core/module.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace alembic {

namespace mods {
void registerSources(std::vector<ModuleDef>& r);
void registerPhysical(std::vector<ModuleDef>& r);
void registerFilters(std::vector<ModuleDef>& r);
void registerModulation(std::vector<ModuleDef>& r);
void registerEffects(std::vector<ModuleDef>& r);
}  // namespace mods

float ParamSpec::clampValue(float v) const {
  if (!std::isfinite(v)) v = def;
  v = std::clamp(v, std::min(min, max), std::max(min, max));
  if (curve == Curve::Int || curve == Curve::Enum) v = std::round(v);
  if (curve == Curve::Toggle) v = v > 0.5f ? 1.f : 0.f;
  return v;
}

float ParamSpec::toNorm(float v) const {
  v = clampValue(v);
  if (max == min) return 0;
  if (curve == Curve::Exp && min > 0 && max > 0) return std::log(v / min) / std::log(max / min);
  return (v - min) / (max - min);
}

float ParamSpec::fromNorm(float n) const {
  if (!std::isfinite(n)) n = 0;
  n = std::clamp(n, 0.f, 1.f);
  float v;
  if (curve == Curve::Exp && min > 0 && max > 0)
    v = min * std::pow(max / min, n);
  else
    v = min + n * (max - min);
  return clampValue(v);
}

std::string ParamSpec::format(float v) const {
  v = clampValue(v);
  char buf[64];
  switch (curve) {
    case Curve::Enum: {
      const int i = int(v);
      if (i >= 0 && i < int(labels.size())) return labels[size_t(i)];
      std::snprintf(buf, sizeof buf, "%d", i);
      return buf;
    }
    case Curve::Toggle:
      return v > 0.5f ? "On" : "Off";
    case Curve::Int:
      std::snprintf(buf, sizeof buf, "%d", int(v));
      break;
    default: {
      const float a = std::fabs(v);
      if (unit == "Hz" && a >= 1000.f)
        std::snprintf(buf, sizeof buf, "%.2f k", v / 1000.f);
      else if (a >= 100.f)
        std::snprintf(buf, sizeof buf, "%.0f", v);
      else if (a >= 10.f)
        std::snprintf(buf, sizeof buf, "%.1f", v);
      else
        std::snprintf(buf, sizeof buf, "%.2f", v);
    }
  }
  std::string s = buf;
  if (!unit.empty()) s += (unit == "Hz" && std::fabs(v) >= 1000.f) ? "Hz" : " " + unit;
  return s;
}

namespace {
int indexOf(const std::vector<PortSpec>& v, const std::string& key) {
  for (size_t i = 0; i < v.size(); ++i)
    if (v[i].key == key) return int(i);
  return -1;
}
}  // namespace

int ModuleDef::inputIndex(const std::string& key) const { return indexOf(inputs, key); }
int ModuleDef::dspInputCount() const {
  const auto firstParam = std::find_if(inputs.begin(), inputs.end(), [](const PortSpec& port) {
    return port.paramIndex >= 0;
  });
  return int(firstParam - inputs.begin());
}
int ModuleDef::outputIndex(const std::string& key) const { return indexOf(outputs, key); }
int ModuleDef::paramIndex(const std::string& key) const {
  for (size_t i = 0; i < params.size(); ++i)
    if (params[i].key == key) return int(i);
  return -1;
}

std::string paramPortKey(const std::string& key) { return "param:" + key; }

const std::vector<ModuleDef>& moduleRegistry() {
  static const std::vector<ModuleDef> registry = [] {
    std::vector<ModuleDef> r;
    mods::registerSources(r);
    mods::registerPhysical(r);
    mods::registerFilters(r);
    mods::registerModulation(r);
    mods::registerEffects(r);
    for (auto& d : r) {
      d.inputs.reserve(d.inputs.size() + d.params.size());
      for (size_t i = 0; i < d.params.size(); ++i) {
        const auto& p = d.params[i];
        if (!p.modulatable) continue;
        d.inputs.push_back({paramPortKey(p.key), p.name, PortKind::Cv, Normal::Zero, int(i)});
      }
    }
    return r;
  }();
  return registry;
}

const ModuleDef* findModule(const std::string& type) {
  for (const auto& d : moduleRegistry())
    if (d.type == type) return &d;
  return nullptr;
}

float voctToHz(float voct) { return kC4Hz * std::exp2(voct); }
float hzToVoct(float hz) { return hz > 0 ? std::log2(hz / kC4Hz) : -10.f; }

}  // namespace alembic
