#pragma once
// Stand-in for MIDI2Sound's QueryPerformanceCounter clock, so its MIDI-CI
// agent builds off Windows for this interop test.
#include <chrono>
#include <cstdint>
namespace m2s {
inline uint64_t nowMicros() {
  static const auto t0 = std::chrono::steady_clock::now();
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
}
}  // namespace m2s
