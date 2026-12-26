// Losing a MIDI input and getting it back: which connections to replace, and
// the notes a lost input leaves behind.
#include <string>
#include <vector>

#include "core/engine.h"
#include "host/instrument.h"
#include "host/midi_link.h"
#include "test_main.h"

using namespace alembic;

namespace {

using Ids = std::vector<std::wstring>;

std::vector<Ump> released(HeldNotes& held, uint16_t source = 3) {
  std::vector<Ump> out;
  held.release(source, [&](const Ump& p) { out.push_back(p); });
  return out;
}

Ump midi1(uint32_t word) {
  Ump p;
  p.w[0] = word;
  return p;
}

}  // namespace

TEST(midi_link_reopens_a_selected_input_when_it_returns) {
  MidiReconnect r;
  CHECK(r.plan({L"a"}, {}, 0).open.empty());  // nothing chosen yet
  r.want(L"key");
  CHECK(r.plan({L"other"}, {}, 0).open.empty());
  CHECK(r.plan({L"other", L"KEY"}, {}, 0).open == Ids{L"KEY"});

  auto steady = r.plan({L"key"}, {{L"KEY", false}}, 0);
  CHECK(steady.close.empty() && steady.open.empty());

  auto gone = r.plan({L"other"}, {{L"key", false}}, 0);
  CHECK(gone.close == Ids{L"key"} && gone.open.empty());
}

TEST(midi_link_replaces_a_connection_that_was_lost_between_two_checks) {
  MidiReconnect r;
  r.want(L"key");
  auto p = r.plan({L"key"}, {{L"key", true}}, 0);
  CHECK(p.close == Ids{L"key"} && p.open == Ids{L"key"});
}

TEST(midi_link_all_inputs_follows_what_is_plugged_in) {
  MidiReconnect r;
  r.want(L"");
  auto p = r.plan({L"a", L"b"}, {{L"a", false}, {L"c", false}}, 0);
  CHECK(p.close == Ids{L"c"} && p.open == Ids{L"b"});
  r.wantNothing();
  p = r.plan({L"a", L"b"}, {{L"c", false}}, 0);
  CHECK(p.close.empty() && p.open.empty());
}

TEST(midi_link_waits_before_trying_a_failed_input_again) {
  MidiReconnect r;
  r.want(L"key");
  r.tried(L"key", false, 1000);
  CHECK(r.plan({L"key"}, {}, 1001).open.empty());
  CHECK(r.plan({L"key"}, {}, 1000 + MidiReconnect::kRetryMs).open == Ids{L"key"});
  r.want(L"key");  // choosing it again tries at once
  CHECK(r.plan({L"key"}, {}, 1001).open == Ids{L"key"});
}

TEST(midi_link_releases_only_what_is_still_held) {
  HeldNotes held;
  held.feed(m2NoteOn(0, 60, 0));  // MIDI 2.0: velocity 0 is still a note on
  held.feed(m2NoteOn(2, 61, 0x8000, 0, 0, 5));
  held.feed(m2NoteOn(0, 62, 0x8000));
  held.feed(m2NoteOff(0, 62));
  held.feed(midi1(0x20904040));  // MIDI 1.0: note 64 on, then off as velocity 0
  held.feed(midi1(0x20904000));
  held.feed(midi1(0x20904140));  // note 65 on
  held.feed(m2ControlChange(0, 64, 0xFFFFFFFF));
  held.feed(m2ControlChange(1, 64, 0xFFFFFFFF));
  held.feed(m2ControlChange(1, 64, 0));

  const auto out = released(held);
  CHECK(out.size() == 4);
  if (out.size() == 4) {
    CHECK(out[0].w[0] == m2ControlChange(0, 64, 0).w[0] && out[0].w[1] == 0);
    CHECK(out[1].w[0] == m2NoteOff(0, 60).w[0]);
    CHECK(out[2].w[0] == m2NoteOff(0, 65).w[0]);
    CHECK(out[3].w[0] == m2NoteOff(2, 61, 0, 5).w[0]);
    for (const auto& p : out) CHECK(p.source == 3);
  }
  CHECK(released(held).empty());
}

TEST(midi_link_lost_input_leaves_no_hanging_note) {
  Instrument inst;
  inst.prepare(48000, 256);
  std::vector<float> l(256), r(256);
  auto run = [&](int blocks) {
    for (int i = 0; i < blocks; ++i) inst.engine().process(l.data(), r.data(), 256);
  };
  auto keysDown = [&] {
    int n = 0;
    for (int i = 0; i < 16; ++i) n += inst.engine().laneView(i).gate;
    return n;
  };
  HeldNotes held;
  for (Ump p : {m2NoteOn(0, 60, 0x9000), m2NoteOn(0, 67, 0x9000), m2ControlChange(0, 64, 0xFFFFFFFF)}) {
    p.source = 3;
    held.feed(p);
    inst.receiveUmp(p);
  }
  run(4);
  CHECK(keysDown() == 2);
  // The monitor must not list packets that no device sent.
  Ump seen;
  while (inst.monitorTap().pop(seen)) {
  }
  held.release(3, [&](const Ump& p) { inst.releaseUmp(p); });
  run(4);
  CHECK(keysDown() == 0);
  CHECK(!inst.monitorTap().pop(seen));
}
