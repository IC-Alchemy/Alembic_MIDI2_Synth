#include "core/midi_recorder.h"

namespace alembic {

MidiRecorder::MidiRecorder(std::size_t maxEvents) : maxEvents_(maxEvents) {}

void MidiRecorder::start() { recording_.store(true, std::memory_order_release); }

std::shared_ptr<MidiClip> MidiRecorder::stop(uint64_t) {
  recording_.store(false, std::memory_order_release);
  return nullptr;
}

double MidiRecorder::elapsed(uint64_t) const { return 0; }

void MidiRecorder::capture(const Ump&, uint64_t) {}

void MidiRecorder::snapshot(MidiClip&, uint64_t) {}

}  // namespace alembic
