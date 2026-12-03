// Factory presets: the set and its order, a clean load, a sensible amount of
// sound from a chord, and every voice freed. Also presets merged into one
// patch as parts (the top bar "+"), and Rhythm Sequencer masks on the
// transport grid.

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <set>
#include <string>
#include <vector>

#include "core/engine.h"
#include "host/preset_builder.h"
#include "host/presets.h"
#include "rpdsp/transport.h"
#include "test_main.h"

using namespace alembic;

namespace {
constexpr const char* kPressurePads = "Pressure Pads";

// Merges factory presets into one patch the way the top bar "+" does
// (Patch::addPreset): each becomes a part with its own Note In and Output.
Patch mergePresets(std::initializer_list<const char*> names) {
  const auto presets = factoryPatches();
  Patch p;
  for (const char* name : names) {
    const auto source = std::find_if(presets.begin(), presets.end(), [&](const Patch& c) { return c.name == name; });
    CHECK_MSG(source != presets.end(), "no preset %s", name);
    if (source == presets.end()) continue;
    const auto merged = p.addPreset(*source);
    CHECK_MSG(merged.ok, "%s: %s", name, merged.error.c_str());
    for (const auto& s : merged.problems) CHECK_MSG(false, "%s: %s", name, s.c_str());
  }
  return p;
}

const PatchModule* partOutput(const Patch& p, const std::string& part) {
  for (const auto& m : p.modules)
    if (m.type == "io.out" && p.partOf(m) == part) return &m;
  return nullptr;
}
}  // namespace

TEST(presets_load_cleanly_in_factory_order) {
  const auto problems = factoryPatchProblems();
  for (const auto& p : problems) CHECK_MSG(false, "%s", p.c_str());
  const std::vector<std::string> expected = {"Funk Clav",     "Echo Pluck",       "Tape Memory",    "Opal Strata",
                                             "Antenna Choir", "Velvet Orbit",     "Copper Rain",    "Icebound Signal",
                                             "Ash Breathing", "Paper Satellites", "Umbra Tide"};
  std::vector<std::string> names;
  for (const auto& p : factoryPatches()) {
    names.push_back(p.name);
    // Round trip through JSON changes nothing.
    std::vector<std::string> pr;
    const Patch q = Patch::fromJson(p.toJson(), &pr);
    CHECK_MSG(pr.empty(), "%s: round trip dropped %zu", p.name.c_str(), pr.size());
    CHECK(q.toJson().dump() == p.toJson().dump());
  }
  CHECK(names == expected);
}

TEST(presets_play_a_chord_and_release) {
  for (const auto& patch : factoryPatches()) {
    Engine e;
    e.prepare(48000, 256);
    e.loadPatch(patch);
    std::vector<float> l(256), r(256);
    double peak = 0, sum = 0;
    size_t count = 0;
    bool finite = true;
    auto run = [&](double seconds) {
      for (int b = 0; b < int(seconds * 48000 / 256); ++b) {
        e.process(l.data(), r.data(), 256);
        for (int i = 0; i < 256; ++i) {
          if (!std::isfinite(l[size_t(i)]) || !std::isfinite(r[size_t(i)])) finite = false;
          peak = std::max(peak, double(std::max(std::fabs(l[size_t(i)]), std::fabs(r[size_t(i)]))));
          sum += double(l[size_t(i)]) * l[size_t(i)];
          ++count;
        }
      }
    };
    run(0.05);
    for (int n : {48, 55, 60, 64}) {
      e.sendUmp(m2NoteOn(0, uint8_t(n), 50000));
      if (patch.category == kPressurePads) e.sendUmp(m2PolyPressure(0, uint8_t(n), 0xffffffffu));
    }
    run(1.5);
    const double rms = std::sqrt(sum / double(count));
    for (int n : {48, 55, 60, 64}) e.sendUmp(m2NoteOff(0, uint8_t(n)));
    run(20);
    CHECK_MSG(finite, "%s: non-finite output", patch.name.c_str());
    CHECK_MSG(peak > 0.02 && peak < 1.6, "%s: peak %.4f", patch.name.c_str(), peak);
    CHECK_MSG(rms > 0.003, "%s: rms %.5f", patch.name.c_str(), rms);
    if (patch.voiceMode != VoiceMode::Drone)
      CHECK_MSG(e.activeVoices() == 0, "%s: %d voices still active", patch.name.c_str(), e.activeVoices());
    std::printf("     %-18s peak %.3f rms %.4f cpu %.3f\n", patch.name.c_str(), peak, rms, e.cpuPeak());
  }
}

TEST(pressure_pads_gate_each_note_and_open_three_delay_clouds) {
  int pads = 0;
  int pressureDelays = 0;
  for (const auto& patch : factoryPatches()) {
    if (patch.category != kPressurePads) continue;
    ++pads;
    CHECK(patch.voiceMode == VoiceMode::Poly && patch.lanes() == 8);

    Engine e;
    constexpr int chunk = 256;
    e.prepare(48000, chunk);
    e.loadPatch(patch);
    std::array<float, chunk> l{}, r{};
    auto render = [&](int blocks) {
      float peak = 0.f;
      for (int block = 0; block < blocks; ++block) {
        e.process(l.data(), r.data(), chunk);
        for (int i = 0; i < chunk; ++i)
          peak = std::max({peak, std::abs(l[size_t(i)]), std::abs(r[size_t(i)])});
      }
      return peak;
    };
    auto send = [&](Ump packet) {
      packet.source = 3;
      CHECK(e.sendUmp(packet));
    };
    send(m2NoteOn(0, 60, 0xffffu));
    send(m2NoteOn(0, 67, 0xffffu));
    CHECK_MSG(render(20) == 0.f, "%s: note-on leaked through", patch.name.c_str());
    send(m2PolyPressure(0, 60, 0x40000000u));
    send(m2PolyPressure(0, 67, 0x20000000u));
    CHECK_MSG(render(180) == 0.f, "%s: 25%% pressure leaked through", patch.name.c_str());

    const auto* delay = patch.find("delay");
    CHECK(delay && patch.find("verb"));
    if (!delay) continue;
    const auto* delayDef = findModule(delay->type);
    const int fb = delayDef->paramIndex("fb");
    const int mix = delayDef->paramIndex("mix");
    const float baseFb = e.paramModulated("delay", fb);
    const float baseMix = e.paramModulated("delay", mix);

    // The older held note drives the shared delay even while the newer note stays closed.
    const int quietLane = e.focusLane();
    send(m2PolyPressure(0, 60, 0x80000000u));
    CHECK_MSG(render(180) > 0.005f, "%s: no swell at 50%% pressure", patch.name.c_str());
    CHECK(e.laneOutput("pressure", 0, quietLane) == 0.f);
    send(m2PolyPressure(0, 60, 0xffffffffu));
    CHECK_MSG(render(80) > 0.02f, "%s: no swell at full pressure", patch.name.c_str());
    CHECK(e.laneOutput("pressure", 0, quietLane) == 0.f);
    const bool pressureDelay = std::isfinite(baseFb) || std::isfinite(baseMix);
    if (pressureDelay) {
      ++pressureDelays;
      CHECK(e.paramModulated("delay", fb) > baseFb);
      CHECK(e.paramModulated("delay", mix) > baseMix);
    }

    send(m2PolyPressure(0, 60, 0x40000000u));
    send(m2PolyPressure(0, 67, 0xffffffffu));
    render(40);
    CHECK(e.laneOutput("pressure", 0, quietLane) > 0.99f);
    for (int lane = 0; lane < patch.lanes(); ++lane)
      if (e.laneView(lane).note == 60) CHECK(e.laneOutput("pressure", 0, lane) == 0.f);

    send(m2NoteOff(0, 60));
    send(m2NoteOff(0, 67));
    render(480);
    CHECK(e.activeVoices() == 0);
    CHECK_MSG(render(40) > 1e-5f, "%s: missing effect tail", patch.name.c_str());
    if (pressureDelay) {
      CHECK(std::abs(e.paramModulated("delay", fb) - baseFb) < 1e-5f);
      CHECK(std::abs(e.paramModulated("delay", mix) - baseMix) < 1e-5f);
    }
  }
  CHECK(pads == 8);
  CHECK(pressureDelays == 3);
}

// Two Rhythm Sequencers with custom masks summed into one phrase: quarter-note
// gates on beats 1, 2 and 4, and sixteenths filling beat 3.
TEST(rhythm_sequencer_masks_stay_on_the_transport_grid) {
  using rpdsp::transport::Division;
  presetdetail::problemLog().clear();
  const Patch phrase = presetdetail::B("Rhythm Phrase", "Test")
                           .poly(1)
                           .mode(VoiceMode::Mono)
                           .tempo(140.f)
                           .m("womps", "seq.gates",
                              {{"div", float(Division::Quarter)}, {"steps", 4.f}, {"mask", float(0xB)}, {"custom", 1.f}, {"len", 0.82f}})
                           .m("chatter", "seq.gates",
                              {{"div", float(Division::Sixteenth)}, {"steps", 16.f}, {"mask", float(0x0F00)}, {"custom", 1.f},
                               {"len", 0.70f}})
                           .m("phrase", "util.mix")
                           .m("osc", "osc.basic")
                           .m("amp", "util.vca")
                           .m("voice", "io.voice")
                           .c("womps.gate", "phrase.a")
                           .c("chatter.gate", "phrase.b")
                           .c("osc.out", "amp.in")
                           .c("phrase.out", "amp.cv")
                           .c("amp.out", "voice.in")
                           .out("voice", {})
                           .done();
  for (const auto& p : presetdetail::problemLog()) CHECK_MSG(false, "%s", p.c_str());
  constexpr std::array<bool, 16> expected{
      true, true, true, false, true, true, true, false, true, true, true, true, true, true, true, false};
  constexpr int block = 64;
  for (float tempo : {96.f, 140.f}) {
    Patch patch = phrase;
    patch.tempo = tempo;
    Engine e;
    e.prepare(48000, block);
    e.loadPatch(patch);
    std::array<float, block> l{}, r{};
    CHECK(e.sendUmp(m2NoteOn(0, 36, 45000)));
    for (size_t step = 0; step < expected.size(); ++step) {
      const double middle = (double(step) + 0.5) / 4.0;
      for (int b = 0; b < 480 && e.beatPosition() < middle; ++b) e.process(l.data(), r.data(), block);
      CHECK(e.beatPosition() >= middle);
      const float gate = e.laneOutput("phrase", 0, 0);
      CHECK_MSG((gate > 0.5f) == expected[step], "%.0f BPM step %zu: gate %.3f", tempo, step, gate);
    }
  }
}

TEST(added_presets_become_parts_with_their_own_channels_and_mixer_inputs) {
  const Patch p = mergePresets({"Funk Clav", "Echo Pluck", "Tape Memory", "Copper Rain"});
  const auto& note = *findModule("io.note");
  const auto& mixer = *findModule("io.final");
  const auto roles = p.noteIns();
  CHECK(roles.size() == 4);
  const auto* final = p.finalOutput();
  CHECK(final && final->param(mixer, mixer.paramIndex("clip")) == 1.f);
  if (!final) return;
  for (size_t k = 0; k < roles.size(); ++k) {
    const auto* input = p.find(roles[k]);
    CHECK(input && input->type == "io.note");
    if (input) CHECK(input->param(note, note.paramIndex("channel")) == float(k + 1));
    const auto* output = partOutput(p, roles[k]);
    CHECK_MSG(output, "part %s has no Output", roles[k].c_str());
    if (output) CHECK(p.finalChannelOf(output->id) == int(k));
  }
  for (const auto& m : p.modules)
    if (m.type == "io.out") CHECK(p.finalChannelOf(m.id) >= 0);
  Patch copy = p;
  for (const auto& s : copy.sanitize()) CHECK_MSG(false, "%s", s.c_str());
}

TEST(added_presets_sound_on_each_part_with_master_headroom) {
  Patch patch = mergePresets({"Funk Clav", "Echo Pluck", "Tape Memory", "Copper Rain"});
  const auto* final = patch.finalOutput();
  CHECK(final != nullptr);
  if (!final) return;
  const auto roles = patch.noteIns();
  const auto& note = *findModule("io.note");
  // Share the lanes out evenly between the parts.
  const int share = kMaxLanes / int(roles.size());
  for (const auto& role : roles) patch.find(role)->params["voices"] = float(share);
  CHECK(share * int(roles.size()) <= kMaxLanes);
  std::set<int> channels;
  for (const auto& role : roles) channels.insert(int(patch.find(role)->param(note, note.paramIndex("channel"))) - 1);
  CHECK(channels.size() == roles.size());
  auto audition = [&](const std::set<int>& playing) {
    Engine e;
    constexpr int chunk = 256;
    e.prepare(48000, chunk);
    e.loadPatch(patch);
    std::array<float, chunk> l{}, r{};
    std::array<float, Patch::kFinalChannels> peaks{};
    float master = 0.f;
    bool finite = true;
    auto run = [&](int frames) {
      for (int done = 0; done < frames;) {
        const int n = std::min(chunk, frames - done);
        e.process(l.data(), r.data(), n);
        for (int i = 0; i < n; ++i) {
          finite = finite && std::isfinite(l[size_t(i)]) && std::isfinite(r[size_t(i)]);
          master = std::max({master, std::abs(l[size_t(i)]), std::abs(r[size_t(i)])});
        }
        for (size_t k = 0; k < roles.size(); ++k) peaks[k] = std::max(peaks[k], e.readout(final->id, 4 + int(k)));
        done += n;
      }
    };
    auto send = [&](Ump packet) {
      packet.source = 3;
      CHECK(e.sendUmp(packet));
    };
    run(960);
    for (int n : {48, 55, 60, 64})
      for (int ch : playing) {
        send(m2NoteOn(uint8_t(ch), uint8_t(n), 49151));
        send(m2PolyPressure(uint8_t(ch), uint8_t(n), 0xc0000000u));  // opens the pressure pad
      }
    run(96000);
    for (int n : {48, 55, 60, 64})
      for (int ch : playing) send(m2NoteOff(uint8_t(ch), uint8_t(n)));
    run(144000);
    CHECK(finite);
    return std::make_pair(master, peaks);
  };
  for (int channel : channels) {
    const auto solo = audition({channel});
    for (size_t k = 0; k < roles.size(); ++k) {
      const auto* input = patch.find(roles[k]);
      const bool playing = input->param(note, note.paramIndex("channel")) == float(channel + 1);
      if (playing) CHECK_MSG(solo.second[k] > 0.f, "%s is silent", input->id.c_str());
      else CHECK_MSG(solo.second[k] == 0.f, "%s sounds on channel %d", input->id.c_str(), channel + 1);
    }
  }
  const float peak = audition(channels).first;
  CHECK_MSG(peak <= 0.89f, "master peak %.4f", peak);
}
