#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>

namespace alembic {

struct StereoPeaks {
  float left = 0.f, right = 0.f;
};

// Accumulate samples on the audio thread and publish a window for the UI.
class StereoPeakMeter {
 public:
  void process(float left, float right) {
    pending_.left = std::max(pending_.left, std::fabs(left));
    pending_.right = std::max(pending_.right, std::fabs(right));
  }

  void publish() {
    left_.store(pending_.left, std::memory_order_relaxed);
    right_.store(pending_.right, std::memory_order_relaxed);
    pending_ = {};
  }

  void reset() {
    pending_ = {};
    publish();
  }

  StereoPeaks peaks() const {
    return {left_.load(std::memory_order_relaxed), right_.load(std::memory_order_relaxed)};
  }

 private:
  StereoPeaks pending_;
  std::atomic<float> left_{0.f}, right_{0.f};
};

}  // namespace alembic
