#include "core/midi_clip_player.h"

#include <algorithm>
#include <array>
#include <map>
#include <utility>

#include "core/engine.h"

namespace alembic {
namespace {

bool isChannelVoice(const Ump& p) { return umpMt(p) == 2 || umpMt(p) == 4; }

bool isClipControl(int controller) {
  return controller == 7 || controller == 11 || controller == 64 || controller == 74;
}

Ump forClip(Ump packet) {
  packet.source = kSourceMidiClip;
  return packet;
}

// Restore channel settings first, then re-trigger held notes and their latest
// per-note expression. Pedal-held releases must follow the restored pedal state.
std::vector<Ump> chaseEvents(const MidiClip& clip, size_t end) {
  struct HeldNote {
    size_t onset;
    size_t release;
    size_t reset;
    size_t detach;
    std::map<int, size_t> expression;
  };
  struct ChannelState {
    std::map<int, HeldNote> held;
    std::map<int, size_t> controls;
    bool sustain = false;
  };
  std::array<ChannelState, 16 * 16> channels;
  const auto liftPedal = [end](ChannelState& channel) {
    channel.sustain = false;
    for (auto it = channel.held.begin(); it != channel.held.end();) {
      if (it->second.release != end) it = channel.held.erase(it);
      else ++it;
    }
  };
  for (size_t i = 0; i < end; ++i) {
    const Ump& p = clip.events[i].packet;
    if (!isChannelVoice(p)) continue;
    const bool midi2 = umpMt(p) == 4;
    const int op = umpStatus(p);
    auto& channel = channels[size_t(umpGroup(p) * 16 + umpChannel(p))];
    const int number = umpByte2(p) & 127;
    if (op == kOpNoteOn && (midi2 || umpByte3(p) != 0)) {
      channel.held.insert_or_assign(number, HeldNote{i, end, end, end, {}});
    } else if (op == kOpNoteOff || op == kOpNoteOn) {
      auto found = channel.held.find(number);
      if (found == channel.held.end()) continue;
      if (channel.sustain) {
        if (found->second.release == end) found->second.release = i;
      } else {
        channel.held.erase(found);
      }
    } else if (op == kOpPolyPressure || (midi2 && (op == kOpRegPerNoteCtrl || op == kOpAsgPerNoteCtrl ||
                                                  op == kOpPerNoteBend || op == kOpPerNoteMgmt))) {
      auto found = channel.held.find(number);
      if (found == channel.held.end()) continue;
      HeldNote& note = found->second;
      if (op == kOpPerNoteMgmt) {
        const uint8_t options = umpByte3(p);
        if (options & 1) {
          note.expression.clear();
          note.reset = i;
        }
        if ((options & 2) && note.detach == end) note.detach = i;
      } else if (note.detach == end) {
        const int controller = op <= kOpAsgPerNoteCtrl ? umpByte3(p) : 0;
        note.expression[op * 256 + controller] = i;
      }
    } else if (op == kOpControlChange || op == kOpPitchBend || op == kOpChannelPressure ||
               (midi2 && ((op == kOpRegCtrl && number == 0 && umpByte3(p) == 0) ||
                          (op == kOpAsgCtrl && number == 1 && umpByte3(p) < kMacroCount)))) {
      if (op == kOpControlChange && number >= 120) {
        if (number == 121) {
          channel.controls.clear();
          liftPedal(channel);
        } else if (number == 123 && channel.sustain) {
          for (auto& entry : channel.held)
            if (entry.second.release == end) entry.second.release = i;
        } else if (number == 120 || number == 123) {
          channel.held.clear();
        }
        continue;
      }
      if (op == kOpControlChange && !isClipControl(number)) continue;
      const int controller = op == kOpControlChange ? number : (op == kOpAsgCtrl ? umpByte3(p) : 0);
      channel.controls[op * 128 + controller] = i;
      if (op == kOpControlChange && number == 64) {
        const bool pressed = midi2 ? p.w[1] >= 0x80000000u : umpByte3(p) >= 64;
        if (pressed) channel.sustain = true;
        else liftPedal(channel);
      }
    }
  }

  std::vector<Ump> packets;
  std::vector<std::pair<size_t, Ump>> notes;
  const auto appendNote = [&](size_t i) { notes.emplace_back(i, clip.events[i].packet); };
  for (const auto& channel : channels) {
    for (const auto& entry : channel.controls) packets.push_back(forClip(clip.events[entry.second].packet));
    for (const auto& entry : channel.held) {
      const auto& note = entry.second;
      appendNote(note.onset);
      if (note.release != end) {
        const auto& release = clip.events[note.release].packet;
        // Restore only notes affected by All Notes Off at its original time.
        if (umpStatus(release) == kOpControlChange) {
          notes.emplace_back(note.release, m2NoteOff(umpChannel(release), uint8_t(entry.first), 0, umpGroup(release)));
        } else {
          appendNote(note.release);
        }
      }
      if (note.reset != end) appendNote(note.reset);
      if (note.detach != end && note.detach != note.reset) appendNote(note.detach);
      for (const auto& expression : note.expression) appendNote(expression.second);
    }
  }
  std::stable_sort(notes.begin(), notes.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  for (const auto& note : notes) packets.push_back(forClip(note.second));
  return packets;
}

}  // namespace

void MidiClipPlayer::load(std::shared_ptr<const MidiClip> clip) {
  publish(clip, 0, false);
  clip_ = std::move(clip);
}

void MidiClipPlayer::toggle() {
  if (!clip_) return;
  const double here = position();
  if (playing()) publish(clip_, here, false);
  else publish(clip_, here >= clip_->duration ? 0 : here, true);
}

void MidiClipPlayer::stop() {
  if (clip_) publish(clip_, 0, false);
}

void MidiClipPlayer::seek(double seconds) {
  if (!clip_) return;
  const double target = std::clamp(seconds, 0.0, clip_->duration);
  publish(clip_, target, playing() && target < clip_->duration);
}

double MidiClipPlayer::position() const {
  if (!requests_.empty() && adopted_.load(std::memory_order_acquire) != requests_.back().serial)
    return requests_.back().position;
  return positionView_.load(std::memory_order_relaxed);
}

bool MidiClipPlayer::playing() const {
  if (!requests_.empty() && adopted_.load(std::memory_order_acquire) != requests_.back().serial)
    return requests_.back().play;
  return playingView_.load(std::memory_order_relaxed);
}

void MidiClipPlayer::collectGarbage() {
  const uint64_t serial = adopted_.load(std::memory_order_acquire);
  while (!requests_.empty() && requests_.front().serial < serial) requests_.pop_front();
}

void MidiClipPlayer::publish(const std::shared_ptr<const MidiClip>& clip, double seconds, bool play) {
  Request change;
  change.serial = requests_.empty() ? 1 : requests_.back().serial + 1;
  change.clip = clip;
  change.position = seconds;
  change.play = play;
  if (change.play && seconds > 0) {
    const auto& events = clip->events;
    const auto from = std::lower_bound(events.begin(), events.end(), seconds,
                                       [](const MidiClipEvent& e, double at) { return e.seconds < at; });
    change.nextEvent = size_t(from - events.begin());
    change.chase = chaseEvents(*clip, change.nextEvent);
  }
  requests_.push_back(std::move(change));
  pending_.store(&requests_.back(), std::memory_order_release);
  collectGarbage();
}

void MidiClipPlayer::processBlock(Engine& engine, int frames) {
  const Request* request = pending_.load(std::memory_order_acquire);
  const bool changed = request != active_;
  if (changed || releaseAtEnd_) {
    engine.resetClipVoices(changed);
    releaseAtEnd_ = false;
  }
  if (changed) {
    active_ = request;
    nextEvent_ = request->nextEvent;
    playing_ = request->play;
    position_ = request->position;
    renderedSeconds_ = 0;
    for (const Ump& p : request->chase) engine.handleUmp(p);
  }
  if (playing_) {
    const auto& clip = *active_->clip;
    while (nextEvent_ < clip.events.size() && clip.events[nextEvent_].seconds <= position_) {
      const Ump& p = clip.events[nextEvent_++].packet;
      if (isChannelVoice(p)) engine.handleUmp(forClip(p));
    }
    if (position_ == clip.duration) {
      playing_ = false;
      releaseAtEnd_ = true;
    } else {
      renderedSeconds_ += double(frames) / engine.sampleRate();
      position_ = std::min(clip.duration, active_->position + renderedSeconds_);
    }
  }
  if (changed || playing_ || releaseAtEnd_) {
    positionView_.store(position_, std::memory_order_relaxed);
    playingView_.store(playing_, std::memory_order_relaxed);
  }
  if (changed) adopted_.store(request->serial, std::memory_order_release);
}

}  // namespace alembic
