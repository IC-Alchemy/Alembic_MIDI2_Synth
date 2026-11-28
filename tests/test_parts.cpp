#include <array>
#include <cmath>

#include "core/engine.h"
#include "test_main.h"

using namespace alembic;

namespace {

Patch splitPatch(int voices = 2) {
  Patch p;
  p.polyphony = voices;
  p.addNoteIn(0, 0);
  p.addNoteIn(0, 100);
  return p;
}

void addModule(Patch& p, const char* id, const char* type, const char* part = "", bool global = false) {
  PatchModule m;
  m.id = id;
  m.type = type;
  m.part = part;
  m.global = global;
  p.modules.push_back(std::move(m));
}

void cable(Patch& p, const char* from, const char* output, const char* to, const char* input) {
  p.cables.push_back({{from, output}, {to, input}});
  p.enableCableAmounts(p.cables.back());
}

void live(Engine& e, Ump p, uint16_t source = 3) {
  p.source = source;
  CHECK(e.sendUmp(p));
}

struct Block {
  std::array<float, kBlock> left{}, right{};
  void run(Engine& e, int blocks = 1) {
    for (int i = 0; i < blocks; ++i) e.process(left.data(), right.data(), kBlock);
  }
};

}  // namespace

TEST(parts_old_patch_defaults_and_round_trip) {
  const Json old = Json::parse(R"({"version":4,"polyphony":6,"voiceMode":"legato",
    "modules":[{"id":"old-note","type":"io.note"},{"id":"osc","type":"osc.basic"}]})");
  Patch p = Patch::fromJson(old);
  const auto& def = *findModule("io.note");
  CHECK(p.noteIns() == std::vector<std::string>{"old-note"});
  const auto* note = p.find("old-note");
  CHECK(note && note->source.empty());
  if (!note) return;
  for (const auto* key : {"channel", "group", "voices", "mode", "glide", "bend"}) {
    CHECK(def.paramIndex(key) >= 0);
    CHECK(note->param(def, def.paramIndex(key)) == 0.f);
    CHECK(def.inputIndex(paramPortKey(key)) == -1);
  }
  CHECK(p.lanes() == 1);
  CHECK(p.partOf(*p.find("osc")) == "old-note");
  CHECK(p.toJson()["modules"][size_t(0)]["source"].isNull());

  const auto second = p.addNoteIn(0, 0);
  p.find(second)->source = "Launchpad Pro";
  p.find(second)->params["mode"] = 1.f;
  p.find(second)->params["voices"] = 4.f;
  p.find("osc")->part = second;
  const Patch restored = Patch::fromJson(Json::parse(p.toJson().dump()));
  CHECK(restored.find(second)->source == "Launchpad Pro");
  CHECK(restored.find("osc")->part == second);
  CHECK(restored.partOf(*restored.find("osc")) == second);
  CHECK(restored.lanes() == 5);
}

TEST(parts_add_note_in_and_sanitize_limit) {
  Patch p;
  const auto first = p.addNoteIn(1, 2);
  const auto& def = *findModule("io.note");
  const int channel = def.paramIndex("channel"), group = def.paramIndex("group");
  CHECK(p.find(first)->param(def, channel) == 0.f);
  p.find(first)->source = "Keys";
  p.find(first)->params["group"] = 7.f;
  const auto second = p.addNoteIn(40, 80);
  CHECK(p.find(first)->param(def, channel) == 1.f);
  CHECK(p.find(second)->param(def, channel) == 2.f);
  CHECK(p.find(second)->param(def, group) == 7.f);
  CHECK(p.find(second)->source == "Keys");
  CHECK(p.find(second)->x == 40 && p.find(second)->y == 80);
  for (int i = 2; i < Patch::kMaxNoteIns; ++i) {
    const auto id = p.addNoteIn(0, 0);
    CHECK(!id.empty());
    CHECK(p.find(id)->param(def, channel) == float(i + 1));
  }
  CHECK(p.addNoteIn(0, 0).empty());
  const auto ids = p.noteIns();
  addModule(p, "overflow", "io.note");
  addModule(p, "osc", "osc.basic", "overflow");
  addModule(p, "lfo", "mod.lfo");
  p.mods.push_back({{"lfo", "out"}, {first, "channel"}, 1.f});
  std::vector<std::string> dropped;
  p = Patch::fromJson(p.toJson(), &dropped);
  CHECK(dropped.size() == 2);
  CHECK(p.noteIns() == ids);
  CHECK(!p.find("overflow"));
  CHECK(p.find("osc")->part.empty());
  CHECK(p.mods.empty());
}

TEST(parts_wire_note_and_last_note_within_each_part) {
  Patch p = splitPatch();
  addModule(p, "osc", "osc.basic", "note2");
  addModule(p, "env1", "env.adsr", "", true);
  addModule(p, "env2", "env.adsr", "note2", true);
  addModule(p, "env3", "env.adsr", "note2", true);
  CHECK(p.wireAllNoteInputs() > 0);
  CHECK(p.sanitize().empty());
  const auto source = [&](const char* target, const char* input) -> std::string {
    for (const auto& c : p.cables)
      if (c.to.module == target && c.to.port == input) return c.from.module;
    return {};
  };
  CHECK(source("osc", "pitch") == "note2");
  const auto a = source("env1", "gate"), b = source("env2", "gate");
  CHECK(!a.empty() && !b.empty() && a != b);
  CHECK(p.find(b) && p.find(b)->part == "note2");
  CHECK(source("env3", "gate") == b);
}

TEST(parts_route_channels_and_layer_matching_inputs) {
  Patch p = splitPatch();
  Engine e;
  e.loadPatch(p);
  Block block;
  live(e, m2NoteOn(1, 65, 0xC000));
  block.run(e);
  CHECK(e.gatedLanes() == (1u << 2));
  CHECK(e.focusLane() == 2);
  CHECK(e.activeVoices() == 1);
  CHECK(e.noteHeld(65));
  CHECK(!e.laneView(0).active);
  CHECK(e.laneView(2).note == 65);

  CHECK(e.setParam("note1", "channel", 2));
  live(e, m2NoteOn(1, 69, 0xC000));
  block.run(e);
  CHECK(e.laneView(0).gate && e.laneView(0).note == 69);
  CHECK(e.laneView(3).gate && e.laneView(3).note == 69);
  CHECK(e.activeVoices() == 3);
  live(e, m2NoteOff(1, 69));
  block.run(e);
  CHECK(!e.laneView(0).gate && !e.laneView(3).gate && e.laneView(2).gate);
}

TEST(parts_source_group_ui_and_clip_routing) {
  Patch p = splitPatch();
  p.find("note1")->source = "Other";
  p.find("note2")->source = "Keys";
  p.find("note2")->params["group"] = 3;
  addModule(p, "osc", "osc.basic", "note2");
  addModule(p, "out", "io.out");
  p.wireNoteInputs("osc");
  cable(p, "osc", "out", "out", "l");
  p.ensureFinalOutput();
  Engine e;
  e.loadPatch(p);
  Block block;
  CHECK(e.noteInSourceMissing("note2"));
  live(e, m2NoteOn(1, 66, 0xC000, 0, 0, 2));
  block.run(e);
  CHECK(e.activeVoices() == 0);
  for (float sample : block.left) CHECK(sample == 0.f);

  e.setInputSources({{"keys", 3}, {"Keys", 5}});
  CHECK(!e.noteInSourceMissing("note2"));
  live(e, m2NoteOn(1, 67, 0xC000, 0, 0, 2));  // wrong source
  live(e, m2NoteOn(1, 68, 0xC000), 5);         // wrong group
  // MIDI 1.0 UMP, group 3, channel 2.
  Ump midi1;
  midi1.w[0] = 0x2291457Fu;
  live(e, midi1, 5);
  block.run(e);
  CHECK(e.gatedLanes() == (1u << 2));
  CHECK(e.laneView(2).note == 69);
  float peak = 0.f;
  for (float sample : block.left) peak = std::max(peak, std::fabs(sample));
  CHECK(peak > 0.01f);

  live(e, m2NoteOff(1, 69, 0, 2), 5);
  block.run(e);
  e.setInputSources({});
  CHECK(e.noteInSourceMissing("note2"));
  e.sendUmp(m2NoteOn(1, 70, 0xC000, 0, 0, 2));  // UI bypasses the filters and goes to part 0.
  live(e, m2NoteOn(1, 71, 0xC000, 0, 0, 2), kSourceMidiClip);
  block.run(e);
  CHECK(e.gatedLanes() == 0x9u);
  CHECK(e.laneView(0).note == 70 && e.laneView(3).note == 71);
}

TEST(parts_disconnect_soft_releases_live_notes_and_clears_sustain) {
  Patch p = splitPatch(4);
  p.find("note1")->source = "Keys";
  Engine e;
  e.setInputSources({{"Keys", 3}});
  e.loadPatch(p);
  Block block;
  live(e, m2ControlChange(0, 64, 0xFFFFFFFF));
  live(e, m2NoteOn(0, 60, 0xC000));
  live(e, m2NoteOn(0, 61, 0xC000));
  CHECK(e.sendUmp(m2NoteOn(0, 62, 0xC000)));
  live(e, m2NoteOn(0, 63, 0xC000), kSourceMidiClip);
  live(e, m2NoteOn(1, 64, 0xC000), 5);
  block.run(e);
  live(e, m2NoteOff(0, 61));
  block.run(e);
  CHECK(e.gatedLanes() == 0x1Fu);

  e.setInputSources({});
  live(e, m2NoteOff(0, 60));
  block.run(e);
  CHECK(e.gatedLanes() == 0x1Cu);
  CHECK(e.activeLanes() == 0x1Fu);  // the two live voices still have their release tails

  e.setInputSources({{"Keys", 5}});
  live(e, m2NoteOn(0, 65, 0xC000), 5);
  block.run(e);
  CHECK(e.noteHeld(65));
  live(e, m2NoteOff(0, 65), 5);
  block.run(e);
  CHECK(!e.noteHeld(65));
}

TEST(parts_rebound_input_removes_live_notes_from_mono_stack) {
  Patch p = splitPatch();
  p.find("note2")->source = "Keys";
  p.find("note2")->params["mode"] = 2;
  Engine e;
  e.setInputSources({{"Keys", 3}});
  e.loadPatch(p);
  Block block;
  live(e, m2NoteOn(1, 60, 0xC000), kSourceMidiClip);
  live(e, m2NoteOn(1, 61, 0xC000));
  live(e, m2NoteOn(1, 62, 0xC000));
  block.run(e);
  CHECK(e.noteHeld(62));

  // A graph recompile must carry the audio thread's last resolved source forward.
  e.setInputSources({{"Keys", 5}});
  addModule(e.edit(), "extra", "util.cv");
  e.commit();
  block.run(e);
  CHECK(e.noteHeld(60));
  CHECK(!e.noteHeld(62));
  live(e, m2NoteOff(1, 60), kSourceMidiClip);
  block.run(e);
  CHECK(e.gatedLanes() == 0);
}

TEST(parts_filter_edits_reset_live_controllers_and_graph_edits_keep_them) {
  Patch p = splitPatch(1);
  addModule(p, "controls1", "io.controls");
  addModule(p, "controls2", "io.controls", "note2");
  for (const auto* id : {"controls1", "controls2"})
    for (const auto* port : {"mod", "breath", "expr", "press", "bend", "sustain"})
      p.find(id)->outputAmounts[port] = 1;
  Engine e;
  e.loadPatch(p);
  Block block;
  live(e, m2Controller(true, 0, 0, 0, 12u << 25));
  live(e, m2PitchBend(0, 0xFFFFFFFF));
  live(e, m2ChannelPressure(0, 0xFFFFFFFF));
  for (uint8_t cc : {1, 2, 64, 74}) live(e, m2ControlChange(0, cc, 0xFFFFFFFF));
  live(e, m2ControlChange(0, 11, 0));
  live(e, m2ControlChange(1, 1, 0xFFFFFFFF));
  block.run(e);

  addModule(e.edit(), "extra", "util.cv");
  e.commit();
  live(e, m2NoteOn(0, 60, 0xC000));
  block.run(e, 4);
  const std::array<float, 6> oldControls{1, 1, 0, 1, 1, 1};
  for (int port = 0; port < int(oldControls.size()); ++port)
    CHECK(e.outputMean("controls1", port) == oldControls[size_t(port)]);
  CHECK(e.laneView(0).pitchVoct == 1.f);
  CHECK(e.laneView(0).timbre == 1.f);

  CHECK(e.setParam("note1", "channel", 2));
  live(e, m2NoteOn(1, 60, 0xC000));
  block.run(e, 4);
  const std::array<float, 6> defaultControls{0, 0, 1, 0, 0, 0};
  for (int port = 0; port < int(defaultControls.size()); ++port)
    CHECK(e.outputMean("controls1", port) == defaultControls[size_t(port)]);
  CHECK(e.outputMean("controls2", 0) == 1.f);
  CHECK(e.laneView(0).gate && e.laneView(0).pitchVoct == 0.f);
  CHECK(e.laneView(0).pressure == 0.f);
  CHECK(e.laneView(0).timbre == 0.5f);

  live(e, m2PitchBend(1, 0xFFFFFFFF));
  block.run(e, 4);
  CHECK(std::fabs(e.outputMean("controls1", 4) - 2.f / 12.f) < 1e-5f);
}

TEST(parts_isolate_globals_and_gate_patch_controls_on_part_zero) {
  Patch p = splitPatch();
  addModule(p, "controls1", "io.controls");
  addModule(p, "controls2", "io.controls", "note2");
  addModule(p, "last1", "io.lastnote");
  addModule(p, "last2", "io.lastnote", "note2");
  for (const auto* id : {"controls1", "controls2"}) p.find(id)->outputAmounts["mod"] = 1;
  for (const auto* id : {"last1", "last2"}) p.find(id)->outputAmounts = {{"pitch", 1}, {"gate", 1}};
  Engine e;
  e.loadPatch(p);
  live(e, m2ControlChange(1, 1, 0xFFFFFFFF));
  live(e, m2ControlChange(1, 24, 0xFFFFFFFF));
  live(e, m2Controller(false, 1, 1, 0, 0xFFFFFFFF));
  live(e, m2ProgramChange(1, 5));
  live(e, m2NoteOn(1, 72, 0xC000));
  Block block;
  block.run(e);
  CHECK(e.outputMean("controls1", 0) == 0.f);
  CHECK(e.outputMean("controls2", 0) == 1.f);
  CHECK(e.outputMean("last1", 1) == 0.f);
  CHECK(e.outputMean("last2", 0) == 1.f && e.outputMean("last2", 1) == 1.f);
  CHECK(e.macroPage() == 0 && e.macro(0) == 0.f);
  EngineEvent event;
  CHECK(!e.popEvent(event));
  live(e, m2ProgramChange(0, 8));
  block.run(e);
  CHECK(e.popEvent(event) && event.type == EventType::ProgramChange && event.value == 8);
}

TEST(parts_lane_budget_and_stealing_stay_in_part_slices) {
  Patch p = splitPatch(8);
  CHECK(p.lanes() == 16);
  Engine e;
  e.loadPatch(p);
  Block block;
  live(e, m2NoteOn(1, 80, 0xC000));
  for (int note = 60; note < 69; ++note) live(e, m2NoteOn(0, uint8_t(note), 0xC000));
  block.run(e);
  CHECK(e.gatedLanes() == 0x1FFu);
  CHECK(e.laneView(0).note == 68 && e.laneView(8).note == 80);

  p.addNoteIn(0, 200);
  CHECK(p.lanes() == 16);
  e.loadPatch(p);
  for (int ch = 0; ch < 3; ++ch)
    for (int note = 60; note < 68; ++note) live(e, m2NoteOn(uint8_t(ch), uint8_t(note + ch * 10), 0xC000));
  block.run(e);
  CHECK(e.gatedLanes() == 0xFFFFu);
  CHECK(e.activeVoices() == 16);
  for (int lane = 0; lane < 16; ++lane) {
    const int ch = lane < 5 ? 0 : lane < 10 ? 1 : 2;
    CHECK(e.laneView(lane).note >= 60 + ch * 10 && e.laneView(lane).note < 68 + ch * 10);
  }
}

TEST(parts_mono_stack_is_independent_of_poly_voices) {
  Patch p = splitPatch();
  p.find("note2")->params["mode"] = 2;
  Engine e;
  e.loadPatch(p);
  Block block;
  live(e, m2NoteOn(0, 60, 0xC000));
  live(e, m2NoteOn(1, 67, 0xC000));
  live(e, m2NoteOn(0, 62, 0xC000));
  live(e, m2NoteOn(1, 69, 0xC000));
  block.run(e);
  CHECK(e.gatedLanes() == 7u && e.laneView(2).note == 69);
  live(e, m2NoteOff(1, 69));
  block.run(e);
  CHECK(e.gatedLanes() == 7u && e.laneView(2).note == 67);
  live(e, m2ControlChange(1, 123, 0));
  block.run(e);
  CHECK(e.gatedLanes() == 3u);
  CHECK(e.laneView(0).note == 60 && e.laneView(1).note == 62);
}

TEST(parts_fixed_channel_uses_standard_bend_even_with_mpe_profile) {
  Patch p = splitPatch();
  p.find("note1")->params["channel"] = 0;
  Engine e;
  e.loadPatch(p);
  e.command({CommandType::SetMpe, 1});
  live(e, m2PitchBend(1, 0xFFFFFFFF));
  live(e, m2NoteOn(1, 60, 0xC000));
  Block block;
  block.run(e);
  CHECK(e.gatedLanes() == 5u);
  CHECK(std::abs(e.laneView(0).pitchVoct - 4.f) < 1e-5f);
  CHECK(std::abs(e.laneView(2).pitchVoct - 2.f / 12.f) < 1e-5f);
}

TEST(parts_cross_part_audio_cable_reads_mix_in_each_destination_lane) {
  Patch p = splitPatch();
  addModule(p, "osc", "osc.basic");
  addModule(p, "filter", "filt.onepole", "note2");
  addModule(p, "out", "io.out");
  CHECK(p.wireNoteInputs("osc") > 0);
  cable(p, "osc", "out", "filter", "in");
  cable(p, "filter", "lp", "out", "l");
  Engine cross, reference;
  cross.loadPatch(p);
  p.find("filter")->global = true;  // A voice-to-global cable supplies the reference sum.
  reference.loadPatch(p);
  for (auto* e : {&cross, &reference}) {
    live(*e, m2NoteOn(0, 60, 0xC000));
    live(*e, m2NoteOn(0, 67, 0xC000));
    live(*e, m2NoteOn(1, 72, 0xC000));
    live(*e, m2NoteOn(1, 76, 0xC000));
  }
  Block actual, expected;
  actual.run(cross, 9);
  expected.run(reference, 9);
  CHECK(std::abs(reference.outputMean("filter", 0)) > 1e-3f);
  for (int lane : {2, 3})
    CHECK(cross.laneOutput("filter", 0, lane) == reference.outputMean("filter", 0));
  CHECK(cross.laneOutput("filter", 0, 0) == 0.f);
}

TEST(parts_cross_part_pitch_and_mod_use_focus_and_global_mod_averages_source) {
  Patch p = splitPatch();
  addModule(p, "pitch", "util.cv", "note2");
  addModule(p, "voice_mod", "util.cv", "note2");
  addModule(p, "global_mod", "util.cv", "note2", true);
  for (const auto* id : {"pitch", "voice_mod", "global_mod"}) p.find(id)->outputAmounts["out"] = 1;
  cable(p, "note1", "pitch", "pitch", "in");
  for (const auto* target : {"voice_mod", "global_mod"})
    p.mods.push_back({{"note1", "pitch"}, {target, "offset"}, 0.125f});
  p.enableConnectedAmounts();
  Engine e;
  e.loadPatch(p);
  live(e, m2NoteOn(0, 72, 0xC000));
  live(e, m2NoteOn(0, 84, 0xC000));
  live(e, m2NoteOn(1, 60, 0xC000));
  live(e, m2NoteOn(1, 67, 0xC000));
  Block block;
  block.run(e);
  const auto checkVoice = [&](float value) {
    for (int lane : {2, 3}) {
      CHECK(e.laneOutput("pitch", 0, lane) == value);
      CHECK(e.laneOutput("voice_mod", 0, lane) == value);
    }
  };
  checkVoice(2.f);
  CHECK(e.outputMean("global_mod", 0) == 1.5f);
  live(e, m2NoteOff(0, 84));
  block.run(e, 4);
  checkVoice(1.f);  // the older note is still gated
  live(e, m2NoteOff(0, 72));
  block.run(e, 4);
  checkVoice(2.f);  // both tails are active
  live(e, m2ControlChange(0, 120, 0));
  block.run(e, 4);
  checkVoice(0.f);
  CHECK(e.outputMean("global_mod", 0) == 0.f);
}
