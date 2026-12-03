#include "host/module_suggest.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <utility>

#include "host/presets.h"

namespace alembic {
namespace {

// Category order of the module browser (src/win/app_window.cpp kCategories).
const char* const kCategoryOrder[] = {"I/O",        "Sources", "Physical",   "Filters", "Shapers", "Envelopes",
                                      "Modulation", "Utility", "Sequencing", "Effects", "Dynamics"};

int categoryRank(const std::string& c) {
  int i = 0;
  for (const char* k : kCategoryOrder) {
    if (c == k) return i;
    ++i;
  }
  return i;
}

// Interpolation constants: a level's own data gets weight n/(n+K), K in cables.
// Most ports of one module type have fewer than ten preset cables, so their
// exact counts are noisy; with K = 16 a port's own data outweighs its category
// once it has more than 16 cables (osc.basic.out has 24, osc.fbfm.out 9). The Sources requirement (a VCA and a filter in the top 3 of
// every Sources audio output) holds for K0 in 12..32 and decay in 0.4..0.6.
constexpr double kExactK = 16;    // L0 (type, port)
constexpr double kCategoryK = 8;  // L1 (category, kind); categories pool 50+ cables

// Signal-chain walk: credit passed to the next stage through a pass-through
// module, and how many such stages. In the presets an oscillator's chain is
// typically [Mixer ->] VCA -> [Drive ->] filter -> Voice Out, so the filter is
// usually one stage behind the VCA. Merge nodes do not use up a hop.
constexpr double kChainDecay = 0.5;
constexpr int kChainHops = 2;
constexpr int kMaxDepth = 6;  // bounds the walk through feedback loops

// The share of a cable's credit a merge node fed by f modules keeps for itself.
double own(int f) { return 1.0 / f; }

char kindChar(PortKind k) { return char('0' + int(k)); }

using Key = std::pair<std::string, std::string>;  // (type, port) on the suggested side

struct Cell {
  double w = 0;  // evidence
  int seen = 0;  // cables credited (directly or further along the signal chain)
};

struct Dist {
  double total = 0;  // sum of cells' evidence
  int n = 0;         // raw cables observed in this context
  std::map<Key, Cell> cells;
};

enum Dir { kFwd = 0, kRev = 1 };  // drag from an output / from an input

struct Stats {
  std::map<std::string, Dist> level[2][3];
  bool kindPair[4][4] = {};  // [out kind][in kind] seen in a preset cable
};

std::string ctxKey(int level, const ModuleDef& d, const PortSpec& p) {
  switch (level) {
    case 0: return d.type + '\n' + p.key;
    case 1: return d.category + '\n' + kindChar(p.kind);
    default: return std::string(1, kindChar(p.kind));
  }
}

// One end of a cable, resolved against the registry.
struct End {
  const ModuleDef* def;
  const PortSpec* port;
};

struct Wire {
  std::string fromId, toId;
  End from, to;
};

// An input that sets one of the module's parameters (param:<key>), not a DSP signal input.
bool isParam(const End& e) { return e.port->paramIndex >= 0; }

Stats mine() {
  Stats s;
  for (const Patch& patch : factoryPatches(FactorySet::All)) {
    const bool combined = patch.category == "Combos" || patch.category == "Ensembles";
    std::map<std::string, const ModuleDef*> defs;
    for (const auto& m : patch.modules)
      if (const ModuleDef* d = findModule(m.type)) defs[m.id] = d;

    std::vector<Wire> wires;
    auto addWire = [&](const PortRef& from, const PortRef& to, const std::string& inputKey) {
      auto a = defs.find(from.module), b = defs.find(to.module);
      if (a == defs.end() || b == defs.end()) return;
      // Combined presets copy the wiring of their source presets. Count only
      // their new links between parts or through the shared mixer.
      if (combined && a->second->type != "io.final" && b->second->type != "io.final" &&
          patch.partOf(*patch.find(from.module)) == patch.partOf(*patch.find(to.module)))
        return;
      const int oi = a->second->outputIndex(from.port), ii = b->second->inputIndex(inputKey);
      if (oi < 0 || ii < 0) return;
      wires.push_back({from.module, to.module,
                       {a->second, &a->second->outputs[size_t(oi)]},
                       {b->second, &b->second->inputs[size_t(ii)]}});
    };
    for (const Cable& c : patch.cables) addWire(c.from, c.to, c.to.port);
    // A modulation route is a connection too: it draws and patches as a cable into the
    // target's parameter socket (param:<key>).
    for (const ModRoute& r : patch.mods) addWire(r.from, r.to, paramPortKey(r.to.port));

    // Cables between the same two instances share one unit (stereo pairs). Parameter
    // sockets are left out: each one is its own connection (Cutoff and Res from one LFO).
    std::map<std::pair<std::string, std::string>, int> pairCables;
    // Distinct source instances feeding each (instance, input kind), on signal inputs only.
    std::map<std::pair<std::string, int>, std::set<std::string>> feeders;
    for (const Wire& w : wires) {
      s.kindPair[int(w.from.port->kind)][int(w.to.port->kind)] = true;
      if (isParam(w.to)) continue;
      ++pairCables[{w.fromId, w.toId}];
      feeders[{w.toId, int(w.to.port->kind)}].insert(w.fromId);
    }
    auto weight = [&](const Wire& w) { return isParam(w.to) ? 1.0 : 1.0 / pairCables[{w.fromId, w.toId}]; };
    auto fanIn = [&](const std::string& id, PortKind k) {
      auto it = feeders.find({id, int(k)});
      return it == feeders.end() ? 0 : int(it->second.size());
    };
    auto credit = [&](Dir dir, const End& ctx, const End& cand, double w, bool countCable) {
      for (int l = 0; l < 3; ++l) {
        Dist& d = s.level[dir][l][ctxKey(l, *ctx.def, *ctx.port)];
        Cell& c = d.cells[{cand.def->type, cand.port->key}];
        c.w += w;
        ++c.seen;
        d.total += w;
        if (countCable) ++d.n;
      }
    };

    // Follows the signal from `ctx` along wire `x` (downstream for kFwd, upstream
    // for kRev). The module at the far end gets `mass`, or its own(f) share if it
    // merges f > 1 modules; the rest of a merge passes through it without using a
    // hop, and a pass-through module (one with an output of the kind it was
    // entered by) hands kChainDecay of the mass on to the next stage, at most
    // kChainHops times. A parameter socket is the end of the line: it sets a
    // parameter, so nothing passes through it, either way.
    std::function<void(Dir, const End&, const Wire&, double, int, int)> walk =
        [&](Dir dir, const End& ctx, const Wire& x, double mass, int hops, int depth) {
          const bool fwd = dir == kFwd;
          const std::string& id = fwd ? x.toId : x.fromId;
          const PortKind kind = fwd ? x.to.port->kind : x.from.port->kind;
          const bool intoParam = fwd && isParam(x.to);
          const int f = intoParam ? 0 : fanIn(id, kind);
          const double keep = f > 1 ? own(f) : 1.0;
          credit(dir, ctx, fwd ? x.to : x.from, mass * keep, depth == 0);
          if (intoParam || depth >= kMaxDepth) return;
          double pass = 0;
          int nextHops = hops;
          if (f > 1) {
            pass = mass * (1.0 - keep);
          } else if (hops > 0) {
            pass = mass * kChainDecay;
            nextHops = hops - 1;
          }
          if (pass <= 0) return;
          std::vector<const Wire*> on;
          double onW = 0;
          for (const Wire& y : wires) {
            const bool links = fwd ? (y.fromId == id && y.from.port->kind == kind)
                                   : (y.toId == id && y.to.port->kind == kind && !isParam(y.to));
            if (links) on.push_back(&y), onW += weight(y);
          }
          for (const Wire* y : on) walk(dir, ctx, *y, pass * weight(*y) / onW, nextHops, depth + 1);
        };

    for (const Wire& w : wires) {
      walk(kFwd, w.from, w, weight(w), kChainHops, 0);  // dragged from w.from's output
      walk(kRev, w.to, w, weight(w), kChainHops, 0);    // dragged from w.to's input
    }
  }
  return s;
}

const Stats& stats() {
  static const Stats s = mine();  // thread-safe initialisation (C++11 magic statics)
  return s;
}

const Dist* findDist(Dir dir, int level, const std::string& key) {
  const auto& m = stats().level[dir][level];
  auto it = m.find(key);
  return it == m.end() ? nullptr : &it->second;
}

}  // namespace

bool kindsCompatible(PortKind out, PortKind in) {
  return out == in || stats().kindPair[int(out)][int(in)];
}

std::vector<ModuleSuggestion> suggestModules(const std::string& type, const std::string& port, bool fromOutput,
                                             const Patch* patch) {
  std::vector<ModuleSuggestion> out;
  const ModuleDef* src = findModule(type);
  if (!src) return out;
  const int pi = fromOutput ? src->outputIndex(port) : src->inputIndex(port);
  if (pi < 0) return out;
  const PortSpec& sp = fromOutput ? src->outputs[size_t(pi)] : src->inputs[size_t(pi)];
  const Dir dir = fromOutput ? kFwd : kRev;

  const Dist* dist[3];
  double lambda[3];
  for (int l = 0; l < 3; ++l) {
    dist[l] = findDist(dir, l, ctxKey(l, *src, sp));
    const double n = dist[l] ? dist[l]->n : 0;
    const double K = l == 0 ? kExactK : kCategoryK;
    lambda[l] = l == 2 ? 1.0 : n / (n + K);
  }

  struct Ranked {
    ModuleSuggestion s;
    double score;
    int cat;
  };
  std::vector<Ranked> ranked;
  const bool noteInsFull = patch && patch->noteIns().size() >= Patch::kMaxNoteIns;
  for (const ModuleDef& d : moduleRegistry()) {
    if (noteInsFull && d.type == "io.note") continue;
    if (patch && d.singleton) {
      const bool present = std::any_of(patch->modules.begin(), patch->modules.end(),
                                       [&](const PatchModule& m) { return m.type == d.type; });
      if (present) continue;
    }
    const auto& ports = fromOutput ? d.inputs : d.outputs;
    double total = 0, best = -1;
    int seen[3] = {};
    const PortSpec* bestPort = nullptr;
    bool bestSameKind = false;
    for (const PortSpec& p : ports) {
      const bool ok = fromOutput ? kindsCompatible(sp.kind, p.kind) : kindsCompatible(p.kind, sp.kind);
      if (!ok) continue;
      double score = 0, rem = 1;
      for (int l = 0; l < 3; ++l) {
        if (dist[l] && dist[l]->total > 0) {
          auto it = dist[l]->cells.find({d.type, p.key});
          if (it != dist[l]->cells.end()) {
            score += rem * lambda[l] * it->second.w / dist[l]->total;
            seen[l] += it->second.seen;
          }
        }
        rem *= 1.0 - lambda[l];
      }
      total += score;
      const bool sameKind = p.kind == sp.kind;
      // Highest score wins; on a tie prefer the dragged port's kind, then declaration order.
      if (!bestPort || score > best || (score == best && sameKind && !bestSameKind)) {
        best = score;
        bestPort = &p;
        bestSameKind = sameKind;
      }
    }
    if (!bestPort) continue;
    Ranked r;
    r.s.def = &d;
    r.s.port = bestPort->key;
    r.s.score = float(total);
    r.s.seen = seen[0] ? seen[0] : seen[1] ? seen[1] : seen[2];
    r.score = total;
    r.cat = categoryRank(d.category);
    ranked.push_back(std::move(r));
  }

  std::sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
    if (a.score != b.score) return a.score > b.score;
    if (a.cat != b.cat) return a.cat < b.cat;
    if (a.s.def->name != b.s.def->name) return a.s.def->name < b.s.def->name;
    return a.s.def->type < b.s.def->type;
  });
  out.reserve(ranked.size());
  for (auto& r : ranked) out.push_back(std::move(r.s));
  return out;
}

int suggestedCount(const std::vector<ModuleSuggestion>& s) {
  int n = 0;
  while (n < int(s.size()) && s[size_t(n)].score > 0) ++n;
  return n;
}

}  // namespace alembic
