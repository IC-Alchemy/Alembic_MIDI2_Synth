#include "core/patch.h"

#include <algorithm>
#include <cmath>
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

std::string Patch::addNoteIn(float x, float y) {
  const auto ids = noteIns();
  if (ids.size() >= kMaxNoteIns) return {};
  PatchModule note;
  note.id = uniqueId("note");
  note.type = "io.note";
  note.x = x;
  note.y = y;
  const auto& def = *findModule(note.type);
  const int channel = def.paramIndex("channel"), group = def.paramIndex("group");
  if (!ids.empty()) {
    auto& last = *find(ids.back());
    if (ids.size() == 1 && last.param(def, channel) == 0.f) last.params["channel"] = 1.f;
    note.source = last.source;
    const float groupValue = last.param(def, group);
    if (groupValue) note.params["group"] = groupValue;
    std::array<bool, 17> used{};
    for (const auto& id : ids) {
      const auto& other = *find(id);
      if (other.source == note.source && other.param(def, group) == groupValue)
        used[size_t(other.param(def, channel))] = true;
    }
    const auto free = std::find(used.begin() + 1, used.end(), false);
    note.params["channel"] = free == used.end() ? 1.f : float(free - used.begin());
  }
  modules.push_back(std::move(note));
  return modules.back().id;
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
    const size_t oldRows = std::max<size_t>(1, std::max(size_t(d->dspInputCount()), d->outputs.size()));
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
