// Factory presets: they load cleanly, cover every module type,
// make a sensible amount of sound from a chord, and free their voices.

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <string>
#include <set>
#include <vector>

#include "core/engine.h"
#include "core/intonation.h"
#include "host/preset_builder.h"
#include "host/presets.h"
#include "rpdspx86/transport.h"
#include "test_main.h"

using namespace alembic;

namespace {
constexpr const char* kPressurePads = "Pressure Pads";
constexpr const char* kFutureBass = "Future Bass";
constexpr const char* kDual = "Dual";
constexpr const char* kBareBones = "Bare Bones";
constexpr const char* kBaroque = "Moog Baroque";
constexpr int kDefaultPresetCount = 58;

Patch mergePresets(std::initializer_list<const char*> names) {
  const auto presets = factoryPatches(FactorySet::All);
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
}

TEST(presets_load_cleanly_and_cover_every_module) {
  const auto problems = factoryPatchProblems();
  for (const auto& p : problems) CHECK_MSG(false, "%s", p.c_str());
  std::set<std::string> used, names;
  for (const auto& p : factoryPatches(FactorySet::All)) {
    CHECK_MSG(names.insert(p.name).second, "duplicate name %s", p.name.c_str());
    for (const auto& m : p.modules) used.insert(m.type);
    // Round trip through JSON changes nothing.
    std::vector<std::string> pr;
    const Patch q = Patch::fromJson(p.toJson(), &pr);
    CHECK_MSG(pr.empty(), "%s: round trip dropped %zu", p.name.c_str(), pr.size());
    CHECK(q.toJson().dump() == p.toJson().dump());
  }
  used.insert("io.pernote");  // added by Play when a player assigns one; keyboards differ too much for a preset
  for (const auto& d : moduleRegistry())
    CHECK_MSG(used.count(d.type), "no preset uses %s", d.type.c_str());
}

TEST(factory_presets_use_fdn8_and_modulate_adsr_slope) {
  const auto& verb = *findModule("fx.dark");
  const int voicing = verb.paramIndex("voicing"), mix = verb.paramIndex("mix");
  std::set<std::string> existingDelays, recipeDelays;
  for (const auto& p : factoryPatches(FactorySet::All)) {
    bool hasAdsr = false, hasFdn = false;
    for (const auto& m : p.modules) {
      if (m.type == "env.adsr") {
        hasAdsr = true;
        const auto cable = std::find_if(p.cables.begin(), p.cables.end(), [&](const Cable& c) {
          return c.to.module == m.id && c.to.port == "slope" && m.portAmount("slope", true) != 0;
        });
        const auto route = std::find_if(p.mods.begin(), p.mods.end(), [&](const ModRoute& r) {
          return r.to.module == m.id && r.to.port == "slope" && r.depth != 0;
        });
        CHECK_MSG(m.params.count("slope") && (cable != p.cables.end() || route != p.mods.end()),
                  "%s: no slope control on %s", p.name.c_str(), m.id.c_str());
      }
      if (m.type == "fx.dark") hasFdn |= m.param(verb, voicing) == 1.f && m.param(verb, mix) > 0.f;
      if (m.type == "fx.delay" || m.type == "fx.tape" || m.type == "fx.bbd")
        (p.category == "DSP Recipes" ? recipeDelays : existingDelays).insert(m.type);
    }
    CHECK_MSG(hasAdsr && hasFdn, "%s: missing slope ADSR or wet FDN 8", p.name.c_str());
  }
  CHECK(existingDelays.size() == 3);
  CHECK(recipeDelays.size() == 3);
}

TEST(presets_play_a_chord_and_release) {
  for (const auto& patch : factoryPatches(FactorySet::All)) {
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
  for (const auto& patch : factoryPatches(FactorySet::All)) {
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
  for (const auto& patch : factoryPatches(FactorySet::All)) {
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
  const auto presets = factoryPatches(FactorySet::All);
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
  // The combos and ensembles are archived, in their old order.
  const auto presets = factoryPatches(FactorySet::Archived);
  size_t index = 0;
  while (index < presets.size() && presets[index].name != expected[0].name) ++index;
  CHECK(index + std::size(expected) <= presets.size());
  if (index + std::size(expected) > presets.size()) return;
  const auto& note = *findModule("io.note");
  const auto& mixer = *findModule("io.final");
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
  for (const auto& patch : factoryPatches(FactorySet::All)) {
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
          if (presetdetail::isSplitCategory(patch.category)) send(m2PolyPressure(uint8_t(ch), uint8_t(n), 0xffffffffu));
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
  const auto presets = factoryPatches(FactorySet::All);
  const auto& note = *findModule("io.note");
  int duals = 0;
  for (size_t index = 0; index < presets.size(); ++index) {
    const auto& patch = presets[index];
    if (!presetdetail::isSplitCategory(patch.category)) continue;
    const bool bare = patch.category == kBareBones;
    const bool bareSine = patch.name == "Bare 01 Sine";
    if (!bare) {
      ++duals;
      CHECK_MSG(index < 24, "%s is not at the top of the default list", patch.name.c_str());
    }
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
    if (bare)
      CHECK(ladders == (bareSine ? 0 : 2));
    else
      CHECK(ladders == 2);
    // Each original four-program group adds oscillators or timbre controls.
    int oscillators = 0;
    bool pwm = false, sync = false, echo = false;
    for (const auto& m : patch.modules) {
      CHECK_MSG(m.type != "osc.noise", "%s: noise", patch.name.c_str());
      // Bare Bones gets only the light room that every factory preset has.
      if (bare && m.type.rfind("fx.", 0) == 0) {
        const auto& verb = *findModule("fx.dark");
        CHECK_MSG(m.type == "fx.dark" && m.param(verb, verb.paramIndex("mix")) <= 0.1f, "%s: %s", patch.name.c_str(),
                  m.type.c_str());
      }
      if (m.type.rfind("osc.", 0) == 0) {
        const auto& def = *findModule(m.type);
        CHECK_MSG(m.param(def, def.paramIndex("fine")) == 0.f, "%s: %s uses fine detune", patch.name.c_str(), m.id.c_str());
      }
      if (patch.partOf(m) != "lead") continue;
      CHECK_MSG(m.type != "phys.string" && m.type != "phys.eks" && m.type != "phys.ks",
                "%s: Karplus string in the lead part", patch.name.c_str());
      oscillators += m.type == "osc.basic" || m.type == "osc.bspline" || m.type == "osc.sync";
      sync |= m.type == "osc.sync";
      echo |= m.type == "fx.delay";
    }
    for (const auto& cable : patch.cables) {
      const auto* target = patch.find(cable.to.module);
      pwm |= target && patch.partOf(*target) == "lead" && cable.to.port == "pwm";
      if (!target || target->type.rfind("osc.", 0) != 0) continue;
      CHECK(cable.to.port != "fm" && cable.to.port != "tzfm" && cable.to.port != "sweep");
      if (cable.to.port == "pitch") CHECK(patch.find(cable.from.module)->type == "io.note");
    }
    for (const auto& route : patch.mods) {
      const auto* target = patch.find(route.to.module);
      if (!target || target->type.rfind("osc.", 0) != 0) continue;
      CHECK(route.to.port != "fine" && route.to.port != "semi" && route.to.port != "oct");
      if (target->type == "osc.sync" || target->type == "osc.revsync") CHECK(route.to.port != "ratio");
    }
    if (bare) {
      CHECK(oscillators == (bareSine ? 1 : 3) && !pwm && !sync && !echo);
      if (bareSine) {
        const auto& osc = *findModule("osc.basic");
        const auto& finalDef = *findModule("io.final");
        CHECK(final->param(finalDef, finalDef.paramIndex("clip")) == 0.f);
        CHECK(final->param(finalDef, finalDef.paramIndex("comp")) == 0.f);
        int sines = 0;
        for (const auto& m : patch.modules) {
          if (m.type == "io.out") {
            const auto& out = *findModule("io.out");
            CHECK(m.param(out, out.paramIndex("clip")) == 0.f);
          }
          if (m.type.rfind("osc.", 0) != 0) continue;
          CHECK(m.type == "osc.basic");
          if (m.type == "osc.basic" && m.param(osc, osc.paramIndex("wave")) == 0.f) ++sines;
        }
        CHECK(sines == 2);
      }
    } else {
      CHECK_MSG(oscillators == int(std::min(index / 4 + 1, size_t(3))), "%s: %d lead oscillators",
                patch.name.c_str(), oscillators);
      CHECK(pwm == (index >= 12));
      CHECK(sync == (index >= 16));
      CHECK(echo == (index >= 20));
    }

    // The Launchpad settings: split, pad below with instant aftertouch, lead above with the hard curve.
    const Json& surface = patch.launchpad["X-SurfaceSettings"];
    const Json& play = patch.launchpad["X-PlayOptions"];
    CHECK(surface["splitMode"].asString("") == "x" && surface["upperChannel"].asInt(0) == 2);
    CHECK(play["channel"].asInt(0) == 1 && play["pressureMode"].asString("") == "poly");
    CHECK(play["velocityMode"].asString("") == "peakWindow" && play["velocityCurve"].asString("") == "linear");
    CHECK(play["pressureThreshold"].asString("") == "instant");
    CHECK(play["pressureSmoothing"].asString("") == "heavy" && play["pressureResponse"].asString("") == "heavy");
    CHECK(play["upperVelocityMode"].asString("") == "twoStage");
    CHECK(play["upperVelocityCurve"].asString("") == "hard");
    CHECK(play["upperPressureMode"].asString("") == "poly");
    CHECK(play["upperPressureThreshold"].asString("") == "med");
    CHECK(play["upperPressureSmoothing"].asString("") == "heavy");
    CHECK(play["upperPressureResponse"].asString("") == "heavy");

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
  // Only patches with Launchpad settings write them: the archived presets have none.
  CHECK(!factoryPatches(FactorySet::Archived).front().toJson().has("launchpad"));
  CHECK(presets.front().toJson()["launchpad"]["X-PlayOptions"].isObject());
}

TEST(default_list_keeps_existing_programs_and_appends_new_banks) {
  const auto defaults = factoryPatches();
  const auto archived = factoryPatches(FactorySet::Archived);
  const auto all = factoryPatches(FactorySet::All);
  CHECK(defaults.size() == kDefaultPresetCount);
  CHECK(all.size() == defaults.size() + archived.size());
  const char* order[] = {kDual, "Mono Leads", "Keys & Poly", kPressurePads, "Pads", "Sequencer", kBareBones,
                         kBaroque, "DSP Recipes"};
  const int counts[] = {24, 3, 3, 1, 2, 3, 2, 4, 16};
  size_t i = 0;
  for (size_t group = 0; group < std::size(order); ++group)
    for (int n = 0; n < counts[group]; ++n, ++i)
      CHECK_MSG(i < defaults.size() && defaults[i].category == order[group], "%zu: %s", i,
                i < defaults.size() ? defaults[i].category.c_str() : "?");
  // The archive still holds every other original preset.
  std::set<std::string> names;
  for (const auto& p : all) CHECK_MSG(names.insert(p.name).second, "duplicate %s", p.name.c_str());
  for (const char* name : {"First Light", "Plucked Garden", "FM Bells", "Antimatter Jaw", "Ladder Squelch",
                           "Tape Memory", "Copper Rain"})
    CHECK_MSG(std::any_of(archived.begin(), archived.end(), [&](const Patch& p) { return p.name == name; }),
              "%s not archived", name);
  for (const auto& p : archived) {
    // The pruned pads are archived too; no other archived preset uses a default bank's category.
    if (p.category != kPressurePads && p.category != "Pads")
      CHECK(std::none_of(std::begin(order), std::end(order), [&](const char* category) { return p.category == category; }));
    CHECK(p.keyScale < 0 && !p.launchpad.isObject());
  }
}

TEST(default_list_keys_and_launchpad_settings) {
  const auto defaults = factoryPatches();
  std::set<int> scales;
  for (size_t i = 0; i < defaults.size(); ++i) {
    const Patch& p = defaults[i];
    CHECK(p.keyScale == (p.category == kBaroque ? intonation::kChromatic : kDefaultScales[i % 3]));
    CHECK(p.keyTonic >= 0 && p.keyTonic < 12);
    scales.insert(p.keyScale);
    // The key survives a JSON round trip.
    const Patch q = Patch::fromJson(p.toJson());
    CHECK(q.keyScale == p.keyScale && q.keyTonic == p.keyTonic);

    const bool pad = p.category == kPressurePads || p.category == "Pads";
    const bool dual = presetdetail::isSplitCategory(p.category);
    const Json& surface = p.launchpad["X-SurfaceSettings"];
    const Json& play = p.launchpad["X-PlayOptions"];
    CHECK_MSG(play["pressureSmoothing"].asString("") == "heavy", "%s", p.name.c_str());
    CHECK_MSG(play["pressureResponse"].asString("") == "heavy", "%s", p.name.c_str());
    CHECK(play["pressureMode"].asString("") == "poly" && play["channel"].asInt(0) == 1);
    CHECK(surface["splitMode"].asString("") == (dual ? "x" : "off"));
    if (!pad && !dual) {
      CHECK_MSG(play["velocityMode"].asString("") == "twoStage", "%s", p.name.c_str());
      CHECK_MSG(play["velocityCurve"].asString("") == "hard", "%s", p.name.c_str());
    } else {
      CHECK(play["velocityMode"].asString("") == "peakWindow" && play["velocityCurve"].asString("") == "linear");
    }
  }
  CHECK(scales == std::set<int>({2, 3, 26, intonation::kChromatic}));
  CHECK(std::string(intonation::scale(2).name) == "Dorian");
  CHECK(std::string(intonation::scale(3).name) == "Mixolydian");
  CHECK(std::string(intonation::scale(26).name) == "Lydian Dominant");
}

TEST(mono_leads_are_three_band_limited_oscillators_into_the_moog) {
  int leads = 0;
  for (const auto& p : factoryPatches()) {
    if (p.category != "Mono Leads") continue;
    ++leads;
    CHECK(p.voiceMode == VoiceMode::Legato && p.lanes() == 1);
    int oscillators = 0, ladders = 0;
    for (const auto& m : p.modules) {
      if (m.type.rfind("osc.", 0) == 0) {
        CHECK_MSG(m.type == "osc.bspline" || m.type == "osc.sync", "%s: %s", p.name.c_str(), m.type.c_str());
        ++oscillators;
      }
      ladders += m.type == "filt.moog";
      CHECK_MSG(m.type.rfind("filt.", 0) != 0 || m.type == "filt.moog", "%s: %s", p.name.c_str(), m.type.c_str());
    }
    CHECK_MSG(oscillators == 3 && ladders == 1, "%s: %d oscillators, %d ladders", p.name.c_str(), oscillators,
              ladders);
  }
  CHECK(leads == 3);
}

TEST(keys_and_poly_presets_keep_a_close_sound_and_stay_polyphonic) {
  int keys = 0;
  const auto& verb = *findModule("fx.dark");
  const int mix = verb.paramIndex("mix");
  for (const auto& p : factoryPatches()) {
    if (p.category != "Keys & Poly") continue;
    ++keys;
    CHECK(p.voiceMode == VoiceMode::Poly && p.lanes() >= 6);
    for (const auto& m : p.modules) {
      if (m.type.rfind("fx.", 0) != 0) continue;
      CHECK_MSG(m.type == "fx.dark" && m.param(verb, mix) <= 0.1f, "%s: %s dominates the dry signal",
                p.name.c_str(), m.type.c_str());
    }
  }
  CHECK(keys == 3);
}

TEST(preset_bank_shows_and_hides_the_archive) {
  PresetBank bank;
  CHECK(bank.size() == kDefaultPresetCount && !bank.showArchived());
  CHECK(bank.find("First Light") < 0);
  bank.setShowArchived(true);
  const int first = bank.find("First Light");
  CHECK(first == kDefaultPresetCount && bank.at(first).archived && bank.at(first).factory);
  CHECK(bank.find("Northern Arc") == 0);
  bank.setShowArchived(false);
  CHECK(bank.size() == kDefaultPresetCount && bank.find("First Light") < 0);
}

TEST(sequencer_presets_come_last_and_start_their_part_sequencer) {
  const auto presets = factoryPatches();
  int count = 0;
  for (size_t index = 0; index < presets.size(); ++index) {
    const auto& patch = presets[index];
    if (patch.category != "Sequencer") continue;
    ++count;
    CHECK_MSG(index >= 33, "%s moved an earlier program number", patch.name.c_str());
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

TEST(factory_presets_need_a_firmer_press_and_have_eased_pads) {
  const auto& noteDef = *findModule("io.note");
  const int pcurve = noteDef.paramIndex("pcurve");
  CHECK(pcurve >= 0);
  for (const auto& p : factoryPatches(FactorySet::All)) {
    for (const auto& m : p.modules)
      if (m.type == "io.note") CHECK_MSG(m.param(noteDef, pcurve) == 1.f, "%s: linear pressure", p.name.c_str());
    const bool pad = p.category == kPressurePads || p.category == "Pads" || presetdetail::isSplitCategory(p.category);
    if (!pad) continue;
    for (const auto& m : p.modules) CHECK_MSG(m.type != "osc.hypersaw", "%s: supersaw", p.name.c_str());
  }
}

TEST(firm_pressure_curve_squares_the_pressure) {
  for (float curve : {0.f, 1.f}) {
    Patch p;
    p.modules.push_back({"note", "io.note", 0, 0, false, {{"pcurve", curve}}});
    p.modules.push_back({"osc", "osc.basic", 0, 0, false, {}});
    p.modules.push_back({"voice", "io.voice", 0, 0, false, {}});
    p.modules.push_back({"out", "io.out", 0, 0, false, {}});
    p.cables = {{{"osc", "out"}, {"voice", "in"}}, {{"voice", "l"}, {"out", "l"}}};
    p.wireAllNoteInputs();
    p.sanitize();
    Engine e;
    e.prepare(48000, 256);
    e.loadPatch(p);
    std::vector<float> l(256), r(256);
    e.sendUmp(m2NoteOn(0, 60, 0xffffu));
    e.sendUmp(m2PolyPressure(0, 60, 0x80000000u));
    for (int b = 0; b < 40; ++b) e.process(l.data(), r.data(), 256);
    float pressure = -1.f;
    for (int i = 0; i < p.polyphony; ++i)
      if (e.laneView(i).active) pressure = e.laneView(i).pressure;
    const float expected = curve > 0.5f ? 0.25f : 0.5f;
    CHECK_MSG(std::abs(pressure - expected) < 0.005f, "curve %.0f: %.4f", curve, pressure);
  }
}

namespace {
// K-weighted loudness (ITU-R BS.1770, 48 kHz coefficients) of a stereo render.
struct KWeight {
  double z[4] = {};
  double step(double x) {
    const double a = 1.53512485958697 * x + z[0];
    z[0] = -2.69169618940638 * x + 1.69065929318241 * a + z[1];
    z[1] = 1.19839281085285 * x - 0.73248077421585 * a;
    const double b = a + z[2];
    z[2] = -2.0 * a + 1.99004745483398 * b + z[3];
    z[3] = a - 0.99007225036621 * b;
    return b;
  }
};
// The loudest 200 ms (in dB) while `notes` are struck on `channel` and held.
double loudest(const Patch& patch, int channel, std::initializer_list<int> notes, uint16_t velocity,
               bool pressed, double seconds) {
  Engine e;
  e.prepare(48000, 256);
  e.loadPatch(patch);
  std::array<float, 256> l{}, r{};
  for (int b = 0; b < 4; ++b) e.process(l.data(), r.data(), 256);
  auto send = [&](Ump p) { p.source = 3; e.sendUmp(p); };
  for (int n : notes) {
    send(m2NoteOn(uint8_t(channel), uint8_t(n), velocity));
    if (pressed) send(m2PolyPressure(uint8_t(channel), uint8_t(n), 0xffffffffu));
  }
  KWeight kl, kr;
  std::vector<double> power;
  for (int b = 0; b < int(seconds * 48000 / 256); ++b) {
    e.process(l.data(), r.data(), 256);
    double sum = 0;
    for (int i = 0; i < 256; ++i) {
      const double a = kl.step(l[size_t(i)]), c = kr.step(r[size_t(i)]);
      sum += a * a + c * c;
    }
    power.push_back(sum / 256);
  }
  constexpr size_t window = 37;  // 200 ms
  double best = 0;
  for (size_t i = 0; i + window <= power.size(); ++i) {
    double s = 0;
    for (size_t k = 0; k < window; ++k) s += power[i + k];
    best = std::max(best, s / window);
  }
  return 10 * std::log10(best + 1e-12);
}
}  // namespace

TEST(dual_leads_match_level_and_stay_above_pressed_pads) {
  constexpr double target = -21.8;
  for (const auto& patch : factoryPatches()) {
    if (!presetdetail::isSplitCategory(patch.category)) continue;
    // The worst pad: four held notes at full pressure, over the whole bloom.
    const double pad = std::max(loudest(patch, 0, {48, 55, 60, 64}, 0xffff, true, 8.0),
                                loudest(patch, 0, {53, 57, 60, 65}, 0xffff, true, 8.0));
    double soft = 0, mid = 0;
    for (int n : {67, 72, 76}) {
      soft += loudest(patch, 1, {n}, 0x6666, false, 0.6) / 3;
      mid += loudest(patch, 1, {n}, 0xb333, false, 0.6) / 3;
    }
    // A single lead note, no pressure: clearly above at medium velocity, still
    // there when played softly. Match the perceived level across the bank.
    CHECK_MSG(std::abs(mid - target) < 1.0, "%s: medium lead %.1f dB", patch.name.c_str(), mid);
    CHECK_MSG(mid > pad + 3.0, "%s: lead %.1f dB, pad %.1f dB", patch.name.c_str(), mid, pad);
    CHECK_MSG(soft > pad - 4.0, "%s: soft lead %.1f dB, pad %.1f dB", patch.name.c_str(), soft, pad);
  }
}

// Two Rhythm Sequencers with custom masks summed into one phrase: quarter-note
// gates on beats 1, 2 and 4, and sixteenths filling beat 3.
TEST(rhythm_sequencer_masks_stay_on_the_transport_grid) {
  using rpdspx86::transport::Division;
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
