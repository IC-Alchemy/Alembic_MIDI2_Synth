#include <algorithm>
#include <array>
#include <cmath>

#include "core/engine.h"
#include "core/patch_layout.h"
#include "host/instrument.h"
#include "rpdsp/DSPFunctions.h"
#include "rpdsp/algorithm.h"
#include "test_main.h"

using namespace alembic;

namespace {

float param(const Patch& p, const std::string& id, const char* key) {
  const auto* m = p.find(id);
  if (!m) return -1.f;
  const auto& d = *findModule(m->type);
  return m->param(d, d.paramIndex(key));
}

bool connected(const Patch& p, const PortRef& from, const PortRef& to) {
  return std::any_of(p.cables.begin(), p.cables.end(), [&](const Cable& c) {
    return c.from == from && c.to == to;
  });
}

Patch partPreset() {
  Patch p;
  p.modules = {{"note1", "io.note", 0, 0, false, {}}, {"osc1", "osc.basic", 0, 0, false, {}},
               {"out1", "io.out", 0, 0, true, {}}, {"macros1", "io.macros", 0, 0, true, {}}};
  p.find("out1")->part = "note1";
  p.cables = {{{"note1", "pitch"}, {"osc1", "pitch"}}, {{"osc1", "out"}, {"out1", "l"}}};
  p.mods.push_back({{"macros1", "m1"}, {"osc1", "fine"}, 0.25f});
  p.enableConnectedAmounts();
  return p;
}

struct AudioBlock {
  std::array<float, kBlock> l{}, r{};
  void run(Engine& e) { e.process(l.data(), r.data(), kBlock); }
  // Continuous parameters glide toward a new value over several blocks, so run
  // enough of them for the glide to finish before checking exact levels.
  void settle(Engine& e) {
    for (int i = 0; i < 64; ++i) run(e);
  }
};

void sendLive(Engine& e, Ump packet) {
  packet.source = 3;
  CHECK(e.sendUmp(packet));
}

}  // namespace

TEST(final_output_registry) {
  CHECK(!findModule("io.out")->singleton);
  const auto* d = findModule("io.final");
  CHECK(d && d->singleton && d->rate == Rate::Global);
  if (!d) return;
  CHECK(kMaxPorts == 16 && kMaxParams == 32);
  CHECK(d->dspInputCount() == 16 && d->inputs.size() == 24 && d->outputs.size() == 2);
  CHECK(d->params.size() == 32 && d->readouts == 12);
  for (int k = 0; k < 8; ++k) {
    const auto n = std::to_string(k + 1);
    CHECK(d->inputIndex("l" + n) == 2 * k && d->inputIndex("r" + n) == 2 * k + 1);
    CHECK(d->inputs[size_t(2 * k)].kind == PortKind::Audio);
    CHECK(d->inputs[size_t(2 * k + 1)].kind == PortKind::Audio);
    CHECK(d->inputIndex("param:lvl" + n) == k + 16);
    CHECK(d->paramIndex("pan" + n) == k + 8 && d->paramIndex("mute" + n) == k + 16);
  }
  CHECK(d->paramIndex("vol") == 24 && d->paramIndex("clip") == 25);
  CHECK(d->paramIndex("comp") == 26 && d->paramIndex("makeup") == 31);
  CHECK(d->params[26].def == 1.f);  // the bus compressor is on by default
}

TEST(final_output_dsp_and_meters) {
  const auto* d = findModule("io.final");
  CHECK(d);
  if (!d) return;
  auto dsp = d->make();
  dsp->prepare(48000);
  std::array<float, kMaxParams> params{};
  for (size_t i = 0; i < d->params.size(); ++i) params[i] = d->params[i].def;
  std::array<std::array<float, kBlock>, kMaxPorts> in{};
  std::array<float, kBlock> l{}, r{};
  ProcessArgs a;
  a.frames = kBlock;
  a.p = params.data();
  for (int k = 0; k < kMaxPorts; ++k) a.in[k] = in[size_t(k)].data();
  a.out[0] = l.data();
  a.out[1] = r.data();
  in[0].fill(0.4f);  // mono, right falls back to left
  in[1].fill(9.f);
  in[2].fill(0.1f);
  in[3].fill(-0.25f);
  a.connected[3] = true;
  in[4].fill(3.f);
  in[14].fill(9.f);  // at the level floor
  for (int k : {0, 2, 4, 14}) a.connected[k] = true;
  params[0] = -6.f;
  params[7] = -60.f;
  params[8] = 0.5f;
  params[9] = -1.f;
  params[18] = 1.f;
  params[24] = 6.f;
  params[25] = 0.f;
  params[26] = 0.f;  // mixing maths: bus compressor off (tested below)
  const float ch1 = 0.4f * rpdsp::dbToGain(-6.f);
  const float vol = rpdsp::dbToGain(6.f);
  const float left = (0.5f * ch1 + 0.1f) * vol;
  const float right = ch1 * vol;
  for (int b = 0; b < 74; ++b) dsp->process(a);
  CHECK(dsp->readout(4) == 0.f);
  dsp->process(a);
  for (int i = 0; i < kBlock; ++i) {
    CHECK(std::abs(l[size_t(i)] - left) < 1e-6f);
    CHECK(std::abs(r[size_t(i)] - right) < 1e-6f);
  }
  CHECK(std::abs(dsp->readout(0) - left) < 1e-5f);
  CHECK(std::abs(dsp->readout(1) - right) < 1e-5f);
  CHECK(std::abs(dsp->readout(2) - left) < 1e-6f);
  CHECK(std::abs(dsp->readout(3) - right) < 1e-6f);
  CHECK(std::abs(dsp->readout(4) - ch1) < 1e-6f);
  CHECK(std::abs(dsp->readout(5) - 0.1f) < 1e-6f);
  CHECK(dsp->readout(6) == 0.f && dsp->readout(11) == 0.f);
  const auto stereo = dsp->mixerPeaks(0);
  CHECK(std::abs(stereo.left - 0.5f * ch1) < 1e-6f);
  CHECK(std::abs(stereo.right - ch1) < 1e-6f);
  CHECK(dsp->mixerPeaks(1).right == 0.f && dsp->mixerPeaks(2).left == 0.f);

  params[25] = 1.f;
  params[24] = 12.f;
  dsp->process(a);  // the volume change glides across this block
  dsp->process(a);
  CHECK(std::abs(l[0] - rpdsp::softClip((0.5f * ch1 + 0.1f) * rpdsp::dbToGain(12.f))) < 1e-6f);
  CHECK(std::abs(r[0] - rpdsp::softClip(ch1 * rpdsp::dbToGain(12.f))) < 1e-6f);
}

// Runs io.final alone on a constant stereo feed into channel 1.
struct FinalRig {
  const ModuleDef* d = findModule("io.final");
  std::unique_ptr<ModuleDsp> dsp = d->make();
  std::array<float, kMaxParams> params{};
  std::array<std::array<float, kBlock>, kMaxPorts> in{};
  std::array<float, kBlock> l{}, r{};
  ProcessArgs a;
  explicit FinalRig(float level) {
    dsp->prepare(48000);
    for (size_t i = 0; i < d->params.size(); ++i) params[i] = d->params[i].def;
    params[size_t(d->paramIndex("clip"))] = 0.f;
    a.frames = kBlock;
    a.p = params.data();
    for (int k = 0; k < kMaxPorts; ++k) a.in[k] = in[size_t(k)].data();
    a.out[0] = l.data();
    a.out[1] = r.data();
    in[0].fill(level);
    in[1].fill(level);
    a.connected[0] = a.connected[1] = true;
  }
  void set(const char* key, float v) { params[size_t(d->paramIndex(key))] = v; }
  // Largest sample-to-sample jump over `blocks` blocks (and the last sample).
  float run(int blocks, float* last = nullptr) {
    float prev = l[kBlock - 1], jump = 0;
    for (int b = 0; b < blocks; ++b) {
      dsp->process(a);
      for (float x : l) {
        jump = std::max(jump, std::abs(x - prev));
        prev = x;
      }
    }
    if (last) *last = prev;
    return jump;
  }
};

TEST(final_output_bus_compressor_tames_a_loud_mix) {
  FinalRig on(0.9f), off(0.9f);
  off.set("comp", 0.f);
  float loud = 0, tamed = 0;
  off.run(200, &loud);
  on.run(200, &tamed);
  CHECK(std::abs(loud - 0.9f) < 1e-6f);
  // -0.9 dBFS into -12 dB threshold, 2:1, 6 dB knee: about 5.5 dB of reduction.
  const float grDb = 20.f * std::log10(loud / tamed);
  CHECK(grDb > 4.5f && grDb < 6.5f);

  FinalRig quiet(0.05f);  // -26 dBFS: far under the knee, untouched
  float q = 0;
  quiet.run(200, &q);
  CHECK(std::abs(q - 0.05f) < 1e-4f);

  // Makeup gain adds on top.
  on.set("makeup", 6.f);
  float lifted = 0;
  on.run(200, &lifted);
  CHECK(std::abs(20.f * std::log10(lifted / tamed) - 6.f) < 0.05f);
}

TEST(final_output_switches_and_faders_glide_without_steps) {
  FinalRig rig(0.9f);
  rig.run(200);
  // Bypassing the compressor fades to the dry mix over one block, not a 5 dB step.
  rig.set("comp", 0.f);
  float last = 0;
  CHECK(rig.run(1, &last) < 0.02f);
  CHECK(std::abs(last - 0.9f) < 1e-6f);
  rig.set("comp", 1.f);
  CHECK(rig.run(1) < 0.02f);
  rig.run(200);
  // Mute and unmute a channel: a ramp to silence and back, ending exactly there.
  rig.set("comp", 0.f);
  rig.run(2);
  rig.set("mute1", 1.f);
  CHECK(rig.run(1, &last) < 0.03f);
  CHECK(last == 0.f);
  rig.set("mute1", 0.f);
  CHECK(rig.run(1, &last) < 0.03f);
  CHECK(std::abs(last - 0.9f) < 1e-6f);
  // A fader jump of 12 dB is spread across the block too.
  rig.set("lvl1", -12.f);
  CHECK(rig.run(1, &last) < 0.03f);
  CHECK(std::abs(last - 0.9f * rpdsp::dbToGain(-12.f)) < 1e-6f);
}

TEST(final_output_engine_master_selection) {
  Patch p;
  p.modules = {{"c1", "util.cv", 0, 0, true, {{"offset", 0.25f}}},
               {"c2", "util.cv", 0, 0, true, {{"offset", -0.125f}}},
               {"out1", "io.out", 0, 0, true, {{"vol", 0.f}, {"clip", 0.f}}}};
  p.cables = {{{"c1", "out"}, {"out1", "l"}}};
  Engine e;
  AudioBlock block;
  const auto check = [&](float expected) {
    p.enableConnectedAmounts();
    e.loadPatch(p);
    block.run(e);
    for (int i = 0; i < kBlock; ++i) CHECK(block.l[size_t(i)] == expected && block.r[size_t(i)] == expected);
  };
  check(0.25f);
  p.modules.push_back({"out2", "io.out", 0, 0, true, {{"vol", 0.f}, {"clip", 0.f}}});
  p.cables.push_back({{"c2", "out"}, {"out2", "l"}});
  check(0.125f);
  p.modules.push_back({"final", "io.final", 0, 0, true, {{"clip", 0.f}, {"pan8", 1.f}, {"comp", 0.f}}});
  p.cables.push_back({{"out2", "l"}, {"final", "l8"}});
  p.cables.push_back({{"out1", "l"}, {"final", "param:lvl8"}});
  p.enableConnectedAmounts();
  e.loadPatch(p);
  block.run(e);
  for (float sample : block.l) CHECK(sample == 0.f);
  for (float sample : block.r)
    CHECK(std::abs(sample - (-0.125f * rpdsp::dbToGain(12.f))) < 1e-6f);
  p.modules.resize(2);
  p.cables.clear();
  check(0.f);
}

TEST(direct_output_fader_balances_and_mutes_stereo) {
  Patch p;
  p.modules = {{"left", "util.cv", 0, 0, true, {{"offset", 0.5f}}},
               {"right", "util.cv", 0, 0, true, {{"offset", -0.25f}}},
               {"out", "io.out", 0, 0, true, {{"vol", 0.f}, {"clip", 0.f}}}};
  p.cables = {{{"left", "out"}, {"out", "l"}}, {{"right", "out"}, {"out", "r"}}};
  p.enableConnectedAmounts();
  Engine e;
  e.loadPatch(p);
  AudioBlock block;
  block.run(e);
  CHECK(block.l.back() == 0.5f && block.r.back() == -0.25f);

  CHECK(e.setParam("out", "pan", 1.f));
  block.settle(e);
  CHECK(block.l.back() == 0.f && block.r.back() == -0.25f);

  CHECK(e.setParam("out", "mute", 1.f));
  block.run(e);
  CHECK(block.l.back() == 0.f && block.r.back() == 0.f);

  CHECK(e.setParam("out", "mute", 0.f));
  CHECK(e.setParam("out", "pan", 0.f));
  CHECK(e.setParam("out", "vol", -60.f));
  block.settle(e);
  CHECK(block.l.back() == 0.f && block.r.back() == 0.f);
}

TEST(mixer_meters_show_overload_before_soft_clip) {
  Patch p;
  p.modules = {{"signal", "util.cv", 0, 0, true, {{"offset", 1.f}}},
               {"out", "io.out", 0, 0, true, {{"vol", 12.f}, {"pan", -1.f}}}};
  p.cables = {{{"signal", "out"}, {"out", "l"}}};
  p.enableConnectedAmounts();
  Engine e;
  e.loadPatch(p);
  AudioBlock block;
  for (int i = 0; i < 75; ++i) block.run(e);
  const auto channel = e.mixerPeaks("out", 0);
  const auto master = e.masterPeaks();
  CHECK(channel.left > 1.f && channel.right == 0.f);
  CHECK(std::abs(master.left - block.l.back()) < 1e-6f && master.right == 0.f);
  CHECK(master.left > 0.f && master.left < 1.f);
}

TEST(master_fader_pan_and_mute_control_the_bus_across_patches) {
  Patch p;
  p.modules = {{"signal", "util.cv", 0, 0, true, {{"offset", 0.5f}}},
               {"out", "io.out", 0, 0, true, {{"vol", 0.f}, {"clip", 0.f}}}};
  p.cables = {{{"signal", "out"}, {"out", "l"}}};
  p.enableConnectedAmounts();
  Engine e;
  e.loadPatch(p);
  AudioBlock block;
  e.setMasterGain(3.f);
  e.setMasterPan(-1.f);
  for (int i = 0; i < 150; ++i) block.run(e);
  CHECK(block.l.back() == 1.5f && block.r.back() == 0.f);
  CHECK(e.masterPeaks().left == 1.5f && e.masterPeaks().right == 0.f);

  e.setMasterMuted(true);
  p.ensureFinalOutput();
  p.finalOutput()->params["comp"] = 0.f;  // fader maths only: bus compressor off
  p.enableConnectedAmounts();
  e.loadPatch(p);
  for (int i = 0; i < 150; ++i) block.run(e);
  CHECK(block.l.back() == 0.f && block.r.back() == 0.f);
  CHECK(e.masterPeaks().left == 0.f && e.masterPeaks().right == 0.f);

  e.setMasterMuted(false);
  block.run(e);
  block.run(e);
  CHECK(std::abs(block.l.back() - 1.f) < 1e-6f && block.r.back() == 0.f);
}

TEST(mixer_channels_follow_occupied_stereo_feeds) {
  Patch p;
  CHECK(p.mixerChannels().empty());
  p.modules = {{"lead", "io.out", 0, 0, true, {}}, {"bass", "io.out", 0, 0, true, {}}};
  auto feeds = p.mixerChannels();
  CHECK(feeds.size() == 2);
  if (feeds.size() == 2) CHECK(feeds[0].module == "lead" && feeds[0].input == -1 && feeds[1].module == "bass");

  p.modules.push_back({"mix", "io.final", 0, 0, true, {}});
  p.cables = {{{"bass", "r"}, {"mix", "r8"}},
              {{"lead", "l"}, {"mix", "l3"}}, {{"lead", "r"}, {"mix", "r3"}},
              {{"lead", "l"}, {"mix", "param:lvl2"}}};
  feeds = p.mixerChannels();
  CHECK(feeds.size() == 2);
  if (feeds.size() == 2) {
    CHECK(feeds[0].module == "mix" && feeds[0].input == 2 && feeds[0].left == "lead" && feeds[0].right == "lead");
    CHECK(feeds[1].module == "mix" && feeds[1].input == 7 && feeds[1].left.empty() && feeds[1].right == "bass");
  }
}

TEST(final_output_engine_sums_in_patch_order) {
  Patch p;
  for (const auto* id : {"out1", "out2", "out3"})
    p.modules.push_back({id, "io.out", 0, 0, true, {{"vol", 0.f}, {"clip", 0.f}}});
  p.modules.push_back({"small", "util.cv", 0, 0, true, {{"offset", 1e-8f}}});
  p.modules.push_back({"positive", "util.cv", 0, 0, true, {{"offset", 0.25f}}});
  p.modules.push_back({"negative", "util.cv", 0, 0, true, {{"offset", -0.25f}}});
  // out3 runs before the other Outputs. Summing it first would round it away.
  p.cables = {{{"small", "out"}, {"out3", "l"}},
              {{"positive", "out"}, {"out1", "l"}},
              {{"negative", "out"}, {"out2", "l"}}};
  p.enableConnectedAmounts();
  Engine e;
  e.loadPatch(p);
  AudioBlock block;
  block.run(e);
  for (int i = 0; i < kBlock; ++i) CHECK(block.l[size_t(i)] == 1e-8f && block.r[size_t(i)] == 1e-8f);
}

TEST(final_output_add_note_in_and_wire_outputs) {
  Patch p = partPreset();
  p.find("out1")->y = 73.f;
  CHECK(p.finalOutput() == nullptr);
  CHECK(!p.addNoteIn(400.f, 0.f).empty());
  const auto* final = p.finalOutput();
  CHECK(final && final->x == 400.f + patchCardWidth(*findModule("io.note")) + 60.f && final->y == 73.f);
  if (!final) return;
  const auto id = final->id;
  CHECK(p.finalChannelOf("out1") == 0);
  CHECK(connected(p, {"out1", "r"}, {id, "r1"}));
  CHECK(!p.addNoteIn(0, 0).empty());
  CHECK(p.finalOutput()->id == id);
  CHECK(std::count_if(p.modules.begin(), p.modules.end(), [](const auto& m) { return m.type == "io.final"; }) == 1);
  p.modules.push_back({"out2", "io.out", 0, 0, true, {}});
  p.modules.push_back({"out3", "io.out", 0, 0, true, {}});
  p.modules.push_back({"meter", "io.analyzer", 0, 0, true, {}});
  p.cables.push_back({{"out3", "l"}, {"meter", "in"}});
  p.cables.push_back({{"out3", "r"}, {id, "r2"}});
  CHECK(p.ensureFinalOutput() == id);
  CHECK(p.finalChannelOf("out2") == 2 && p.finalChannelOf("out3") == -1);
  const auto before = p.toJson().dump();
  CHECK(p.ensureFinalOutput() == id);
  CHECK(p.toJson().dump() == before);
}

TEST(preset_merge_remaps_modules_and_copies_part_settings) {
  Patch p = partPreset();
  p.name = "Base";
  p.category = "Test";
  p.tempo = 92;
  p.glide = 0.25f;
  p.find("note1")->source = "Keys";
  p.find("note1")->params["group"] = 3;
  p.find("macros1")->x = -120.f;
  p.macros[0] = 0.4f;
  float bottom = 0;
  for (const auto& m : p.modules) bottom = std::max(bottom, m.y + patchCardHeight(*findModule(m.type)));

  Patch incoming = partPreset();
  incoming.name = "Added";
  incoming.voiceMode = VoiceMode::Legato;
  incoming.polyphony = 4;
  incoming.bendRange = 12;
  incoming.glide = 0.5f;
  incoming.find("macros1")->params["page"] = 3;
  incoming.macros[24] = 0.75f;
  incoming.macroNames[24] = "Colour";
  const auto result = p.addPreset(incoming);
  CHECK(result.ok && result.problems.empty());
  if (!result.ok) return;
  CHECK(p.name == "Base + Added" && p.category == "Test" && p.tempo == 92);
  CHECK(p.polyphony == 8 && p.voiceMode == VoiceMode::Poly && p.bendRange == 2 && p.glide == 0);
  CHECK(result.firstNoteIn == "note2" && result.channel == 2 && result.finalChannel == 1);
  CHECK(param(p, "note1", "channel") == 1 && param(p, "note2", "group") == 3);
  CHECK(p.find("note2")->source == "Keys");
  CHECK(param(p, "note1", "glide") == 0.25f && param(p, "note2", "glide") == 0.5f);
  CHECK(param(p, "note2", "bend") == 12 && param(p, "note2", "voices") == 4 && param(p, "note2", "mode") == 3);
  CHECK(param(p, "note1", "bend") == 0 && param(p, "note1", "voices") == 0 && param(p, "note1", "mode") == 0);
  CHECK(p.find("osc2")->part == "note2" && p.find("out2")->part == "note2" && p.find("macros2")->part == "note2");
  CHECK(connected(p, {"note2", "pitch"}, {"osc2", "pitch"}));
  CHECK(connected(p, {"osc2", "out"}, {"out2", "l"}));
  CHECK(p.mods.back().from.module == "macros2" && p.mods.back().to.module == "osc2");
  CHECK(param(p, "macros2", "page") == 1 && p.macros[8] == 0.75f && p.macroNames[8] == "Colour");
  CHECK(p.macros[0] == 0.4f);
  CHECK(p.find("note2")->x == -120.f && p.find("note2")->y == bottom + 80.f);
  CHECK(p.finalChannelOf("out1") == 0 && p.finalChannelOf("out2") == 1);
  std::vector<std::string> problems;
  CHECK(Patch::fromJson(Json::parse(p.toJson().dump()), &problems).toJson().dump() == p.toJson().dump());
  CHECK(problems.empty());
}

TEST(preset_merge_flattens_incoming_mixer_channels) {
  Patch p = partPreset();
  const auto destination = p.ensureFinalOutput();
  Patch incoming = partPreset();
  const auto mixer = incoming.ensureFinalOutput();
  incoming.cables[incoming.cables.size() - 2].to.port = "l8";
  incoming.cables.back().to.port = "r8";
  incoming.modules.push_back({"meter1", "io.analyzer", 0, 0, true, {}});
  incoming.cables.push_back({{"out1", "l"}, {"meter1", "in"}});
  incoming.find(mixer)->params = {{"lvl8", -14.f}, {"pan8", -0.25f}, {"mute8", 1.f}};
  incoming.mods.push_back({{"macros1", "m2"}, {mixer, "lvl8"}, -0.5f});
  incoming.find(mixer)->inputAmounts["param:lvl8"] = -0.25f;
  const auto expectedCables = p.cables.size() + incoming.cables.size();
  const auto result = p.addPreset(incoming);
  CHECK(result.ok && result.problems.empty() && result.finalChannel == 1);
  CHECK(p.finalOutput()->id == destination);
  CHECK(std::count_if(p.modules.begin(), p.modules.end(), [](const auto& m) { return m.type == "io.final"; }) == 1);
  CHECK(p.cables.size() == expectedCables);
  CHECK(connected(p, {"out2", "l"}, {"meter1", "in"}));
  CHECK(connected(p, {"out2", "r"}, {destination, "r2"}));
  CHECK(param(p, destination, "lvl2") == -14.f);
  CHECK(param(p, destination, "pan2") == -0.25f);
  CHECK(param(p, destination, "mute2") == 1.f);
  CHECK((p.mods.back().from == PortRef{"macros2", "m2"}));
  CHECK((p.mods.back().to == PortRef{destination, "lvl2"}));
  CHECK(p.finalOutput()->portAmount("param:lvl2", true) == -0.25f);
}

TEST(preset_merge_routes_outputs_with_analyzer_cables_on_repeated_additions) {
  Patch p = partPreset();
  const auto mixer = p.ensureFinalOutput();
  p.cables.push_back({{"out1", "r"}, {mixer, "r3"}});
  Patch incoming = partPreset();
  incoming.modules.push_back({"meter1", "io.analyzer", 0, 0, true, {}});
  incoming.cables.push_back({{"out1", "l"}, {"meter1", "in"}});
  const auto initialCables = p.cables.size();

  const std::array channels{2, 4};
  for (size_t i = 0; i < channels.size(); ++i) {
    const auto output = "out" + std::to_string(i + 2);
    const auto channel = std::to_string(channels[i]);
    const auto result = p.addPreset(incoming);
    CHECK(result.ok && result.problems.empty());
    CHECK(result.finalChannel == channels[i] - 1 && p.finalChannelOf(output) == channels[i] - 1);
    CHECK(connected(p, {output, "l"}, {mixer, "l" + channel}));
    CHECK(connected(p, {output, "r"}, {mixer, "r" + channel}));
    CHECK(connected(p, {output, "l"}, {"meter" + std::to_string(i + 1), "in"}));
  }

  CHECK(connected(p, {"out1", "r"}, {mixer, "r3"}));
  CHECK(connected(p, {"out2", "l"}, {mixer, "l2"}));
  CHECK(connected(p, {"out2", "l"}, {"meter1", "in"}));
  CHECK(p.cables.size() == initialCables + channels.size() * (incoming.cables.size() + 2));
}

TEST(preset_merge_refuses_outputs_with_analyzer_cables_when_mixer_is_full) {
  Patch p = partPreset();
  const auto mixer = p.ensureFinalOutput();
  for (int channel = 2; channel <= Patch::kFinalChannels; ++channel)
    p.cables.push_back({{"out1", "r"}, {mixer, "r" + std::to_string(channel)}});
  Patch incoming = partPreset();
  incoming.modules.push_back({"meter1", "io.analyzer", 0, 0, true, {}});
  incoming.cables.push_back({{"out1", "l"}, {"meter1", "in"}});
  const auto before = p.toJson().dump();

  const auto result = p.addPreset(incoming);
  CHECK(!result.ok && result.error == "Final Output has no free channel");
  CHECK(p.toJson().dump() == before);
}

TEST(preset_merge_preserves_an_incoming_right_only_mixer_route) {
  Patch p = partPreset();
  const auto mixer = p.ensureFinalOutput();
  for (int channel = 2; channel <= Patch::kFinalChannels - 2; ++channel)
    p.cables.push_back({{"out1", "r"}, {mixer, "r" + std::to_string(channel)}});
  Patch incoming = partPreset();
  incoming.ensureFinalOutput();
  incoming.cables.erase(incoming.cables.end() - 2);  // Keep only the right mixer cable.

  const auto expectedCables = p.cables.size() + 2 * incoming.cables.size();
  const auto result = p.addPreset(incoming);
  CHECK(result.ok && result.problems.empty());
  const auto repeated = p.addPreset(incoming);
  CHECK(repeated.ok && repeated.problems.empty());
  CHECK(connected(p, {"out2", "r"}, {mixer, "r7"}));
  CHECK(connected(p, {"out3", "r"}, {mixer, "r8"}));
  CHECK(p.cables.size() == expectedCables);
}

TEST(preset_merge_rewires_output_when_its_mixer_only_connection_is_dropped) {
  Patch p = partPreset();
  Patch incoming = partPreset();
  incoming.ensureFinalOutput();
  incoming.cables.pop_back();
  incoming.cables.back().to.port = "param:lvl8";
  incoming.enableConnectedAmounts();
  const auto result = p.addPreset(incoming);
  CHECK(result.ok && result.problems.size() == 1);
  CHECK(result.finalChannel == 1);
  CHECK(p.finalChannelOf("out2") == 1);
  CHECK(connected(p, {"out2", "r"}, {p.finalOutput()->id, "r2"}));
}

TEST(preset_merge_remaps_later_collisions_and_bakes_full_macro_pages) {
  Patch p = partPreset();
  for (int page = 1; page < kMacroPages; ++page)
    p.modules.push_back({p.uniqueId("macros"), "io.macros", 0, 0, true, {{"page", float(page)}}});
  p.macros[0] = 0.25f;
  p.macroNames[0] = "Original";
  Patch incoming;
  incoming.modules = {{"osc1", "osc.basic", 0, 0, false, {}}, {"osc2", "osc.basic", 0, 0, false, {}},
                      {"out1", "io.out", 0, 0, true, {}}, {"macros1", "io.macros", 0, 0, true, {}}};
  incoming.cables = {{{"osc1", "out"}, {"out1", "l"}}, {{"osc2", "out"}, {"out1", "r"}}};
  incoming.find("macros1")->params["page"] = 2;
  incoming.macros[16] = 0.75f;
  incoming.macros[17] = 0.5f;
  incoming.macroNames[16] = "Incoming";
  incoming.find("osc2")->params["fine"] = 90.f;
  incoming.mods = {{{"macros1", "m1"}, {"osc1", "fine"}, 0.25f},
                   {{"macros1", "m2"}, {"osc1", "fine"}, -0.1f},
                   {{"macros1", "m1"}, {"osc2", "fine"}, 0.25f}};
  const auto result = p.addPreset(incoming);
  CHECK(result.ok && result.problems.empty() && result.firstNoteIn.empty() && result.channel == 0);
  CHECK(connected(p, {"osc2", "out"}, {"out2", "l"}));
  CHECK(connected(p, {"osc3", "out"}, {"out2", "r"}));
  CHECK(p.find("osc2")->part.empty() && p.find("out2")->part.empty());
  CHECK(!p.find("macros5"));
  const auto& osc = *findModule("osc.basic");
  const auto& fine = osc.params[size_t(osc.paramIndex("fine"))];
  CHECK(std::abs(param(p, "osc2", "fine") - fine.fromNorm(fine.toNorm(fine.def) + 0.1375f)) < 1e-5f);
  CHECK(param(p, "osc3", "fine") == fine.max);
  CHECK(p.mods.size() == 1 && p.mods.front().from.module == "macros1");
  CHECK(p.macros[0] == 0.25f && p.macroNames[0] == "Original");
}

TEST(preset_merge_keeps_an_overflow_macro_with_output_cables) {
  Patch p = partPreset();
  for (int page = 1; page < kMacroPages; ++page)
    p.modules.push_back({p.uniqueId("macros"), "io.macros", 0, 0, true, {{"page", float(page)}}});
  Patch incoming = partPreset();
  incoming.find("macros1")->params["page"] = 1.f;
  incoming.macros[8] = 1.f;
  incoming.cables.push_back({{"macros1", "m1"}, {"out1", "r"}});
  const auto result = p.addPreset(incoming);
  CHECK(result.ok);
  CHECK(result.problems.size() == 1 && result.problems.front().find("macros5") != std::string::npos);
  CHECK(param(p, "macros5", "page") == 0.f);
  CHECK(connected(p, {"macros5", "m1"}, {"out2", "r"}));
  CHECK(p.mods.size() == 1 && p.mods.front().from.module == "macros1");
  const auto& osc = *findModule("osc.basic");
  const auto& fine = osc.params[size_t(osc.paramIndex("fine"))];
  CHECK(param(p, "osc2", "fine") == fine.fromNorm(fine.toNorm(fine.def) + 0.25f));
}

TEST(preset_merge_capacity_refusals_and_empty_copy) {
  Patch p = partPreset();
  for (int i = 1; i < Patch::kMaxNoteIns; ++i) p.addNoteIn(0, 0);
  const Patch incoming = partPreset();
  auto before = p.toJson().dump();
  auto result = p.addPreset(incoming);
  CHECK(!result.ok && result.error == "A patch holds at most 8 Note Ins");
  CHECK(p.toJson().dump() == before);

  p = partPreset();
  for (int i = 1; i < Patch::kFinalChannels; ++i)
    p.modules.push_back({p.uniqueId("out"), "io.out", 0, 0, true, {}});
  before = p.toJson().dump();
  result = p.addPreset(incoming);
  CHECK(!result.ok && result.error == "Final Output has no free channel");
  CHECK(p.toJson().dump() == before);
  p.ensureFinalOutput();
  before = p.toJson().dump();
  Patch withFinal = incoming;
  withFinal.ensureFinalOutput();
  result = p.addPreset(withFinal);
  CHECK(!result.ok && result.error == "Final Output has no free channel");
  CHECK(p.toJson().dump() == before);

  Patch empty;
  empty.name = "Empty";
  result = empty.addPreset(withFinal);
  CHECK(result.ok && result.firstNoteIn == "note1" && result.channel == 0 && result.finalChannel == 0);
  CHECK(empty.toJson().dump() == withFinal.toJson().dump());
}

TEST(preset_merge_host_commits_factory_patch_and_syncs_filled_pages) {
  Instrument inst;
  CHECK(inst.loadProgram(0));
  AudioBlock block;
  block.run(inst.engine());
  const auto& bank = inst.presets();
  int index = 1;
  for (; index < bank.size(); ++index) {
    const auto& p = bank.at(index).patch;
    if (std::any_of(p.modules.begin(), p.modules.end(), [](const auto& m) { return m.type == "io.macros"; })) break;
  }
  CHECK(index < bank.size());
  if (index == bank.size()) return;
  inst.setMacro(0, 0.75f);
  inst.setMacro(8, 0.99f);
  block.run(inst.engine());
  CHECK(inst.channelList().size() == 1);
  const auto result = inst.addPreset(index);
  CHECK(result.ok && result.problems.empty());
  CHECK(inst.program() == 0 && inst.channelList().size() == 2);
  block.run(inst.engine());
  CHECK(inst.engine().macro(0) == 0.75f);
  CHECK(inst.engine().macro(8) == inst.engine().patch().macros[8] && inst.engine().macro(8) != 0.99f);
  const auto bad = inst.addPreset(-1);
  CHECK(!bad.ok && bad.error == "No such preset");
}

TEST(parts_glide_uses_override_and_patch_command) {
  Patch p;
  p.polyphony = 2;
  p.glide = 0.5f;
  p.addNoteIn(0, 0);
  const auto second = p.addNoteIn(0, 0);
  p.find(second)->params["glide"] = 1.f;
  Engine e;
  e.loadPatch(p);
  AudioBlock block;
  sendLive(e, m2NoteOn(0, 72, 0xC000));
  sendLive(e, m2NoteOn(1, 72, 0xC000));
  block.run(e);
  CHECK(e.laneView(0).pitchVoct > e.laneView(2).pitchVoct);
  CHECK(e.laneView(2).pitchVoct > 0.f);
  CHECK(e.command({CommandType::SetGlide, 0, 0.f}));
  sendLive(e, m2NoteOn(0, 84, 0xC000));
  sendLive(e, m2NoteOn(1, 84, 0xC000));
  block.run(e);
  CHECK(e.laneView(1).pitchVoct == 2.f);
  CHECK(e.laneView(3).pitchVoct > 0.f && e.laneView(3).pitchVoct < 0.03f);
}

TEST(parts_bend_range_uses_override_and_independent_rpn) {
  Patch p;
  p.polyphony = 1;
  p.bendRange = 3;
  p.addNoteIn(0, 0);
  const auto second = p.addNoteIn(0, 0);
  p.find(second)->params["bend"] = 12;
  Engine e;
  e.loadPatch(p);
  AudioBlock block;
  for (uint8_t ch : {0, 1}) {
    sendLive(e, m2PitchBend(ch, 0xFFFFFFFF));
    sendLive(e, m2NoteOn(ch, 60, 0xC000));
  }
  block.run(e);
  CHECK(std::abs(e.laneView(0).pitchVoct - 0.25f) < 1e-5f);
  CHECK(std::abs(e.laneView(1).pitchVoct - 1.f) < 1e-5f);
  sendLive(e, m2Controller(true, 1, 0, 0, 6u << 25));
  for (int i = 0; i < 10; ++i) block.run(e);
  CHECK(std::abs(e.laneView(0).pitchVoct - 0.25f) < 1e-5f);
  CHECK(std::abs(e.laneView(1).pitchVoct - 0.5f) < 1e-5f);
  CHECK(e.command({CommandType::SetBendRange, 0, 9.f}));
  for (int i = 0; i < 10; ++i) block.run(e);
  CHECK(std::abs(e.laneView(0).pitchVoct - 0.75f) < 1e-5f);
  CHECK(std::abs(e.laneView(1).pitchVoct - 0.5f) < 1e-5f);
}
