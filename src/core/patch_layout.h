#pragma once

#include <algorithm>

#include "core/module.h"

namespace alembic {

inline constexpr float kPatchCardPortPitch = 58.f;
inline constexpr float kPatchCardHeaderHeight = 30.f;
inline constexpr float kPatchCardAudioRowHeight = 20.f;
inline constexpr float kPatchCardModBandHeight = 44.f;

inline size_t audioPortCount(const std::vector<PortSpec>& ports) {
  return size_t(std::count_if(ports.begin(), ports.end(), [](const PortSpec& port) {
    return port.kind == PortKind::Audio;
  }));
}

inline float patchCardWidth(const ModuleDef& d) {
  const size_t modInputs = d.inputs.size() - audioPortCount(d.inputs);
  const size_t modOutputs = d.outputs.size() - audioPortCount(d.outputs);
  return std::max(240.f, 20.f + kPatchCardPortPitch * float(std::max(modInputs, modOutputs)));
}

inline float patchCardHeight(const ModuleDef& d) {
  const size_t audioInputs = audioPortCount(d.inputs), audioOutputs = audioPortCount(d.outputs);
  const size_t rows = std::max<size_t>(2, std::max(audioInputs, audioOutputs));
  return kPatchCardHeaderHeight + float(rows) * kPatchCardAudioRowHeight +
         (audioInputs < d.inputs.size() ? kPatchCardModBandHeight : 0.f) +
         (audioOutputs < d.outputs.size() ? kPatchCardModBandHeight : 0.f);
}

}  // namespace alembic
