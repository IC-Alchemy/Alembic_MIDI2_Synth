#include "host/preset_builder.h"

#include "core/patch_layout.h"

namespace alembic::presetdetail {

// The mixer labels channels with Output ids. Free up a role id if it
// was already used by an internal module in one of the source patches.
void renameModule(Patch& p, std::string from, const std::string& to) {
  if (from == to) return;
  if (p.find(to)) renameModule(p, to, p.uniqueId(to));
  p.find(from)->id = to;
  const auto rewrite = [&](PortRef& port) {
    if (port.module == from) port.module = to;
  };
  for (auto& m : p.modules)
    if (m.part == from) m.part = to;
  for (auto& c : p.cables) {
    rewrite(c.from);
    rewrite(c.to);
  }
  for (auto& r : p.mods) {
    rewrite(r.from);
    rewrite(r.to);
  }
}

const PatchModule* partModule(const Patch& p, const char* type, const char* role) {
  for (const auto& m : p.modules)
    if (m.type == type && p.partOf(m) == role) return &m;
  return nullptr;
}

namespace {

struct Part {
  const char* role;
  const char* preset;
  int voices;  // 0 uses the source's voice count.
  float level;  // Final Output trim in dB, set from solo renders.
  float pan = 0.f;
};

struct Link {
  const char* sourceRole;
  const char* sourcePort;
  const char* targetRole;
  const char* targetType;
  const char* targetParam;
  float depth;
};

void addMulti(std::vector<Patch>& bank, const char* name, std::initializer_list<Part> parts,
              bool layer = false, const Link* link = nullptr) {
  const auto problem = [&](const std::string& text) {
    problemLog().push_back(std::string(name) + ": " + text);
  };
  Patch p;
  std::vector<int> voices;
  for (const auto& part : parts) {
    const auto source = std::find_if(bank.begin(), bank.end(), [&](const Patch& candidate) {
      return candidate.name == part.preset;
    });
    if (source == bank.end()) {
      problem(std::string("missing source preset ") + part.preset);
      return;
    }
    voices.push_back(part.voices ? part.voices : source->lanes());
    if (p.modules.empty()) {
      p = *source;
    } else {
      const auto merged = p.addPreset(*source);
      if (!merged.ok) {
        problem(std::string(part.preset) + ": " + merged.error);
        return;
      }
      for (const auto& issue : merged.problems) problem(std::string(part.preset) + ": " + issue);
    }
  }
  const bool combo = parts.size() == 2;
  auto* final = p.finalOutput();
  if (!final || p.noteIns().size() != parts.size()) {
    problem("wrong number of parts or missing Final Output");
    return;
  }
  if (combo && voices[0] + voices[1] > kMaxLanes) {
    const size_t larger = voices[0] > voices[1] ? 0 : 1;
    voices[larger] = kMaxLanes - voices[1 - larger];
  }

  p.name = name;
  p.category = combo ? "Combos" : "Ensembles";
  size_t i = 0;
  for (const auto& part : parts) {
    renameModule(p, p.noteIns()[i], part.role);
    auto& note = *p.find(part.role);
    note.params["voices"] = float(voices[i]);
    note.params["channel"] = layer ? 1.f : float(i + 1);
    const auto* out = partModule(p, "io.out", part.role);
    if (!out || p.finalChannelOf(out->id) < 0) {
      problem(std::string("no mixer channel for ") + part.role);
      return;
    }
    const auto channel = std::to_string(p.finalChannelOf(out->id) + 1);
    renameModule(p, out->id, std::string(part.role) + "_out");
    final->params["lvl" + channel] = part.level;
    final->params["pan" + channel] = part.pan;
    ++i;
  }
  for (const auto& m : p.modules)
    if (&m != final) final->x = std::max(final->x, m.x + patchCardWidth(*findModule(m.type)) + 60.f);

  if (link) {
    PortRef target;
    if (link->targetType) {
      const auto* m = partModule(p, link->targetType, link->targetRole);
      if (!m) {
        problem(std::string("missing modulation target in ") + link->targetRole);
        return;
      }
      target = {m->id, link->targetParam};
    } else {
      const int channel = p.finalChannelOf(std::string(link->targetRole) + "_out");
      target = {final->id, "lvl" + std::to_string(channel + 1)};
    }
    p.mods.push_back({{link->sourceRole, link->sourcePort}, target, link->depth});
  }
  for (const auto& issue : p.sanitize()) problem(issue);
  p.enableConnectedAmounts();
  bank.push_back(std::move(p));
}

}  // namespace

void addMultiPresets(std::vector<Patch>& v) {
  // The bass gate ducks the tines to leave space for the low end.
  const Link subTines{"bass", "gate", "keys", nullptr, nullptr, -0.08f};
  addMulti(v, "Sub & Tines", {{"bass", "Sub Pressure", 0, 0.5f, -0.2f}, {"keys", "Tine Piano", 0, 1.f, 0.2f}},
           false, &subTines);
  // String velocity opens the brass filter slightly.
  const Link brassSection{"strings", "vel", "brass", "filt.ladder", "cutoff", 0.06f};
  addMulti(v, "Brass Section", {{"strings", "String Machine", 0, -2.5f, -0.2f},
                               {"brass", "Warm Brass", 0, 0.5f, 0.2f}}, false, &brassSection);
  // The acid gate brings up the plucks' room reflections.
  const Link acidGarden{"acid", "gate", "garden", "fx.room", "mix", 0.08f};
  addMulti(v, "Acid Garden", {{"acid", "Acid Line", 0, -1.5f, -0.2f}, {"garden", "Plucked Garden", 0, 1.5f, 0.2f}},
           false, &acidGarden);
  // Choir velocity adds a little FM to the bell attack.
  const Link choirBells{"choir", "vel", "bells", "osc.tzfm", "index", 0.04f};
  addMulti(v, "Choir Bells", {{"choir", "Vox Choir", 0, -5.f}, {"bells", "FM Bells", 0, 0.5f}}, true, &choirBells);
  // The flute gate keeps the walking bass under the melody.
  const Link walkingFlute{"flute", "gate", "walker", nullptr, nullptr, -0.06f};
  addMulti(v, "Walking Flute", {{"walker", "Bass Walker", 0, -5.f, -0.2f}, {"flute", "Breath Flute", 0, 1.f, 0.2f}},
           false, &walkingFlute);
  // The bass gate brings the organ's rotor chorus forward.
  const Link organGrinder{"bass", "gate", "organ", "fx.chorus", "mix", 0.08f};
  addMulti(v, "Organ Grinder", {{"bass", "Rubber Band", 0, -0.5f, -0.2f}, {"organ", "Drawbar Organ", 0, 0.5f, 0.2f}},
           false, &organGrinder);
  // Wind velocity opens the kalimba's tone filter.
  const Link kalimbaWind{"wind", "vel", "kalimba", "filt.onepole", "cutoff", 0.06f};
  addMulti(v, "Kalimba Wind", {{"wind", "Wind Tunnel", 0, -7.f, -0.2f}, {"kalimba", "Kalimba", 0, 1.f, 0.2f}},
           false, &kalimbaWind);
  // The pad gate deepens the harmonica's reverb when the layer is held.
  const Link silkHarmonica{"silk", "gate", "harmonica", "fx.dark", "mix", 0.07f};
  addMulti(v, "Silk Harmonica", {{"silk", "SilkPad", 0, -5.f}, {"harmonica", "Glass Harmonica", 0, 1.f}},
           true, &silkHarmonica);

  // The kick ducks the string section.
  const Link fullBand{"kick", "gate", "strings", nullptr, nullptr, -0.08f};
  addMulti(v, "Full Band", {{"kick", "Deep Kick", 1, -1.f}, {"snare", "Snap Snare", 1, 4.f},
                           {"hats", "Tin Hats", 2, -1.f, 0.3f}, {"bass", "Sub Pressure", 1, 0.5f},
                           {"keys", "Tine Piano", 4, -2.f, -0.35f}, {"strings", "String Machine", 4, 1.f, 0.55f},
                           {"brass", "Warm Brass", 2, 1.5f, -0.55f}, {"lead", "Chip Lead", 1, 0.f, 0.15f}},
           false, &fullBand);
  addMulti(v, "Chamber Physics", {{"nylon", "Nylon Courtyard", 3, 1.5f, -0.4f}, {"kalimba", "Kalimba", 2, 5.5f, 0.35f},
                                 {"marimba", "Marimba Hall", 2, -2.f, -0.2f}, {"bowed", "Bowed Glass", 2, 5.5f, 0.6f},
                                 {"harmonica", "Glass Harmonica", 2, 1.f, 0.15f},
                                 {"flute", "Breath Flute", 1, 5.f, -0.15f},
                                 {"choir", "Vox Choir", 3, -8.f, -0.6f},
                                 {"resonator", "Resonator Bank", 1, 1.f, 0.45f}});
  // The kick ducks the pad.
  const Link neonDrive{"kick", "gate", "pad", nullptr, nullptr, -0.08f};
  addMulti(v, "Neon Drive", {{"kick", "Deep Kick", 1, -1.5f}, {"hats", "Tin Hats", 1, -1.5f, 0.25f},
                            {"bass", "CopperBass", 1, 0.f}, {"saw", "Hypersaw", 3, 1.f, -0.35f},
                            {"lead", "SyncLead", 1, 0.f, 0.1f}, {"pad", "SilkPad", 4, -5.5f, 0.55f},
                            {"arp", "Arp Sparkle", 2, -1.f, 0.4f}, {"tape", "Tape Memory", 3, -3.5f, -0.6f}},
           false, &neonDrive);
  // The kick ducks the sustained organ.
  const Link funkUnit{"kick", "gate", "organ", nullptr, nullptr, -0.08f};
  addMulti(v, "Funk Unit", {{"kick", "Deep Kick", 1, -1.5f}, {"snare", "Snap Snare", 1, 4.f},
                           {"hats", "Tin Hats", 1, -1.f, 0.25f}, {"bass", "Rubber Band", 1, 0.f},
                           {"clav", "Funk Clav", 3, -1.f, -0.3f}, {"organ", "Drawbar Organ", 4, -4.f, 0.5f},
                           {"brass", "Warm Brass", 3, -0.5f, -0.55f}, {"sub", "SubFunk", 2, -3.5f}},
           false, &funkUnit);
  addMulti(v, "Ambient Field", {{"wind", "Wind Tunnel", 2, -6.f, -0.6f}, {"prism", "Prism Pad", 3, -2.f, 0.5f},
                              {"smear", "Spectral Smear", 2, 0.f, -0.3f}, {"chime", "AirChime", 2, 0.f, 0.25f},
                              {"formant", "Glass Formants", 2, -1.f, -0.1f}, {"choir", "Lorenz Choir", 2, -5.f, 0.6f},
                              {"cathedral", "Feedback Cathedral", 2, -7.f, 0.1f},
                              {"shimmer", "WgShimmer", 1, 3.5f, -0.45f}});
  addMulti(v, "Machine Room", {{"pulse", "Sequenced Pulse", 2, -8.f, -0.3f}, {"walker", "Bass Walker", 1, -5.f},
                              {"sparkle", "Arp Sparkle", 2, -0.5f, 0.55f},
                              {"clock", "Clockwork Resonators", 2, 2.f, -0.6f},
                              {"acid", "Acid Line", 1, -0.5f}, {"ring", "Ring Shift", 3, -4.f, 0.35f},
                              {"perc", "Percussion", 2, 3.f, -0.15f}, {"chaos", "Chaos Engine", 3, -0.5f, 0.15f}});
  addMulti(v, "Pico Orchestra", {{"analog", "Analog", 2, 0.f, -0.35f}, {"digital", "Digital", 2, -1.f, 0.35f},
                                 {"bass", "Bass", 1, -2.f}, {"lead", "Lead", 1, -0.5f, 0.15f},
                                 {"square", "Square", 2, -3.f, -0.15f}, {"pad", "Pad", 4, -6.f, -0.55f},
                                 {"perc", "Percussion", 2, 4.f, 0.45f}, {"pluck", "WgPluck", 2, 0.5f, 0.6f}});
  addMulti(v, "Strange Attractors", {{"garden", "Generative Garden", 2, -3.5f, -0.5f},
                                   {"symbiote", "Symbiote", 2, -0.5f, 0.2f},
                                   {"double", "Doppelganger", 2, 1.f, -0.2f}, {"orrery", "Orrery", 2, 1.f, 0.5f},
                                   {"prism", "ChaosPrism", 2, -1.5f, 0.35f}, {"storm", "NoiseStorm", 2, -4.5f, -0.6f},
                                   {"spectral", "Spectral", 2, 1.5f, 0.6f}, {"morph", "PhaseMorph", 2, -0.5f, -0.1f}});
}

}  // namespace alembic::presetdetail
