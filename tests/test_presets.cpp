// Factory presets: they load cleanly, cover every module type,
// make a sensible amount of sound from a chord, and free their voices.

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <set>
#include <vector>

#include "core/engine.h"
#include "host/presets.h"
#include "test_main.h"

using namespace alembic;

namespace {
constexpr const char* kPressurePads = "Pressure Pads";
constexpr const char* kFutureBass = "Future Bass";
constexpr const char* kDual = "Dual";
}

TEST(presets_load_cleanly_and_cover_every_module) {
  const auto problems = factoryPatchProblems();
  for (const auto& p : problems) CHECK_MSG(false, "%s", p.c_str());
  std::set<std::string> used, names;
  for (const auto& p : factoryPatches()) {
    CHECK_MSG(names.insert(p.name).second, "duplicate name %s", p.name.c_str());
    for (const auto& m : p.modules) used.insert(m.type);
    // Round trip through JSON changes nothing.
    std::vector<std::string> pr;
    const Patch q = Patch::fromJson(p.toJson(), &pr);
    CHECK_MSG(pr.empty(), "%s: round trip dropped %zu", p.name.c_str(), pr.size());
    CHECK(q.toJson().dump() == p.toJson().dump());
  }
  for (const auto& d : moduleRegistry())
    CHECK_MSG(used.count(d.type), "no preset uses %s", d.type.c_str());
}

TEST(presets_play_a_chord_and_release) {
  for (const auto& patch : factoryPatches()) {
    if (patch.finalOutput()) continue;  // Multipart patches have their own audition below.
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

TEST(future_bass_keeps_one_voice_and_responds_to_both_midi_controls) {
  constexpr int note = 36;
  constexpr int block = 256;
  int presets = 0;
  std::set<std::pair<std::string, std::string>> velocityTargets;
  for (const auto& patch : factoryPatches()) {
    if (patch.category != kFutureBass) continue;
    ++presets;
    CHECK(patch.polyphony == 1);
    CHECK(patch.voiceMode == VoiceMode::Mono);
    for (const auto& route : patch.mods) {
      if (route.from.module != "note" || route.from.port != "vel") continue;
      const auto* target = patch.find(route.to.module);
      if (target) CHECK(velocityTargets.emplace(target->type, route.to.port).second);
    }

    auto audition = [&](uint16_t velocity, uint32_t pressure) {
      Engine e;
      e.prepare(48000, block);
      e.loadPatch(patch);
      std::array<float, block> l{}, r{};
      e.process(l.data(), r.data(), block);
      CHECK(e.sendUmp(m2NoteOn(0, note, velocity)));
      std::vector<float> sound;
      sound.reserve(288 * block);
      float peak = 0;
      for (int b = 0; b < 384; ++b) {
        if (b == 12) CHECK(e.sendUmp(m2PolyPressure(0, note, 0x0cccccccu)));  // 5%, inside the dead zone
        if (b == 32) CHECK(e.sendUmp(m2PolyPressure(0, note, pressure)));
        e.process(l.data(), r.data(), block);
        if (b == 31) CHECK(e.laneOutput("aftertouch", 0, 0) == 0.f);
        if (b == 32) CHECK(e.laneOutput("aftertouch", 0, 0) < 0.16f);
        if (b == 95 && pressure != 0) CHECK(e.laneOutput("aftertouch", 0, 0) > 0.99f);
        if (b >= 96) sound.insert(sound.end(), l.begin(), l.end());
        for (int i = 0; i < block; ++i) peak = std::max({peak, std::fabs(l[i]), std::fabs(r[i])});
      }
      CHECK_MSG(peak > 0.15f && peak < 0.89f, "%s: bass peak %.4f", patch.name.c_str(), peak);
      CHECK(e.activeVoices() == 1);
      CHECK(e.sendUmp(m2NoteOn(0, note + 7, velocity)));
      e.process(l.data(), r.data(), block);
      CHECK(e.activeVoices() == 1);
      CHECK(e.laneView(0).note == note + 7);
      CHECK(e.sendUmp(m2NoteOff(0, note + 7)));
      e.process(l.data(), r.data(), block);
      CHECK(e.activeVoices() == 1);
      CHECK(e.laneView(0).note == note);
      return sound;
    };
    const auto soft = audition(13107, 0);
    const auto hard = audition(58982, 0);
    const auto pressed = audition(13107, 0xffffffffu);
    auto difference = [](const auto& a, const auto& b) {
      double energy = 0;
      for (size_t i = 0; i < a.size(); ++i) {
        const double delta = double(a[i]) - b[i];
        energy += delta * delta;
      }
      return std::sqrt(energy / double(a.size()));
    };
    const double velocity = difference(soft, hard);
    CHECK_MSG(velocity > 0.01, "%s: velocity difference %.5f RMS", patch.name.c_str(), velocity);
    const double pressure = difference(soft, pressed);
    CHECK_MSG(pressure > 0.01, "%s: pressure difference %.5f RMS", patch.name.c_str(), pressure);
  }
  CHECK(presets == 8);
  CHECK(velocityTargets.size() == 8);
}

TEST(future_bass_jaw_phrase_stays_on_the_transport_grid) {
  const auto presets = factoryPatches();
  const auto jaw = std::find_if(presets.begin(), presets.end(), [](const auto& patch) {
    return patch.name == "Antimatter Jaw";
  });
  CHECK(jaw != presets.end());
  if (jaw == presets.end()) return;
  constexpr std::array<bool, 16> expected{
      true, true, true, false, true, true, true, false, true, true, true, true, true, true, true, false};
  constexpr int block = 64;
  for (float tempo : {96.f, 140.f}) {
    Patch patch = *jaw;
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

TEST(multi_presets_have_the_expected_parts_and_mixer_channels) {
  struct Expected {
    const char* name;
    std::initializer_list<const char*> roles;
    bool layer = false;
  };
  const Expected expected[] = {
      {"Sub & Tines", {"bass", "keys"}},
      {"Brass Section", {"strings", "brass"}},
      {"Acid Garden", {"acid", "garden"}},
      {"Choir Bells", {"choir", "bells"}, true},
      {"Walking Flute", {"walker", "flute"}},
      {"Organ Grinder", {"bass", "organ"}},
      {"Kalimba Wind", {"wind", "kalimba"}},
      {"Silk Harmonica", {"silk", "harmonica"}, true},
      {"Full Band", {"kick", "snare", "hats", "bass", "keys", "strings", "brass", "lead"}},
      {"Chamber Physics", {"nylon", "kalimba", "marimba", "bowed", "harmonica", "flute", "choir", "resonator"}},
      {"Neon Drive", {"kick", "hats", "bass", "saw", "lead", "pad", "arp", "tape"}},
      {"Funk Unit", {"kick", "snare", "hats", "bass", "clav", "organ", "brass", "sub"}},
      {"Ambient Field", {"wind", "prism", "smear", "chime", "formant", "choir", "cathedral", "shimmer"}},
      {"Machine Room", {"pulse", "walker", "sparkle", "clock", "acid", "ring", "perc", "chaos"}},
      {"Pico Orchestra", {"analog", "digital", "bass", "lead", "square", "pad", "perc", "pluck"}},
      {"Strange Attractors", {"garden", "symbiote", "double", "orrery", "prism", "storm", "spectral", "morph"}},
  };
  const auto presets = factoryPatches();
  CHECK(presets.size() == 134);
  if (presets.size() < 90) return;
  const auto& note = *findModule("io.note");
  const auto& mixer = *findModule("io.final");
  size_t index = 74;
  for (const auto& spec : expected) {
    const auto& p = presets[index++];
    const bool combo = spec.roles.size() == 2;
    CHECK_MSG(p.name == spec.name, "expected %s, got %s", spec.name, p.name.c_str());
    CHECK(p.category == (combo ? "Combos" : "Ensembles"));
    const auto roles = p.noteIns();
    CHECK(roles == std::vector<std::string>(spec.roles.begin(), spec.roles.end()));
    const auto* final = p.finalOutput();
    CHECK(final && final->param(mixer, mixer.paramIndex("clip")) == 1.f);
    if (!final) continue;
    int voices = 0, channel = 0;
    for (const auto* role : spec.roles) {
      ++channel;
      const auto* input = p.find(role);
      CHECK(input && input->type == "io.note");
      if (input && input->type == "io.note") {
        CHECK(input->param(note, note.paramIndex("channel")) == (spec.layer ? 1 : channel));
        const int count = int(input->param(note, note.paramIndex("voices")));
        CHECK(count > 0);
        voices += count;
      }
      const auto* output = p.find(std::string(role) + "_out");
      CHECK(output && output->type == "io.out" && p.partOf(*output) == role);
      if (output) CHECK(p.finalChannelOf(output->id) == channel - 1);
    }
    CHECK(voices <= kMaxLanes);
    for (const auto& m : p.modules)
      if (m.type == "io.out") CHECK(p.finalChannelOf(m.id) >= 0);
  }
}

TEST(multi_presets_sound_on_each_part_with_master_headroom) {
  for (const auto& patch : factoryPatches()) {
    const auto* final = patch.finalOutput();
    if (!final) continue;
    const auto roles = patch.noteIns();
    const auto& note = *findModule("io.note");
    std::set<int> channels;
    for (const auto& role : roles) channels.insert(int(patch.find(role)->param(note, note.paramIndex("channel"))) - 1);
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
          for (size_t k = 0; k < roles.size(); ++k)
            peaks[k] = std::max(peaks[k], e.readout(final->id, 4 + int(k)));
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
          // A dual preset's pad is silent until pressed hard.
          if (patch.category == kDual) send(m2PolyPressure(uint8_t(ch), uint8_t(n), 0xffffffffu));
        }
      run(96000);
      for (int n : {48, 55, 60, 64})
        for (int ch : playing) send(m2NoteOff(uint8_t(ch), uint8_t(n)));
      run(144000);
      CHECK_MSG(finite, "%s: non-finite output", patch.name.c_str());
      return std::make_pair(master, peaks);
    };
    for (int channel : channels) {
      const auto solo = audition({channel});
      for (size_t k = 0; k < roles.size(); ++k) {
        const auto* input = patch.find(roles[k]);
        if (input->param(note, note.paramIndex("channel")) == channel + 1)
          CHECK_MSG(solo.second[k] > 0.f, "%s: %s is silent", patch.name.c_str(), input->id.c_str());
      }
    }
    const float peak = audition(channels).first;
    CHECK_MSG(peak <= 0.89f, "%s: master peak %.4f", patch.name.c_str(), peak);
  }
}

TEST(dual_presets_split_a_pressure_pad_and_a_velocity_lead) {
  const auto presets = factoryPatches();
  const auto& note = *findModule("io.note");
  int duals = 0;
  for (size_t index = 0; index < presets.size(); ++index) {
    const auto& patch = presets[index];
    if (patch.category != kDual) continue;
    ++duals;
    CHECK_MSG(index >= 107, "%s moved an earlier program number", patch.name.c_str());
    CHECK(patch.noteIns() == std::vector<std::string>({"pad", "lead"}));
    const auto* pad = patch.find("pad");
    const auto* lead = patch.find("lead");
    const auto* final = patch.finalOutput();
    CHECK(pad && lead && final);
    if (!pad || !lead || !final) continue;
    CHECK(pad->param(note, note.paramIndex("channel")) == 1.f);
    CHECK(lead->param(note, note.paramIndex("channel")) == 2.f);
    CHECK(pad->param(note, note.paramIndex("voices")) + lead->param(note, note.paramIndex("voices")) <= kMaxLanes);
    // Every filter on both sides is the Moog ladder.
    int ladders = 0;
    for (const auto& m : patch.modules) {
      CHECK_MSG(m.type.rfind("filt.", 0) != 0 || m.type == "filt.moog", "%s: %s", patch.name.c_str(), m.type.c_str());
      ladders += m.type == "filt.moog";
    }
    CHECK(ladders == 2);

    // The Launchpad settings: split, pad below with instant aftertouch, lead above with the hard curve.
    const Json& surface = patch.launchpad["X-SurfaceSettings"];
    const Json& play = patch.launchpad["X-PlayOptions"];
    CHECK(surface["splitMode"].asString("") == "x" && surface["upperChannel"].asInt(0) == 2);
    CHECK(play["channel"].asInt(0) == 1 && play["pressureMode"].asString("") == "poly");
    CHECK(play["pressureThreshold"].asString("") == "instant");
    CHECK(play["upperVelocityCurve"].asString("") == "hard");
    CHECK(play["upperPressureMode"].asString("") == "poly");
    CHECK(play["upperPressureThreshold"].asString("") == "med");

    Engine e;
    constexpr int chunk = 256;
    e.prepare(48000, chunk);
    e.loadPatch(patch);
    std::array<float, chunk> l{}, r{};
    auto render = [&](int blocks, int part = -1) {
      float peak = 0.f;
      for (int block = 0; block < blocks; ++block) {
        e.process(l.data(), r.data(), chunk);
        if (part >= 0) {
          peak = std::max(peak, e.readout(final->id, 4 + part));
        } else {
          for (int i = 0; i < chunk; ++i) peak = std::max({peak, std::abs(l[size_t(i)]), std::abs(r[size_t(i)])});
        }
      }
      return peak;
    };
    auto send = [&](Ump packet) {
      packet.source = 3;
      CHECK(e.sendUmp(packet));
    };
    const int padPart = patch.finalChannelOf("pad_out");
    const int leadPart = patch.finalChannelOf("lead_out");

    // The lead pressing hard leaves the pad silent, and the pad is silent below a quarter's pressure.
    send(m2NoteOn(1, 72, 0xffffu));
    send(m2PolyPressure(1, 72, 0xffffffffu));
    send(m2NoteOn(0, 60, 0xffffu));
    send(m2PolyPressure(0, 60, 0x38000000u));
    CHECK_MSG(render(120, padPart) == 0.f, "%s: pad leaked through", patch.name.c_str());
    send(m2PolyPressure(0, 60, 0xffffffffu));
    CHECK_MSG(render(160, padPart) > 0.f, "%s: pad did not bloom", patch.name.c_str());
    send(m2NoteOff(0, 60));
    send(m2NoteOff(1, 72));
    render(600);

    // The lead is much quieter played softly than hard.
    auto leadPeak = [&](uint16_t velocity) {
      send(m2NoteOn(1, 67, velocity));
      const float peak = render(60, leadPart);
      send(m2NoteOff(1, 67));
      render(400);
      return peak;
    };
    const float soft = leadPeak(0x2000);
    const float hard = leadPeak(0xffff);
    CHECK_MSG(soft > 0.f && hard > 2.f * soft, "%s: soft %.4f hard %.4f", patch.name.c_str(), soft, hard);
  }
  CHECK(duals == 24);
  // Only patches with Launchpad settings write them.
  CHECK(!presets.front().toJson().has("launchpad"));
  const auto lastDual = std::find_if(presets.rbegin(), presets.rend(), [](const Patch& p) { return p.category == kDual; });
  CHECK(lastDual != presets.rend() && lastDual->toJson()["launchpad"]["X-PlayOptions"].isObject());
}

TEST(sequencer_presets_come_last_and_start_their_part_sequencer) {
  const auto presets = factoryPatches();
  int count = 0;
  for (size_t index = 0; index < presets.size(); ++index) {
    const auto& patch = presets[index];
    if (patch.category != "Sequencer") continue;
    ++count;
    CHECK_MSG(index >= 131, "%s moved an earlier program number", patch.name.c_str());
    const auto ids = patch.noteIns();
    CHECK(ids.size() == 1 && patch.sequencers.count(ids.front()) == 1);
    if (ids.empty() || !patch.sequencers.count(ids.front())) continue;
    CHECK(patch.sequencers.at(ids.front()).mode != seq::Mode::Off);
    // The Filter lane reaches a cutoff through Step Lanes.
    bool filterRouted = false;
    for (const auto& r : patch.mods) {
      const auto* from = patch.find(r.from.module);
      filterRouted = filterRouted || (from && from->type == "seq.lanes" && r.from.port == "filter" && r.to.port == "cutoff");
    }
    CHECK_MSG(filterRouted, "%s: Filter lane not routed to a cutoff", patch.name.c_str());
  }
  CHECK(count == 3);
}
