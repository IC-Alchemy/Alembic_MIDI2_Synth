#pragma once
// WASAPI shared-mode, event-driven output on an MMCSS "Pro Audio" thread.
// Ported from MIDI2Sound's AudioOutput (same approach: IAudioClient3 at the
// engine's minimum period when it can, device objects created and released on
// MTA helper threads so any caller apartment works).

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace alembic::win {

struct AudioDevice {
  std::wstring id;  // "" = system default
  std::wstring name;
};

struct AudioStatus {
  bool running = false;
  std::wstring deviceName, format, error;
  float sampleRate = 0;
  int channels = 0;
  int bufferFrames = 0;
  int periodFrames = 0;
  uint64_t callbacks = 0, glitches = 0;
};

class AudioOut {
 public:
  // Audio thread: fill `frames` interleaved frames of `channels` floats.
  using RenderFn = std::function<void(float* interleaved, int frames, int channels)>;

  AudioOut();
  ~AudioOut();

  static std::vector<AudioDevice> devices();
  bool open(const std::wstring& id, std::wstring* error);  // "" = default
  bool start(RenderFn fn, std::wstring* error);
  void stop();
  void close();

  float sampleRate() const;
  int channels() const;
  int maxFrames() const;  // upper bound on frames per RenderFn call
  AudioStatus status() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace alembic::win
