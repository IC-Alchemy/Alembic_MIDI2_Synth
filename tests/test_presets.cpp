// Factory presets: they load cleanly, cover the single-preset modules,
// make a sensible amount of sound from a chord, and free their voices.

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

#include "core/engine.h"
#include "host/presets.h"
#include "test_main.h"

using namespace alembic;

TEST(presets_load_cleanly_and_cover_single_preset_modules) {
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
  for (const auto& d : moduleRegistry()) {
    if (d.type == "io.final") continue;  // Phase 3 will add factory combinations.
    CHECK_MSG(used.count(d.type), "no preset uses %s", d.type.c_str());
  }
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
