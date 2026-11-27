#pragma once

#include <atomic>
#include <deque>
#include <memory>

#include "core/midi_clip.h"

namespace alembic {

class Engine;

// The control thread owns the clip and publishes immutable transport changes.
// The audio thread advances the playhead from the number of samples rendered.
class MidiClipPlayer {
 public:
  void load(std::shared_ptr<const MidiClip> clip);
  const MidiClip* clip() const { return clip_.get(); }
  void toggle();
  void stop();
  void seek(double seconds);
  double position() const;
  bool playing() const;
  void collectGarbage();

 private:
  friend class Engine;

  struct Request {
    uint64_t serial = 0;
    std::shared_ptr<const MidiClip> clip;
    double position = 0;
    bool play = false;
    size_t nextEvent = 0;
    std::vector<Ump> chase;
  };

  void publish(const std::shared_ptr<const MidiClip>& clip, double seconds, bool play);
  void processBlock(Engine& engine, int frames);

  std::shared_ptr<const MidiClip> clip_;
  std::deque<Request> requests_;
  std::atomic<const Request*> pending_{nullptr};
  std::atomic<uint64_t> adopted_{0};
  std::atomic<double> positionView_{0};
  std::atomic<bool> playingView_{false};

  // Audio-thread transport state.
  const Request* active_ = nullptr;
  size_t nextEvent_ = 0;
  double position_ = 0;
  double renderedSeconds_ = 0;
  bool playing_ = false;
  bool releaseAtEnd_ = false;
};

}  // namespace alembic
