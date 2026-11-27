#include <cmath>
#include <cstdint>
#include <thread>

#include "core/midi_recorder.h"
#include "host/instrument.h"
#include "test_main.h"

using namespace alembic;

namespace {

bool closeTo(double actual, double expected) {
  return std::abs(actual - expected) < 1e-9;
}

// Counts events of one MT/opcode in a clip.
std::size_t countOpcode(const MidiClip& clip, uint8_t mt, uint8_t opcode) {
  std::size_t n = 0;
  for (const auto& e : clip.events) {
    if (umpMt(e.packet) == mt && umpStatus(e.packet) == opcode) ++n;
  }
  return n;
}

Ump umpSysEx7(uint8_t group) {
  Ump p;
  p.w[0] = (0x3u << 28) | (uint32_t(group & 0xF) << 24);
  p.w[1] = 0;
  p.words = 2;
  return p;
}

}  // namespace

TEST(recorder_time_zero_is_first_message) {
  MidiRecorder r;
  r.start();
  r.capture(m2NoteOn(0, 60, 0x8000), 1000000);
  r.capture(m2NoteOff(0, 60), 1500000);
  auto clip = r.stop(2000000);
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 2);
  if (clip->events.size() == 2) {
    CHECK(closeTo(clip->events[0].seconds, 0.0));
    CHECK(closeTo(clip->events[1].seconds, 0.5));
  }
  CHECK(clip->notes.size() == 1);
  CHECK(closeTo(clip->duration, 0.5));
}

TEST(recorder_closes_held_notes_at_stop) {
  MidiRecorder r;
  r.start();
  r.capture(m2NoteOn(0, 60, 0x8000), 1000000);
  auto clip = r.stop(3000000);
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 2);
  if (clip->events.size() == 2) {
    const Ump& off = clip->events[1].packet;
    CHECK(closeTo(clip->events[1].seconds, 2.0));
    CHECK(umpMt(off) == 0x4);
    CHECK(umpStatus(off) == kOpNoteOff);
    CHECK(umpChannel(off) == 0);
    CHECK(umpByte2(off) == 60);
    CHECK(umpGroup(off) == 0);
  }
  CHECK(clip->notes.size() == 1);
  if (clip->notes.size() == 1) CHECK(closeTo(clip->notes[0].end, 2.0));
  CHECK(closeTo(clip->duration, 2.0));
}

TEST(recorder_closes_held_mt2_notes_with_velocity_zero) {
  // MIDI 1.0 style Note On (MT 0x2) on channel 2, pitch 64, group 1.
  Ump on;
  on.w[0] = (0x2u << 28) | (1u << 24) | (0x9u << 20) | (2u << 16) | (64u << 8) | 0x7F;
  on.words = 1;
  MidiRecorder r;
  r.start();
  r.capture(on, 1000000);
  auto clip = r.stop(1250000);
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 2);
  if (clip->events.size() == 2) {
    const Ump& off = clip->events[1].packet;
    CHECK(umpMt(off) == 0x2);
    CHECK(umpStatus(off) == 0x8);
    CHECK(umpGroup(off) == 1);
    CHECK(umpChannel(off) == 2);
    CHECK(umpByte2(off) == 64);
    CHECK(umpByte3(off) == 0);
    CHECK(closeTo(clip->events[1].seconds, 0.25));
  }
  CHECK(clip->notes.size() == 1);
  if (clip->notes.size() == 1) CHECK(closeTo(clip->notes[0].end, 0.25));
}

TEST(recorder_closes_held_mt4_notes_with_group) {
  MidiRecorder r;
  r.start();
  r.capture(m2NoteOn(1, 62, 0x8000, 0, 0, 3), 1000000);
  auto clip = r.stop(1500000);
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 2);
  if (clip->events.size() == 2) {
    const Ump& off = clip->events[1].packet;
    CHECK(umpMt(off) == 0x4);
    CHECK(umpStatus(off) == kOpNoteOff);
    CHECK(umpChannel(off) == 1);
    CHECK(umpByte2(off) == 62);
    CHECK(umpGroup(off) == 3);
  }
  CHECK(clip->notes.size() == 1);
  if (clip->notes.size() == 1) CHECK(clip->notes[0].group == 3);
}

TEST(recorder_drops_repeated_controller_values) {
  MidiRecorder poly;
  poly.start();
  poly.capture(m2PolyPressure(0, 60, 0x10000000), 1000000);
  poly.capture(m2PolyPressure(0, 60, 0x10000000), 1010000);
  poly.capture(m2PolyPressure(0, 60, 0x10000000), 1020000);
  poly.capture(m2PolyPressure(0, 60, 0x20000000), 1030000);
  auto polyClip = poly.stop(2000000);
  CHECK(polyClip != nullptr);
  if (polyClip) CHECK(polyClip->events.size() == 2);

  MidiRecorder cc;
  cc.start();
  cc.capture(m2ControlChange(0, 1, 0x10000000), 1000000);
  cc.capture(m2ControlChange(0, 1, 0x10000000), 1010000);
  auto ccClip = cc.stop(2000000);
  CHECK(ccClip != nullptr);
  if (ccClip) CHECK(ccClip->events.size() == 1);
}

TEST(recorder_keeps_per_note_value_after_restrike) {
  MidiRecorder r;
  r.start();
  r.capture(m2NoteOn(0, 60, 0x8000), 1000000);
  r.capture(m2PerNoteBend(0, 60, 0x80000000), 1100000);
  r.capture(m2NoteOff(0, 60), 1200000);
  r.capture(m2NoteOn(0, 60, 0x8000), 1300000);
  r.capture(m2PerNoteBend(0, 60, 0x80000000), 1400000);
  auto clip = r.stop(2000000);
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(countOpcode(*clip, 0x4, kOpPerNoteBend) == 2);
}

TEST(recorder_keeps_channel_value_after_reset_all) {
  MidiRecorder r;
  r.start();
  r.capture(m2ControlChange(0, 1, 0x80000000), 1000000);
  r.capture(m2ControlChange(0, 121, 0), 1100000);
  r.capture(m2ControlChange(0, 1, 0x80000000), 1200000);
  auto clip = r.stop(2000000);
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 3);
  CHECK(countOpcode(*clip, 0x4, kOpControlChange) == 3);
}

TEST(recorder_orders_late_timestamps) {
  MidiRecorder r;
  r.start();
  r.capture(m2ControlChange(0, 1, 0x10000000), 1000000);  // time zero
  r.capture(m2ControlChange(0, 2, 0x10000000), 3000000);  // 2.0 s
  r.capture(m2ControlChange(0, 3, 0x10000000), 2000000);  // 1.0 s, arrives late
  r.capture(m2ControlChange(0, 4, 0x10000000), 500000);   // before the first: clamps to 0
  auto clip = r.stop(4000000);
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 4);
  if (clip->events.size() != 4) return;
  CHECK(closeTo(clip->events[0].seconds, 0.0));
  CHECK(closeTo(clip->events[1].seconds, 0.0));
  CHECK(closeTo(clip->events[2].seconds, 1.0));
  CHECK(closeTo(clip->events[3].seconds, 2.0));
  CHECK(umpByte2(clip->events[0].packet) == 1);
  CHECK(umpByte2(clip->events[1].packet) == 4);
  CHECK(umpByte2(clip->events[2].packet) == 3);
  CHECK(umpByte2(clip->events[3].packet) == 2);
}

TEST(recorder_ignores_non_channel_voice) {
  MidiRecorder r;
  r.start();
  r.capture(umpSystem(0xF8), 1000000);
  r.capture(umpSysEx7(0), 1100000);
  CHECK(r.stop(2000000) == nullptr);
}

TEST(recorder_empty_take_returns_null) {
  MidiRecorder r;
  r.start();
  CHECK(r.recording());
  CHECK(r.stop(1000000) == nullptr);
  CHECK(!r.recording());
}

TEST(recorder_ignores_capture_when_stopped) {
  MidiRecorder r;
  r.capture(m2NoteOn(0, 60, 0x8000), 1000000);
  CHECK(r.stop(2000000) == nullptr);
}

TEST(recorder_stops_at_cap) {
  MidiRecorder r(3);
  r.start();
  for (uint8_t i = 1; i <= 5; ++i) {
    r.capture(m2ControlChange(0, i, 0x10000000), 1000000 + uint64_t(i) * 1000);
  }
  CHECK(r.full());
  auto clip = r.stop(2000000);
  CHECK(clip != nullptr);
  if (clip) CHECK(clip->events.size() == 3);
}

TEST(recorder_captures_from_two_threads) {
  MidiRecorder r;
  r.start();
  auto feed = [&r](uint8_t channel, uint64_t base) {
    for (uint64_t i = 0; i < 1000; ++i) {
      const uint64_t t = base + i * 1000;
      r.capture(m2NoteOn(channel, 60, 0x8000), t);
      r.capture(m2NoteOff(channel, 60), t + 500);
    }
  };
  std::thread a(feed, uint8_t(0), uint64_t(1000000));
  std::thread b(feed, uint8_t(1), uint64_t(1000000));
  a.join();
  b.join();
  auto clip = r.stop(10000000);
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 4000);
  std::size_t outOfOrder = 0;
  for (std::size_t i = 1; i < clip->events.size(); ++i) {
    if (clip->events[i].seconds < clip->events[i - 1].seconds) ++outOfOrder;
  }
  CHECK(outOfOrder == 0);
}

TEST(recorder_snapshot_grows) {
  MidiRecorder r;
  r.start();
  r.capture(m2NoteOn(0, 60, 0x8000), 1000000);
  MidiClip live;
  r.snapshot(live, 1500000);
  CHECK(live.events.size() == 1);
  CHECK(live.notes.size() == 1);
  if (live.notes.size() == 1) CHECK(closeTo(live.notes[0].end, 0.5));
  CHECK(closeTo(live.duration, 0.5));

  r.capture(m2NoteOff(0, 60), 2000000);
  r.snapshot(live, 2200000);
  CHECK(live.events.size() == 2);
  CHECK(live.notes.size() == 1);
  if (live.notes.size() == 1) CHECK(closeTo(live.notes[0].end, 1.0));
  CHECK(closeTo(live.duration, 1.2));
}

TEST(instrument_records_received_umps) {
  Instrument inst;
  uint64_t t = 10;
  inst.setClock([&t] { return t; });
  inst.recorder().start();
  inst.receiveUmp(m2NoteOn(0, 60, 0x8000));
  t = 500010;
  inst.receiveUmp(m2NoteOff(0, 60));
  auto clip = inst.recorder().stop(inst.clockMicros());
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->notes.size() == 1);
  if (clip->notes.size() == 1) {
    CHECK(closeTo(clip->notes[0].start, 0.0));
    CHECK(closeTo(clip->notes[0].end, 0.5));
  }
}

TEST(instrument_prefers_packet_timestamp) {
  Instrument inst;
  inst.setClock([] { return uint64_t(9000000); });
  inst.recorder().start();
  Ump on = m2NoteOn(0, 60, 0x8000);
  on.timeMicros = 1000000;
  Ump off = m2NoteOff(0, 60);
  off.timeMicros = 1500000;
  inst.receiveUmp(on);
  inst.receiveUmp(off);
  auto clip = inst.recorder().stop(inst.clockMicros());
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 2);
  if (clip->events.size() == 2) {
    CHECK(closeTo(clip->events[0].seconds, 0.0));
    CHECK(closeTo(clip->events[1].seconds, 0.5));
  }
  CHECK(closeTo(clip->duration, 0.5));
}

TEST(recorder_keeps_repeated_command_controllers) {
  MidiRecorder r;
  r.start();
  uint64_t t = 1000000;
  auto cc = [&](uint8_t number, uint8_t value) {
    Ump p;
    p.w[0] = 0x20B00000u | (uint32_t(number) << 8) | value;
    r.capture(p, t += 1000);
  };
  cc(123, 0);
  cc(123, 0);    // All Notes Off twice: both are actions
  cc(96, 0);
  cc(96, 0);     // data increment twice
  cc(101, 0); cc(100, 0); cc(6, 2);
  cc(101, 0); cc(100, 1); cc(6, 2);  // same data value, different RPN
  cc(1, 64);
  cc(1, 64);     // mod wheel repeat is still dropped
  auto take = r.stop(t + 1000);
  CHECK(take != nullptr);
  if (take) CHECK(take->events.size() == 11);
}

TEST(instrument_records_relative_controllers_as_resolved_absolute_values) {
  Instrument inst;
  inst.prepare(48000, 64);
  float left[64]{}, right[64]{};
  inst.engine().process(left, right, 64);
  inst.recorder().start();
  inst.receiveUmp(m2Controller(false, 3, 1, 0, 0x80000000, 2));
  // The small repeated steps must survive even when a float cannot show them.
  inst.receiveUmp(makeUmp2(m2Head(2, kOpRelAsgCtrl, 3, 1, 0), 1));
  inst.receiveUmp(makeUmp2(m2Head(2, kOpRelAsgCtrl, 3, 1, 0), 1));
  inst.receiveUmp(makeUmp2(m2Head(2, kOpRelAsgCtrl, 3, 1, 0), 0x19999997));
  inst.receiveUmp(makeUmp2(m2Head(2, kOpRelRegCtrl, 3, 0, 0), 1u << 25));
  inst.receiveUmp(makeUmp2(m2Head(2, kOpRelRegCtrl, 3, 0, 127), 1u << 25));
  inst.engine().process(left, right, 64);
  auto clip = inst.stopRecording();
  CHECK(clip != nullptr);
  if (!clip) return;
  CHECK(clip->events.size() == 5);
  if (clip->events.size() != 5) return;
  CHECK(countOpcode(*clip, 4, kOpRelAsgCtrl) == 0);
  CHECK(countOpcode(*clip, 4, kOpRelRegCtrl) == 0);
  CHECK(countOpcode(*clip, 4, kOpAsgCtrl) == 4);
  CHECK(clip->events[1].packet.w[1] == 0x80000001u);
  CHECK(clip->events[2].packet.w[1] == 0x80000002u);
  CHECK(clip->events[3].packet.w[1] == 0x99999999u);
  CHECK(umpGroup(clip->events[3].packet) == 2);
  CHECK(umpChannel(clip->events[3].packet) == 3);
  CHECK(umpStatus(clip->events[4].packet) == kOpRegCtrl);
  CHECK(std::abs(inst.engine().macro(0) - 0.6f) < 1e-6f);
  CHECK(applyRelativeController(1, 0xfffffffeu) == 0);
  CHECK(applyRelativeController(0xfffffffeu, 2) == 0xffffffffu);
}
