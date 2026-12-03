// Tidy (autoLayout): no overlapping cards, crossed cables untangled, audio kept level,
// modulation senders leaning above receivers, and one band per part.

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/patch_layout.h"
#include "host/presets.h"
#include "test_main.h"

using namespace alembic;

namespace {

PatchModule mod(const std::string& id, const std::string& type) {
  PatchModule m;
  m.id = id;
  m.type = type;
  m.x = 500;  // somewhere Tidy has to move it from
  m.y = 500;
  return m;
}

Cable cable(const std::string& from, const std::string& fromPort, const std::string& to, const std::string& toPort) {
  return Cable{{from, fromPort}, {to, toPort}};
}

struct Box {
  float x, y, r, b;
};

Box box(const PatchModule& m) {
  const ModuleDef& d = *findModule(m.type);
  return {m.x, m.y, m.x + patchCardWidth(d), m.y + patchCardHeight(d)};
}

float jackY(const Patch& p, const std::string& module, const std::string& port, bool input) {
  const PatchModule& m = *p.find(module);
  const ModuleDef& d = *findModule(m.type);
  const int i = input ? d.inputIndex(port) : d.outputIndex(port);
  return m.y + patchJackOffset(d, size_t(i), input).y;
}

// Single-part factory presets merged into one patch as parts, the way the top
// bar "+" does (Patch::addPreset): the first two, ... the first eight.
std::vector<Patch> mergedPresets() {
  std::vector<Patch> merged;
  Patch p;
  for (const Patch& preset : factoryPatches()) {
    if (preset.noteIns().size() != 1) continue;
    if (int(p.noteIns().size()) >= Patch::kMaxNoteIns) break;
    const auto r = p.addPreset(preset);
    CHECK_MSG(r.ok, "%s: %s", preset.name.c_str(), r.error.c_str());
    if (p.noteIns().size() < 2) continue;
    merged.push_back(p);
    merged.back().name = std::to_string(p.noteIns().size()) + " merged presets";
  }
  CHECK(merged.size() == size_t(Patch::kMaxNoteIns - 1));
  return merged;
}

}  // namespace

TEST(tidy_never_overlaps_cards) {
  std::vector<Patch> patches = factoryPatches(FactorySet::All);
  for (Patch& p : mergedPresets()) patches.push_back(std::move(p));
  for (Patch p : patches) {
    autoLayout(p);
    for (size_t i = 0; i < p.modules.size(); ++i) {
      const Box a = box(p.modules[i]);
      CHECK_MSG(std::isfinite(a.x) && std::isfinite(a.y) && a.x >= 40.f && a.y >= 40.f, "%s: %s at %.0f,%.0f",
                p.name.c_str(), p.modules[i].id.c_str(), a.x, a.y);
      for (size_t j = i + 1; j < p.modules.size(); ++j) {
        const Box b = box(p.modules[j]);
        const bool overlap = a.x < b.r && b.x < a.r && a.y < b.b && b.y < a.b;
        CHECK_MSG(!overlap, "%s: %s overlaps %s", p.name.c_str(), p.modules[i].id.c_str(), p.modules[j].id.c_str());
      }
    }
  }
}

TEST(tidy_untangles_crossed_chains_and_keeps_audio_level) {
  // Listed so that a plain stack would cross the two chains.
  Patch p;
  p.modules = {mod("oscA", "osc.basic"), mod("oscB", "osc.basic"), mod("vcaB", "util.vca"), mod("vcaA", "util.vca")};
  p.cables = {cable("oscA", "out", "vcaA", "in"), cable("oscB", "out", "vcaB", "in")};
  autoLayout(p);
  CHECK((p.find("oscA")->y < p.find("oscB")->y) == (p.find("vcaA")->y < p.find("vcaB")->y));
  CHECK(p.find("vcaA")->x > p.find("oscA")->x);
  // Each audio cable runs straight across.
  CHECK(std::fabs(jackY(p, "oscA", "out", false) - jackY(p, "vcaA", "in", true)) < 1.f);
  CHECK(std::fabs(jackY(p, "oscB", "out", false) - jackY(p, "vcaB", "in", true)) < 1.f);
}

TEST(tidy_leans_modulation_senders_above_receivers) {
  // Two envelopes on the same gate share a column. The one that modulates the other
  // sits above it, though it comes second in the patch, and not far above.
  Patch p;
  p.modules = {mod("note", "io.note"), mod("recv", "env.adsr"), mod("send", "env.adsr")};
  p.cables = {cable("note", "gate", "recv", "gate"), cable("note", "gate", "send", "gate")};
  p.mods = {ModRoute{{"send", "env"}, {"recv", "a"}, 0.5f}};
  autoLayout(p);
  const Box send = box(*p.find("send")), recv = box(*p.find("recv"));
  CHECK(send.x == recv.x);
  CHECK(send.b <= recv.y);
  CHECK(recv.y - send.b < 120.f);
}

TEST(tidy_gives_each_part_its_own_band) {
  std::vector<Patch> patches = factoryPatches(FactorySet::All);
  for (Patch& p : mergedPresets()) patches.push_back(std::move(p));
  for (Patch p : patches) {
    if (p.noteIns().size() < 2) continue;
    autoLayout(p);
    std::map<std::string, Box> bands;
    float right = 0;
    for (const auto& m : p.modules) {
      if (m.type == "io.final") continue;
      const Box b = box(m);
      right = std::max(right, b.r);
      auto [it, fresh] = bands.try_emplace(p.partOf(m), b);
      if (!fresh) it->second = {std::min(it->second.x, b.x), std::min(it->second.y, b.y), std::max(it->second.r, b.r),
                                std::max(it->second.b, b.b)};
    }
    float previousBottom = 0;
    for (const auto& part : p.noteIns()) {
      const auto it = bands.find(part);
      if (it == bands.end()) continue;
      CHECK_MSG(it->second.y > previousBottom, "%s: part %s overlaps the one above", p.name.c_str(), part.c_str());
      previousBottom = it->second.b;
    }
    if (const PatchModule* f = p.finalOutput()) CHECK_MSG(f->x > right, "%s: Final Output not right of the parts", p.name.c_str());
  }
}
