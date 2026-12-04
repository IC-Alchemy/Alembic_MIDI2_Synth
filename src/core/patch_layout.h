#pragma once

#include <algorithm>
#include <cmath>

#include "core/module.h"
#include "core/patch_cable_route.h"  // how cables run between the sockets placed here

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

struct PatchJackOffset {
  float x = 0, y = 0;
};

// Where a socket sits relative to its card's top-left corner. Audio sockets sit on the
// left (in) and right (out) edges, one per row; every other kind sits along the top (in)
// and bottom (out) edges, centred. `extraHeight` grows the card (focus view) and moves
// the bottom sockets with it.
inline PatchJackOffset patchJackOffset(const ModuleDef& d, size_t index, bool input, float extraHeight = 0.f) {
  const auto& ports = input ? d.inputs : d.outputs;
  const bool audio = ports[index].kind == PortKind::Audio;
  const auto sameEdge = [audio](const PortSpec& port) { return (port.kind == PortKind::Audio) == audio; };
  const float slot = float(std::count_if(ports.begin(), ports.begin() + std::ptrdiff_t(index), sameEdge));
  const float width = patchCardWidth(d);
  if (audio) {
    const bool signalInputs = audioPortCount(d.inputs) < d.inputs.size();
    const float y = (signalInputs ? kPatchCardModBandHeight : 0.f) + kPatchCardHeaderHeight;
    return {input ? 0.f : width, y + (slot + 0.5f) * kPatchCardAudioRowHeight};
  }
  const float count = float(std::count_if(ports.begin(), ports.end(), sameEdge));
  return {width * 0.5f + (slot - (count - 1.f) * 0.5f) * kPatchCardPortPitch,
          input ? 0.f : patchCardHeight(d) + extraHeight};
}

// The way a cable leaves a socket: straight out of the card edge the socket sits on.
inline PatchPoint patchJackNormal(PortKind kind, bool input) {
  const float sign = input ? -1.f : 1.f;
  return kind == PortKind::Audio ? PatchPoint{sign, 0.f} : PatchPoint{0.f, sign};
}

}  // namespace alembic
