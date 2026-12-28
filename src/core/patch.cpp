#include "core/patch.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

#include "core/patch_layout.h"

namespace alembic {

const char* voiceModeName(VoiceMode m) {
  switch (m) {
    case VoiceMode::Mono: return "mono";
    case VoiceMode::Legato: return "legato";
    case VoiceMode::Drone: return "drone";
    default: return "poly";
  }
}

VoiceMode voiceModeFromName(const std::string& s) {
  if (s == "mono") return VoiceMode::Mono;
  if (s == "legato") return VoiceMode::Legato;
  if (s == "drone") return VoiceMode::Drone;
  return VoiceMode::Poly;
}

float PatchModule::param(const ModuleDef& d, int index) const {
  if (index < 0 || index >= int(d.params.size())) return 0;
  const auto& spec = d.params[size_t(index)];
  const auto it = params.find(spec.key);
  return it == params.end() ? spec.def : spec.clampValue(it->second);
}

float clampPortAmount(float amount) {
  return std::isfinite(amount) ? std::clamp(amount, -1.f, 1.f) : 0.f;
}

float PatchModule::portAmount(const std::string& key, bool input) const {
  const auto& amounts = input ? inputAmounts : outputAmounts;
  const auto it = amounts.find(key);
  return it == amounts.end() ? 0.f : clampPortAmount(it->second);
}

int Patch::lanes() const {
  int total = 0;
  for (const auto& part : partLayout()) total += part.lanes;
  return total;
}

std::array<PatchPart, Patch::kMaxNoteIns> Patch::partLayout() const {
  std::array<PatchPart, kMaxNoteIns> parts{};
  int count = 0;
  const auto& def = *findModule("io.note");
  const int voices = def.paramIndex("voices"), mode = def.paramIndex("mode");
  const int group = def.paramIndex("group"), channel = def.paramIndex("channel");
  for (const auto& m : modules) {
    if (m.type != "io.note") continue;
    auto& part = parts[size_t(count++)];
    part.noteIn = &m;
    part.lanes = int(m.param(def, voices));
    part.group = int(m.param(def, group));
    part.channel = int(m.param(def, channel));
    const int overrideMode = int(m.param(def, mode));
    part.mode = overrideMode ? VoiceMode(overrideMode - 1) : voiceMode;
    if (count == kMaxNoteIns) break;
  }
  if (count == 0) {
    parts[0].mode = voiceMode;
    count = 1;
  }
  int total = 0;
  for (int i = 0; i < count; ++i) {
    auto& part = parts[size_t(i)];
    if (part.mode != VoiceMode::Poly) part.lanes = 1;
    else if (!part.lanes) part.lanes = std::clamp(polyphony, 1, kMaxLanes);
    total += part.lanes;
  }
  while (total > kMaxLanes) {
    // Ties are trimmed in Note In order.
    auto largest = std::max_element(parts.begin(), parts.begin() + count,
                                    [](const PatchPart& a, const PatchPart& b) { return a.lanes < b.lanes; });
    --largest->lanes;
    --total;
  }
  int first = 0;
  for (int i = 0; i < count; ++i) {
    parts[size_t(i)].firstLane = first;
    first += parts[size_t(i)].lanes;
  }
  return parts;
}

std::vector<std::string> Patch::noteIns() const {
  std::vector<std::string> ids;
  for (const auto& m : modules)
    if (m.type == "io.note") ids.push_back(m.id);
  return ids;
}

std::string Patch::partOf(const PatchModule& m) const {
  if (m.type == "io.note") return m.id;
  if (!m.part.empty()) {
    const auto* note = find(m.part);
    if (note && note->type == "io.note") return note->id;
  }
  for (const auto& note : modules)
    if (note.type == "io.note") return note.id;
  return {};
}

namespace {

void moveSingleNoteInOffAll(Patch& patch, const std::vector<std::string>& ids) {
  if (ids.size() != 1) return;
  const auto& def = *findModule("io.note");
  auto& note = *patch.find(ids.front());
  if (note.param(def, def.paramIndex("channel")) == 0.f) note.params["channel"] = 1.f;
}

void assignNoteChannel(const Patch& patch, const std::vector<std::string>& ids, PatchModule& note) {
  const auto& def = *findModule("io.note");
  const int channel = def.paramIndex("channel"), group = def.paramIndex("group");
  if (!ids.empty()) {
    const auto& last = *patch.find(ids.back());
    note.source = last.source;
    const float groupValue = last.param(def, group);
    if (groupValue) note.params["group"] = groupValue;
    else note.params.erase("group");
  }
  const float groupValue = note.param(def, group);
  std::array<bool, 17> used{};
  for (const auto& id : ids) {
    const auto& other = *patch.find(id);
    if (other.source == note.source && other.param(def, group) == groupValue)
      used[size_t(other.param(def, channel))] = true;
  }
  const auto free = std::find(used.begin() + 1, used.end(), false);
  note.params["channel"] = free == used.end() ? 1.f : float(free - used.begin());
}

using FinalChannels = std::array<bool, Patch::kFinalChannels>;

int finalAudioChannel(const ModuleDef& def, const std::string& port) {
  const int input = def.inputIndex(port);
  return input >= 0 && input < def.dspInputCount() ? input / 2 : -1;
}

FinalChannels usedFinalChannels(const Patch& patch, const std::string& finalId) {
  FinalChannels used{};
  const auto& def = *findModule("io.final");
  for (const auto& cable : patch.cables) {
    if (cable.to.module != finalId) continue;
    const int channel = finalAudioChannel(def, cable.to.port);
    if (channel >= 0) used[size_t(channel)] = true;
  }
  return used;
}

int takeFinalChannel(FinalChannels& used) {
  const auto free = std::find(used.begin(), used.end(), false);
  if (free == used.end()) return -1;
  *free = true;
  return int(free - used.begin());
}

bool wireFinalOutputs(Patch& patch, const std::string& finalId,
                      const std::set<std::string>* importedOutputs = nullptr) {
  const auto& def = *findModule("io.final");
  auto used = usedFinalChannels(patch, finalId);
  for (const auto& m : patch.modules) {
    if (m.type != "io.out") continue;
    // Imported Outputs need a mixer feed even when they already feed another module.
    const bool imported = importedOutputs && importedOutputs->count(m.id) != 0;
    const bool wired = std::any_of(patch.cables.begin(), patch.cables.end(), [&](const Cable& c) {
      if (c.from.module != m.id) return false;
      if (!imported && c.from.port == "l") return true;
      return importedOutputs && c.to.module == finalId && finalAudioChannel(def, c.to.port) >= 0;
    });
    if (wired) continue;
    const int channel = takeFinalChannel(used);
    if (channel < 0) return false;
    const auto n = std::to_string(channel + 1);
    patch.cables.push_back({{m.id, "l"}, {finalId, "l" + n}});
    patch.cables.push_back({{m.id, "r"}, {finalId, "r" + n}});
  }
  return true;
}

const PatchModule* firstOutput(const Patch& patch) {
  for (const auto& m : patch.modules)
    if (m.type == "io.out") return &m;
  return nullptr;
}

struct PatchBounds {
  float left = std::numeric_limits<float>::infinity();
  float top = std::numeric_limits<float>::infinity();
  float right = -std::numeric_limits<float>::infinity();
  float bottom = -std::numeric_limits<float>::infinity();
};

PatchBounds boundsOf(const Patch& patch, const PatchModule* excluded = nullptr) {
  PatchBounds bounds;
  for (const auto& m : patch.modules) {
    if (&m == excluded) continue;
    const auto* def = findModule(m.type);
    bounds.left = std::min(bounds.left, m.x);
    bounds.top = std::min(bounds.top, m.y);
    bounds.right = std::max(bounds.right, m.x + (def ? patchCardWidth(*def) : 0.f));
    bounds.bottom = std::max(bounds.bottom, m.y + (def ? patchCardHeight(*def) : 0.f));
  }
  return bounds;
}

std::string addFinalModule(Patch& patch) {
  PatchModule mixer;
  mixer.id = patch.uniqueId("final");
  mixer.type = "io.final";
  mixer.global = true;
  if (!patch.modules.empty()) {
    mixer.x = boundsOf(patch).right + 60.f;
    const auto* output = firstOutput(patch);
    mixer.y = output ? output->y : patch.modules.front().y;
  }
  const auto id = mixer.id;
  patch.modules.push_back(std::move(mixer));
  return id;
}

void bakeOverflowMacros(Patch& patch, const Patch& incoming, const ModuleDef& macroDef,
                        const std::map<std::string, size_t>& macroSlots, std::vector<std::string>& problems) {
  if (macroSlots.empty()) return;
  // Sum the contributions before clamping, just as live modulation does.
  std::map<std::pair<std::string, std::string>, float> offsets;
  patch.mods.erase(std::remove_if(patch.mods.begin(), patch.mods.end(), [&](const ModRoute& route) {
    const auto source = macroSlots.find(route.from.module);
    if (source == macroSlots.end()) return false;
    const size_t slot = source->second + size_t(macroDef.outputIndex(route.from.port));
    const float value = incoming.macros[slot];
    if (std::isfinite(value) && value != 0.f && route.depth != 0.f)
      offsets[{route.to.module, route.to.port}] += std::clamp(value, 0.f, 1.f) * route.depth;
    return true;
  }), patch.mods.end());
  for (const auto& [target, offset] : offsets) {
    if (offset == 0.f) continue;
    auto& module = *patch.find(target.first);
    const auto& def = *findModule(module.type);
    const int index = def.paramIndex(target.second);
    const auto& spec = def.params[size_t(index)];
    module.params[spec.key] = spec.fromNorm(spec.toNorm(module.param(def, index)) + offset);
  }
  patch.modules.erase(std::remove_if(patch.modules.begin(), patch.modules.end(), [&](const PatchModule& m) {
    if (!macroSlots.count(m.id)) return false;
    const bool hasCables = std::any_of(patch.cables.begin(), patch.cables.end(), [&](const Cable& c) {
      return c.from.module == m.id;
    });
    if (hasCables) problems.push_back("module " + m.id + ": no free Macros page; output cables still use page A");
    return !hasCables;
  }), patch.modules.end());
}

}  // namespace

std::string Patch::addNoteIn(float x, float y) {
  const auto ids = noteIns();
  if (ids.size() >= kMaxNoteIns) return {};
  const auto id = uniqueId("note");
  PatchModule note{id, "io.note", x, y, false, {}};
  if (!ids.empty()) {
    moveSingleNoteInOffAll(*this, ids);
    assignNoteChannel(*this, ids, note);
  }
  modules.push_back(std::move(note));
  if (!ids.empty()) ensureFinalOutput();
  return id;
}

const PatchModule* Patch::finalOutput() const {
  for (const auto& m : modules)
    if (m.type == "io.final") return &m;
  return nullptr;
}

PatchModule* Patch::finalOutput() {
  return const_cast<PatchModule*>(static_cast<const Patch&>(*this).finalOutput());
}

int Patch::finalChannelOf(const std::string& outputId) const {
  const auto* final = finalOutput();
  if (!final) return -1;
  const PortRef left{outputId, "l"};
  for (int k = 0; k < kFinalChannels; ++k) {
    const PortRef input{final->id, "l" + std::to_string(k + 1)};
    for (const auto& cable : cables)
      if (cable.from == left && cable.to == input) return k;
  }
  return -1;
}

std::string Patch::ensureFinalOutput() {
  const auto* existing = finalOutput();
  const auto id = existing ? existing->id : addFinalModule(*this);
  wireFinalOutputs(*this, id);
  return id;
}

std::vector<PatchMixerChannel> Patch::mixerChannels() const {
  std::vector<PatchMixerChannel> channels;
  const auto* final = finalOutput();
  if (!final) {
    for (const auto& module : modules)
      if (module.type == "io.out") channels.push_back({module.id, -1, {}, {}});
    return channels;
  }
  std::array<PatchMixerChannel, kFinalChannels> inputs;
  const auto& def = *findModule("io.final");
  for (const auto& cable : cables) {
    if (cable.to.module != final->id) continue;
    const int channel = finalAudioChannel(def, cable.to.port);
    if (channel < 0) continue;
    auto& input = inputs[size_t(channel)];
    (cable.to.port.front() == 'l' ? input.left : input.right) = cable.from.module;
  }
  for (int channel = 0; channel < kFinalChannels; ++channel) {
    auto& input = inputs[size_t(channel)];
    if (input.left.empty() && input.right.empty()) continue;
    input.module = final->id;
    input.input = channel;
    channels.push_back(std::move(input));
  }
  return channels;
}

PresetMerge Patch::addPreset(const Patch& other) {
  PresetMerge result;
  const auto& noteDef = *findModule("io.note");
  const auto incomingNotes = other.noteIns();
  const auto* incomingOut = firstOutput(other);
  if (modules.empty()) {
    *this = other;
    result.ok = true;
    if (!incomingNotes.empty()) {
      result.firstNoteIn = incomingNotes.front();
      result.channel = int(find(result.firstNoteIn)->param(noteDef, noteDef.paramIndex("channel")));
    }
    if (incomingOut) result.finalChannel = finalChannelOf(incomingOut->id);
    return result;
  }

  auto noteIds = noteIns();
  if (noteIds.size() + incomingNotes.size() > kMaxNoteIns) {
    result.error = "A patch holds at most 8 Note Ins";
    return result;
  }

  // Work on a copy until all imported channels and Outputs have room.
  Patch merged = *this;
  moveSingleNoteInOffAll(merged, noteIds);
  const auto inherit = [&](PatchModule& note, const char* key, float value) {
    if (note.param(noteDef, noteDef.paramIndex(key)) == 0.f) note.params[key] = value;
  };
  if (glide > 0.f) {
    for (const auto& id : noteIds) inherit(*merged.find(id), "glide", glide);
    merged.glide = 0.f;
  }

  const auto& macroDef = *findModule("io.macros");
  const int pageParam = macroDef.paramIndex("page");
  std::array<bool, kMacroPages> usedPages{};
  for (const auto& m : modules)
    if (m.type == "io.macros") usedPages[size_t(m.param(macroDef, pageParam))] = true;

  const auto* incomingFinal = other.finalOutput();
  const auto baseBounds = boundsOf(*this);
  const auto otherBounds = boundsOf(other, incomingFinal);
  const float dx = baseBounds.left - otherBounds.left;
  const float dy = baseBounds.bottom + 80.f - otherBounds.top;
  std::map<std::string, std::string> renamed;
  std::map<std::string, size_t> overflowMacroSlots;
  for (const auto& src : other.modules) {
    if (&src == incomingFinal) continue;
    PatchModule m = src;
    if (merged.find(m.id)) m.id = merged.uniqueId(m.id.substr(0, m.id.find_last_not_of("0123456789") + 1));
    renamed[src.id] = m.id;
    m.x += dx;
    m.y += dy;
    if (m.type == "io.note") {
      inherit(m, "voices", float(other.polyphony));
      inherit(m, "mode", float(int(other.voiceMode) + 1));
      inherit(m, "glide", other.glide);
      inherit(m, "bend", other.bendRange);
      assignNoteChannel(merged, noteIds, m);
      noteIds.push_back(m.id);
    } else if (m.type == "io.macros") {
      const size_t from = size_t(m.param(macroDef, pageParam)) * 8;
      const auto free = std::find(usedPages.begin(), usedPages.end(), false);
      if (free == usedPages.end()) {
        overflowMacroSlots.emplace(m.id, from);
        m.params["page"] = 0.f;
      } else {
        const size_t page = size_t(free - usedPages.begin());
        m.params["page"] = float(page);
        *free = true;
        std::copy_n(other.macros.begin() + from, 8, merged.macros.begin() + page * 8);
        std::copy_n(other.macroNames.begin() + from, 8, merged.macroNames.begin() + page * 8);
      }
    }
    merged.modules.push_back(std::move(m));
  }
  const auto firstNoteIn = incomingNotes.empty() ? std::string{} : renamed.at(incomingNotes.front());
  const auto rewriteId = [&](std::string& id) {
    const auto it = renamed.find(id);
    if (it != renamed.end()) id = it->second;
  };
  std::set<std::string> importedOutputs;
  for (size_t i = modules.size(); i < merged.modules.size(); ++i) {
    auto& m = merged.modules[i];
    if (m.type == "io.note") continue;
    if (m.type == "io.out") importedOutputs.insert(m.id);
    if (incomingNotes.empty() || m.part.empty()) m.part = firstNoteIn;
    else rewriteId(m.part);
  }

  const auto* existing = merged.finalOutput();
  const auto finalId = existing ? existing->id : addFinalModule(merged);
  std::map<std::string, std::string> finalPorts;
  if (incomingFinal) {
    // Unmapped references to the removed mixer should be reported by sanitize,
    // even if the original id is now occupied by another module.
    renamed[incomingFinal->id] = merged.uniqueId("removedFinal");
    const auto incomingChannels = usedFinalChannels(other, incomingFinal->id);
    auto used = usedFinalChannels(merged, finalId);
    const auto& def = *findModule("io.final");
    auto& mixer = *merged.find(finalId);
    for (int k = 0; k < kFinalChannels; ++k) {
      if (!incomingChannels[size_t(k)]) continue;
      const int dest = takeFinalChannel(used);
      if (dest < 0) {
        result.error = "Final Output has no free channel";
        return result;
      }
      const auto from = std::to_string(k + 1), to = std::to_string(dest + 1);
      finalPorts["l" + from] = "l" + to;
      finalPorts["r" + from] = "r" + to;
      finalPorts["lvl" + from] = "lvl" + to;
      const auto sourceLevelPort = paramPortKey("lvl" + from);
      const auto destLevelPort = paramPortKey("lvl" + to);
      finalPorts[sourceLevelPort] = destLevelPort;
      const auto amount = incomingFinal->inputAmounts.find(sourceLevelPort);
      if (amount != incomingFinal->inputAmounts.end()) mixer.inputAmounts[destLevelPort] = amount->second;
      for (const auto* key : {"lvl", "pan", "mute"})
        mixer.params[key + to] = incomingFinal->param(def, def.paramIndex(key + from));
    }
  }
  const auto rewriteTarget = [&](PortRef& target) {
    if (incomingFinal && target.module == incomingFinal->id) {
      const auto it = finalPorts.find(target.port);
      if (it != finalPorts.end()) {
        target = {finalId, it->second};
        return;
      }
    }
    rewriteId(target.module);
  };
  for (auto cable : other.cables) {
    rewriteId(cable.from.module);
    rewriteTarget(cable.to);
    merged.cables.push_back(std::move(cable));
  }
  for (auto route : other.mods) {
    rewriteId(route.from.module);
    rewriteTarget(route.to);
    merged.mods.push_back(std::move(route));
  }
  for (const auto& kv : other.sequencers) {
    std::string id = kv.first;
    rewriteId(id);
    merged.sequencers[id] = kv.second;
  }
  merged.name += " + " + other.name;
  auto problems = merged.sanitize();
  // Allocate after sanitize so links to the removed mixer do not affect routing.
  if (!wireFinalOutputs(merged, finalId, &importedOutputs)) {
    result.error = "Final Output has no free channel";
    return result;
  }
  bakeOverflowMacros(merged, other, macroDef, overflowMacroSlots, problems);

  merged.enableConnectedAmounts();
  result.problems = std::move(problems);
  result.firstNoteIn = firstNoteIn;
  if (const auto* first = merged.find(firstNoteIn))
    result.channel = int(first->param(noteDef, noteDef.paramIndex("channel")));
  if (incomingOut) result.finalChannel = merged.finalChannelOf(renamed.at(incomingOut->id));
  result.ok = true;
  *this = std::move(merged);
  return result;
}

PatchModule* Patch::find(const std::string& id) {
  for (auto& m : modules)
    if (m.id == id) return &m;
  return nullptr;
}
const PatchModule* Patch::find(const std::string& id) const {
  for (const auto& m : modules)
    if (m.id == id) return &m;
  return nullptr;
}

Rate Patch::rateOf(const PatchModule& m) const {
  const ModuleDef* d = findModule(m.type);
  if (!d) return Rate::Global;
  if (d->rateSelectable) return m.global ? Rate::Global : Rate::Voice;
  return d->rate;
}

namespace {
const char* noteOutputFor(Normal n) {
  switch (n) {
    case Normal::Pitch: return "pitch";
    case Normal::Gate: return "gate";
    case Normal::Velocity: return "vel";
    default: return nullptr;
  }
}
}  // namespace

int Patch::wireNoteInputs(const std::string& moduleId) {
  const PatchModule* m = find(moduleId);
  if (!m) return 0;
  const ModuleDef* d = findModule(m->type);
  if (!d || m->type == "io.note" || m->type == "io.lastnote") return 0;
  const bool voice = rateOf(*m) == Rate::Voice;
  const float mx = m->x, my = m->y;
  std::string part = partOf(*m);
  int added = 0;
  for (const auto& in : d->inputs) {
    const char* out = noteOutputFor(in.normal);
    if (!out) continue;
    bool connected = false;
    for (const auto& c : cables)
      if (c.to.module == moduleId && c.to.port == in.key) connected = true;
    if (connected) continue;
    const char* type = voice ? "io.note" : "io.lastnote";
    std::string src = voice ? part : std::string{};
    if (!voice) {
      for (const auto& pm : modules)
        if (pm.type == type && partOf(pm) == part) src = pm.id;
    }
    if (src.empty()) {
      PatchModule nm;
      nm.type = type;
      nm.id = uniqueId(voice ? "note" : "lastnote");
      if (!voice) nm.part = part;
      float left = mx;
      for (const auto& pm : modules) left = std::min(left, pm.x);
      nm.x = left - patchCardWidth(*findModule(type)) - 54.f;
      nm.y = voice ? my : my + 200;
      modules.push_back(nm);
      src = nm.id;
      if (voice) part = src;
    }
    cables.push_back(Cable{PortRef{src, out}, PortRef{moduleId, in.key}});
    enableCableAmounts(cables.back());
    ++added;
  }
  return added;
}

int Patch::wireAllNoteInputs() {
  std::vector<std::string> ids;
  for (const auto& m : modules) ids.push_back(m.id);
  int n = 0;
  for (const auto& id : ids) n += wireNoteInputs(id);
  return n;
}

void Patch::enableCableAmounts(const Cable& cable) {
  const auto enable = [&](const PortRef& ref, bool input) {
    PatchModule* module = find(ref.module);
    const ModuleDef* def = module ? findModule(module->type) : nullptr;
    if (!def) return;
    const int index = input ? def->inputIndex(ref.port) : def->outputIndex(ref.port);
    const auto& ports = input ? def->inputs : def->outputs;
    if (index < 0 || ports[size_t(index)].kind == PortKind::Audio) return;
    auto& amounts = input ? module->inputAmounts : module->outputAmounts;
    amounts.emplace(ref.port, 1.f);
  };
  enable(cable.from, false);
  enable(cable.to, true);
}

void Patch::enableModRouteAmounts(const ModRoute& route) {
  enableCableAmounts({route.from, {route.to.module, paramPortKey(route.to.port)}});
}

void Patch::enableConnectedAmounts() {
  for (const auto& cable : cables) enableCableAmounts(cable);
  for (const auto& route : mods) enableModRouteAmounts(route);
}

std::string Patch::uniqueId(const std::string& stem) const {
  std::string base = stem.empty() ? "m" : stem;
  for (int i = 1;; ++i) {
    const std::string id = base + std::to_string(i);
    if (!find(id)) return id;
  }
}

std::vector<std::string> Patch::sanitize() {
  std::vector<std::string> dropped;
  polyphony = std::clamp(polyphony, 1, kMaxLanes);
  if (!std::isfinite(glide)) glide = 0;
  glide = std::clamp(glide, 0.f, 10.f);
  if (!std::isfinite(bendRange)) bendRange = 2;
  bendRange = std::clamp(bendRange, 0.f, 96.f);
  if (!std::isfinite(tempo)) tempo = 120;
  tempo = std::clamp(tempo, 20.f, 300.f);
  for (auto& m : macros) m = std::isfinite(m) ? std::clamp(m, 0.f, 1.f) : 0.f;

  // Modules: known type, unique id, singleton respected, params clamped.
  std::set<std::string> ids, singletons, noteIds;
  std::vector<PatchModule> kept;
  for (auto& m : modules) {
    const ModuleDef* d = findModule(m.type);
    if (!d) {
      dropped.push_back("module " + m.id + ": unknown type " + m.type);
      continue;
    }
    if (m.id.empty() || ids.count(m.id)) {
      dropped.push_back("module " + m.id + ": duplicate or empty id");
      continue;
    }
    if (d->singleton && !singletons.insert(d->type).second) {
      dropped.push_back("module " + m.id + ": only one " + d->name + " allowed");
      continue;
    }
    if (m.type == "io.note") {
      if (noteIds.size() == kMaxNoteIns) {
        dropped.push_back("module " + m.id + ": only eight Note Ins allowed");
        continue;
      }
      noteIds.insert(m.id);
      m.part.clear();
    } else {
      m.source.clear();
    }
    if (!d->rateSelectable) m.global = d->rate == Rate::Global;
    std::map<std::string, float> params;
    for (const auto& kv : m.params) {
      const int i = d->paramIndex(kv.first);
      if (i < 0) {
        dropped.push_back("param " + m.id + "." + kv.first + ": unknown");
        continue;
      }
      params[kv.first] = d->params[size_t(i)].clampValue(kv.second);
    }
    m.params = std::move(params);
    const auto sanitizeAmounts = [&](std::map<std::string, float>& amounts, const std::vector<PortSpec>& ports) {
      for (auto it = amounts.begin(); it != amounts.end();) {
        const auto port = std::find_if(ports.begin(), ports.end(), [&](const PortSpec& p) {
          return p.key == it->first;
        });
        if (port == ports.end() || port->kind == PortKind::Audio) {
          dropped.push_back("amount " + m.id + "." + it->first + ": no such modulation port");
          it = amounts.erase(it);
        } else {
          it->second = clampPortAmount(it->second);
          ++it;
        }
      }
    };
    sanitizeAmounts(m.inputAmounts, d->inputs);
    sanitizeAmounts(m.outputAmounts, d->outputs);
    ids.insert(m.id);
    kept.push_back(std::move(m));
  }
  modules = std::move(kept);
  for (auto& m : modules)
    if (!m.part.empty() && !noteIds.count(m.part)) m.part.clear();
  for (auto it = sequencers.begin(); it != sequencers.end();) {
    if (!noteIds.count(it->first)) {
      dropped.push_back("sequencer " + it->first + ": no such Note In");
      it = sequencers.erase(it);
    } else {
      it->second = seq::sanitized(it->second);
      ++it;
    }
  }

  // Cables: existing output -> existing input, one cable per input.
  std::set<std::pair<std::string, std::string>> usedInputs;
  std::vector<Cable> cablesKept;
  for (auto& c : cables) {
    const PatchModule* a = find(c.from.module);
    const PatchModule* b = find(c.to.module);
    const ModuleDef* da = a ? findModule(a->type) : nullptr;
    const ModuleDef* db = b ? findModule(b->type) : nullptr;
    const std::string desc = c.from.module + "." + c.from.port + " -> " + c.to.module + "." + c.to.port;
    if (!da || !db || da->outputIndex(c.from.port) < 0 || db->inputIndex(c.to.port) < 0) {
      dropped.push_back("cable " + desc + ": no such port");
      continue;
    }
    if (!usedInputs.insert({c.to.module, c.to.port}).second) {
      dropped.push_back("cable " + desc + ": input already connected");
      continue;
    }
    cablesKept.push_back(std::move(c));
  }
  cables = std::move(cablesKept);

  // Modulation: existing output -> parameter, one route per (source, param).
  std::set<std::string> routes;
  std::vector<ModRoute> modsKept;
  for (auto& r : mods) {
    const PatchModule* a = find(r.from.module);
    const PatchModule* b = find(r.to.module);
    const ModuleDef* da = a ? findModule(a->type) : nullptr;
    const ModuleDef* db = b ? findModule(b->type) : nullptr;
    const std::string desc = r.from.module + "." + r.from.port + " ~> " + r.to.module + "." + r.to.port;
    const int pi = db ? db->paramIndex(r.to.port) : -1;
    if (!da || pi < 0 || !db->params[size_t(pi)].modulatable || da->outputIndex(r.from.port) < 0) {
      dropped.push_back("mod " + desc + ": no such port or parameter");
      continue;
    }
    if (!std::isfinite(r.depth)) r.depth = 0;
    r.depth = std::clamp(r.depth, -1.f, 1.f);
    if (!routes.insert(desc).second) {
      dropped.push_back("mod " + desc + ": duplicate");
      continue;
    }
    modsKept.push_back(std::move(r));
  }
  mods = std::move(modsKept);
  return dropped;
}

namespace {
Json portJson(const PortRef& p) {
  Json a = Json::array();
  a.push(p.module);
  a.push(p.port);
  return a;
}
PortRef portFrom(const Json& j) { return PortRef{j[size_t(0)].asString(), j[size_t(1)].asString()}; }

void writeAmounts(Json& module, const char* field, const std::map<std::string, float>& amounts) {
  Json values = Json::object();
  for (const auto& kv : amounts) values.set(kv.first, clampPortAmount(kv.second));
  if (values.size()) module.set(field, std::move(values));
}

void readAmounts(const Json& values, std::map<std::string, float>& amounts) {
  for (const auto& kv : values.members())
    if (kv.second.isNumber()) amounts[kv.first] = float(kv.second.asNumber());
}

void expandLegacyLayout(std::vector<PatchModule>& modules, bool horizontal) {
  struct Card {
    float* position;
    float original, oldExtent, newExtent;
  };
  std::vector<Card> cards;
  cards.reserve(modules.size());
  for (auto& m : modules) {
    const auto* d = findModule(m.type);
    if (!d) continue;
    // The ADSR's Slope CV input came later, so it was not on the card these files were laid out with.
    const size_t oldInputs = size_t(d->dspInputCount()) - (m.type == "env.adsr" ? 1 : 0);
    const size_t oldRows = std::max<size_t>(1, std::max(oldInputs, d->outputs.size()));
    float& position = horizontal ? m.x : m.y;
    cards.push_back({&position, position, horizontal ? 176.f : 32.f + 18.f * float(oldRows),
                     horizontal ? patchCardWidth(*d) : patchCardHeight(*d)});
  }
  std::stable_sort(cards.begin(), cards.end(), [](const Card& a, const Card& b) { return a.original < b.original; });
  // Preserve each original gap where cards were separated on this axis.
  for (size_t i = 0; i < cards.size(); ++i) {
    for (size_t j = 0; j < i; ++j) {
      const float gap = cards[i].original - cards[j].original - cards[j].oldExtent;
      if (gap >= 0) {
        *cards[i].position = std::max(*cards[i].position, *cards[j].position + cards[j].newExtent + gap);
      }
    }
  }
}
}  // namespace

Json Patch::toJson() const {
  Json j = Json::object();
  j.set("format", "alembic.patch");
  j.set("version", kFormatVersion);
  j.set("name", name);
  j.set("category", category);
  j.set("polyphony", polyphony);
  j.set("voiceMode", voiceModeName(voiceMode));
  j.set("glide", glide);
  j.set("bendRange", bendRange);
  j.set("tempo", tempo);
  Json mac = Json::array();
  for (int i = 0; i < kMacroCount; ++i) {
    Json m = Json::object();
    m.set("value", macros[size_t(i)]);
    if (!macroNames[size_t(i)].empty()) m.set("name", macroNames[size_t(i)]);
    mac.push(std::move(m));
  }
  j.set("macros", std::move(mac));
  Json ms = Json::array();
  for (const auto& m : modules) {
    Json o = Json::object();
    o.set("id", m.id);
    o.set("type", m.type);
    o.set("x", m.x);
    o.set("y", m.y);
    if (m.type == "io.note" && !m.source.empty()) o.set("source", m.source);
    if (m.type != "io.note" && !m.part.empty()) o.set("part", m.part);
    const ModuleDef* d = findModule(m.type);
    if (d && d->rateSelectable) o.set("global", m.global);
    Json p = Json::object();
    for (const auto& kv : m.params) p.set(kv.first, kv.second);
    o.set("params", std::move(p));
    writeAmounts(o, "inputAmounts", m.inputAmounts);
    writeAmounts(o, "outputAmounts", m.outputAmounts);
    ms.push(std::move(o));
  }
  j.set("modules", std::move(ms));
  Json cs = Json::array();
  for (const auto& c : cables) {
    Json o = Json::object();
    o.set("from", portJson(c.from));
    o.set("to", portJson(c.to));
    cs.push(std::move(o));
  }
  j.set("cables", std::move(cs));
  Json rs = Json::array();
  for (const auto& r : mods) {
    Json o = Json::object();
    o.set("from", portJson(r.from));
    o.set("to", portJson(r.to));
    o.set("depth", r.depth);
    rs.push(std::move(o));
  }
  j.set("mods", std::move(rs));
  if (launchpad.isObject()) j.set("launchpad", launchpad);
  if (keyScale >= 0) {
    Json key = Json::object();
    key.set("tonic", keyTonic);
    key.set("scale", keyScale);
    j.set("key", std::move(key));
  }
  if (!sequencers.empty()) {
    Json sq = Json::object();
    for (const auto& kv : sequencers) sq.set(kv.first, seq::toJson(kv.second));
    j.set("sequencers", std::move(sq));
  }
  return j;
}

Patch Patch::fromJson(const Json& j, std::vector<std::string>* problems) {
  Patch p;
  if (j["format"].asString("alembic.patch") != "alembic.patch" && problems)
    problems->push_back("format is not alembic.patch");
  p.name = j["name"].asString("Untitled");
  p.category = j["category"].asString("User");
  p.polyphony = j["polyphony"].asInt(8);
  p.voiceMode = voiceModeFromName(j["voiceMode"].asString("poly"));
  p.glide = float(j["glide"].asNumber(0));
  p.bendRange = float(j["bendRange"].asNumber(2));
  p.tempo = float(j["tempo"].asNumber(120));
  const Json& mac = j["macros"];
  for (size_t i = 0; i < size_t(kMacroCount) && i < mac.size(); ++i) {
    if (mac[i].isNumber()) {
      p.macros[i] = float(mac[i].asNumber());
    } else {
      p.macros[i] = float(mac[i]["value"].asNumber(0));
      p.macroNames[i] = mac[i]["name"].asString("");
    }
  }
  for (const auto& m : j["modules"].items()) {
    PatchModule pm;
    pm.id = m["id"].asString("");
    pm.type = m["type"].asString("");
    pm.x = float(m["x"].asNumber(0));
    pm.y = float(m["y"].asNumber(0));
    if (!std::isfinite(pm.x)) pm.x = 0;
    if (!std::isfinite(pm.y)) pm.y = 0;
    pm.global = m["global"].asBool(false);
    pm.source = m["source"].asString("");
    pm.part = m["part"].asString("");
    for (const auto& kv : m["params"].members())
      if (kv.second.isNumber() || kv.second.isBool()) pm.params[kv.first] = float(kv.second.asNumber());
    readAmounts(m["inputAmounts"], pm.inputAmounts);
    readAmounts(m["outputAmounts"], pm.outputAmounts);
    p.modules.push_back(std::move(pm));
  }
  for (const auto& c : j["cables"].items()) p.cables.push_back(Cable{portFrom(c["from"]), portFrom(c["to"])});
  for (const auto& r : j["mods"].items())
    p.mods.push_back(ModRoute{portFrom(r["from"]), portFrom(r["to"]), float(r["depth"].asNumber(0.25))});
  if (j["launchpad"].isObject()) p.launchpad = j["launchpad"];
  if (j["key"].isObject()) {
    const int scale = j["key"]["scale"].asInt(-1);
    if (scale >= 0) {
      p.keyScale = scale;
      p.keyTonic = std::clamp(j["key"]["tonic"].asInt(0), 0, 11);
    }
  }
  for (const auto& kv : j["sequencers"].members()) p.sequencers[kv.first] = seq::fromJson(kv.second);
  auto dropped = p.sanitize();
  if (problems) problems->insert(problems->end(), dropped.begin(), dropped.end());
  const int version = j["version"].asInt(1);
  if (version < 3) {
    expandLegacyLayout(p.modules, true);
    expandLegacyLayout(p.modules, false);
  }
  if (version < 2) p.wireAllNoteInputs();
  if (version < 4) p.enableConnectedAmounts();
  return p;
}

}  // namespace alembic
