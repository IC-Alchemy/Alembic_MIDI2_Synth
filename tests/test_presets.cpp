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
    for (int n : {48, 55, 60, 64}) e.sendUmp(m2NoteOn(0, uint8_t(n), 50000));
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
  CHECK(presets.size() == 90);
  if (presets.size() != 90) return;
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
        for (int ch : playing) send(m2NoteOn(uint8_t(ch), uint8_t(n), 49151));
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
