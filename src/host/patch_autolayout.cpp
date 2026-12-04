// Tidy: a small layered graph layout for the patch canvas.
//
// The steps follow Sugiyama, Tagawa and Toda (1981), the method behind Graphviz's dot,
// cut down to what a patch of a few dozen modules needs:
//
//   1. Columns. A module's column is the longest cable path to it, as before, so audio
//      still runs left to right. Modules that only feed modulation routes sit one column
//      left of what they modulate.
//   2. Order within each column. Barycenter sweeps: each module moves towards the mean
//      height of the sockets it is cabled to in the column before (sweeping right) or
//      after (sweeping left). Heights come from the real socket positions, so a cable
//      into an audio row and one into the top edge pull differently. Each sweep's order
//      is given heights (step 3) and scored on the cables as the canvas draws them:
//      fewest crossings wins, then the least cable.
//   3. Heights. Each module asks for the height that lines its sockets up with its
//      neighbours'; an isotonic fit (pool adjacent violators) gives every module in a
//      column the closest height to what it asked for without changing the order or
//      overlapping cards. Straight cables where possible, short jogs elsewhere.
//
// A gentle tilt runs through steps 2 and 3: a module that receives more modulation than
// it sends (sockets along its top) leans down; one that sends more than it receives
// (sockets along its bottom) leans up. It is worth a few canvas units per cable, so it
// breaks near-ties and nudges cards, but never outweighs where the cables pull.
//
// Patches with several parts (Note Ins) lay each part out on its own band, stacked top
// to bottom in patch order, with the Final Output to their right. The sweeps are
// O(cables); scoring compares cables pairwise but skips pairs whose bounding boxes
// miss. It runs when Tidy is pressed or a preset is built, never per frame.

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <string>
#include <vector>

#include "core/patch_layout.h"
#include "host/presets.h"

namespace alembic {

namespace {

constexpr float kLeft = 40.f, kTop = 40.f;
constexpr float kColumnGap = 72.f;  // between the widest cards of neighbouring columns
constexpr float kRowGap = 56.f;     // between cards in a column
constexpr float kBandGap = 120.f;   // between parts
constexpr int kSweeps = 6;          // ordering sweeps (each one right, then left)
constexpr int kAlignPasses = 4;     // height passes once the order is fixed

// The tilt: canvas units per unit of (modulation in - modulation out), clamped.
constexpr float kTiltPerCable = 16.f;
constexpr float kMaxTilt = 48.f;

// How hard each kind of connection pulls on the layout.
constexpr float kAudioWeight = 1.f;
constexpr float kSignalWeight = 0.6f;  // CV, gate and pitch cables
constexpr float kRouteWeight = 0.35f;  // modulation routes (drawn dashed)
// When lining heights up, cables on the top and bottom edges pull this much less: they
// help decide the order, but heights should keep the audio path straight.
constexpr float kVerticalAlign = 0.2f;

struct Node {
  PatchModule* module = nullptr;
  float w = 0, h = 0;
  int col = 0;
  float x = 0;     // left, relative to the band
  float y = 0;     // top, relative to the band
  float tilt = 0;  // + leans down, - leans up
};

struct Edge {
  int from = 0, to = 0;       // node indices (from = the output side)
  float fromX = 0, toX = 0;   // socket positions within each card
  float fromY = 0, toY = 0;
  float weight = 1;
  bool route = false;     // a modulation route rather than a cable
  bool vertical = false;  // leaves a bottom socket (anything but audio)
  PatchPoint fromN, toN;  // socket normals and lane, for routing it as the canvas does
  int lane = 0;
};

struct Graph {
  std::vector<Node> nodes;
  std::vector<Edge> edges;
  std::vector<std::vector<int>> incident;  // node -> edge indices
  std::vector<std::vector<int>> columns;   // column -> node indices, top to bottom
};

// Builds the graph for the modules in `members` (indices into p.modules).
Graph buildGraph(Patch& p, const std::vector<size_t>& members) {
  Graph g;
  std::map<std::string, int> byId;
  for (size_t i : members) {
    PatchModule& m = p.modules[i];
    const ModuleDef* d = findModule(m.type);
    if (!d) continue;
    byId[m.id] = int(g.nodes.size());
    Node n;
    n.module = &m;
    n.w = patchCardWidth(*d);
    n.h = patchCardHeight(*d);
    g.nodes.push_back(n);
  }
  std::vector<int> modIn(g.nodes.size(), 0), modOut(g.nodes.size(), 0);
  auto add = [&](const PortRef& from, const std::string& toModule, const std::string& toPort, bool route) {
    const auto a = byId.find(from.module), b = byId.find(toModule);
    if (a == byId.end() || b == byId.end() || a->second == b->second) return;
    const ModuleDef& da = *findModule(g.nodes[size_t(a->second)].module->type);
    const ModuleDef& db = *findModule(g.nodes[size_t(b->second)].module->type);
    const int oi = da.outputIndex(from.port), ii = db.inputIndex(toPort);
    if (oi < 0 || ii < 0) return;
    const PortKind kind = da.outputs[size_t(oi)].kind;
    Edge e;
    e.from = a->second;
    e.to = b->second;
    const PatchJackOffset fo = patchJackOffset(da, size_t(oi), false), to = patchJackOffset(db, size_t(ii), true);
    e.fromX = fo.x;
    e.fromY = fo.y;
    e.toX = to.x;
    e.toY = to.y;
    e.route = route;
    e.vertical = route || kind != PortKind::Audio;
    e.fromN = patchJackNormal(kind, false);
    e.toN = patchJackNormal(db.inputs[size_t(ii)].kind, true);
    e.lane = patchCableLane(from.module, from.port);
    e.weight = route ? kRouteWeight : (kind == PortKind::Audio ? kAudioWeight : kSignalWeight);
    if (route || kind != PortKind::Audio) {
      ++modOut[size_t(e.from)];
      ++modIn[size_t(e.to)];
    }
    g.edges.push_back(e);
  };
  for (const auto& c : p.cables) add(c.from, c.to.module, c.to.port, false);
  for (const auto& r : p.mods) add(r.from, r.to.module, paramPortKey(r.to.port), true);

  g.incident.resize(g.nodes.size());
  for (size_t e = 0; e < g.edges.size(); ++e) {
    g.incident[size_t(g.edges[e].from)].push_back(int(e));
    g.incident[size_t(g.edges[e].to)].push_back(int(e));
  }
  // A hub (Note In, Macros) pulls less on each thing it feeds, or it would drag every
  // receiver to one height.
  for (auto& e : g.edges) {
    const float hubs = float(std::max(g.incident[size_t(e.from)].size(), g.incident[size_t(e.to)].size()));
    e.weight /= std::sqrt(std::max(1.f, hubs / 2.f));
  }
  for (size_t i = 0; i < g.nodes.size(); ++i)
    g.nodes[i].tilt = std::clamp(float(modIn[i] - modOut[i]) * kTiltPerCable, -kMaxTilt, kMaxTilt);
  return g;
}

void assignColumns(Graph& g) {
  const int n = int(g.nodes.size());
  std::vector<int> depth(size_t(n), 0);
  // Longest cable path. Bounded relaxation so feedback loops cannot spin.
  for (int pass = 0; pass < n; ++pass) {
    bool changed = false;
    for (const Edge& ed : g.edges) {
      if (ed.route) continue;
      const int d = depth[size_t(ed.from)] + 1;
      if (d > depth[size_t(ed.to)] && d <= n) {
        depth[size_t(ed.to)] = d;
        changed = true;
      }
    }
    if (!changed) break;
  }
  // Modules only feeding modulation routes sit one column left of their target.
  for (const Edge& ed : g.edges) {
    if (!ed.route) continue;
    if (depth[size_t(ed.from)] == 0) depth[size_t(ed.from)] = std::max(0, depth[size_t(ed.to)] - 1);
  }
  // Compact: no empty columns.
  std::vector<int> used(depth);
  std::sort(used.begin(), used.end());
  used.erase(std::unique(used.begin(), used.end()), used.end());
  g.columns.assign(used.size(), {});
  for (int i = 0; i < n; ++i) {
    const int col = int(std::lower_bound(used.begin(), used.end(), depth[size_t(i)]) - used.begin());
    g.nodes[size_t(i)].col = col;
    g.columns[size_t(col)].push_back(i);  // patch order to start
  }
}

// Places `column` top to bottom in its current order, each card as close to `want[i]`
// (desired top) as it can get without overlapping or reordering: the weighted least
// squares fit, by pool adjacent violators on want minus each card's offset in the stack.
void placeColumn(Graph& g, const std::vector<int>& column, const std::vector<float>& want) {
  struct Block {
    float sum = 0;
    int count = 0;
    size_t first = 0;
    float mean() const { return sum / float(count); }
  };
  std::vector<float> offset(column.size(), 0.f);
  for (size_t i = 1; i < column.size(); ++i)
    offset[i] = offset[i - 1] + g.nodes[size_t(column[i - 1])].h + kRowGap;
  std::vector<Block> blocks;
  for (size_t i = 0; i < column.size(); ++i) {
    blocks.push_back({want[i] - offset[i], 1, i});
    while (blocks.size() > 1 && blocks[blocks.size() - 2].mean() > blocks.back().mean()) {
      Block last = blocks.back();
      blocks.pop_back();
      blocks.back().sum += last.sum;
      blocks.back().count += last.count;
    }
  }
  for (size_t b = 0; b < blocks.size(); ++b) {
    const size_t end = b + 1 < blocks.size() ? blocks[b + 1].first : column.size();
    for (size_t i = blocks[b].first; i < end; ++i) g.nodes[size_t(column[i])].y = blocks[b].mean() + offset[i];
  }
}

// The top `node` would like: its sockets level with the sockets they are cabled to, among
// the neighbours `side` selects (-1 columns to the left, +1 to the right, 0 both).
// Falls back to where it is. The tilt is always added. `align` weakens the top and
// bottom edge cables (see kVerticalAlign).
float wantedTop(const Graph& g, int node, int side, bool align = false) {
  const Node& n = g.nodes[size_t(node)];
  float sum = 0, weight = 0;
  for (int ei : g.incident[size_t(node)]) {
    const Edge& e = g.edges[size_t(ei)];
    const bool out = e.from == node;
    const int other = out ? e.to : e.from;
    const Node& o = g.nodes[size_t(other)];
    if (o.col == n.col) continue;
    if (side < 0 && o.col > n.col) continue;
    if (side > 0 && o.col < n.col) continue;
    const float mine = out ? e.fromY : e.toY, theirs = out ? e.toY : e.fromY;
    const float w = e.weight * (align && e.vertical ? kVerticalAlign : 1.f);
    sum += w * (o.y + theirs - mine);
    weight += w;
  }
  return (weight > 0 ? sum / weight : n.y) + n.tilt;
}

// One ordering step on a column: sort by wanted top, then place.
void orderColumn(Graph& g, int col, int side) {
  auto& column = g.columns[size_t(col)];
  std::vector<std::pair<float, int>> keyed;
  keyed.reserve(column.size());
  for (int node : column) {
    const Node& n = g.nodes[size_t(node)];
    // Sort on the wanted centre, so a tall card and a short one asking for the same
    // socket height are compared fairly.
    keyed.push_back({wantedTop(g, node, side) + n.h * 0.5f, node});
  }
  std::stable_sort(keyed.begin(), keyed.end(),
                   [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<float> want;
  for (size_t i = 0; i < keyed.size(); ++i) {
    column[i] = keyed[i].second;
    want.push_back(keyed[i].first - g.nodes[size_t(keyed[i].second)].h * 0.5f);
  }
  placeColumn(g, column, want);
}

void stackAll(Graph& g) {
  for (const auto& column : g.columns) {
    float y = 0;
    for (int node : column) {
      g.nodes[size_t(node)].y = y;
      y += g.nodes[size_t(node)].h + kRowGap;
    }
  }
}

// Step 3: heights for the current order. Starts from a plain stack each time, so the
// result depends on the order alone.
void alignHeights(Graph& g) {
  stackAll(g);
  for (int pass = 0; pass < kAlignPasses; ++pass) {
    for (const auto& column : g.columns) {
      std::vector<float> want;
      for (int node : column) want.push_back(wantedTop(g, node, 0, true));
      placeColumn(g, column, want);
    }
  }
}

struct Score {
  int crossings = 0;
  float length = 0;
  bool operator<(const Score& o) const {
    return crossings != o.crossings ? crossings < o.crossings : length < o.length - 1.f;
  }
};

// The part of polyline `pts` between `lo` and `hi` units along it.
std::vector<PatchPoint> slice(const std::vector<PatchPoint>& pts, float lo, float hi) {
  std::vector<PatchPoint> out;
  float at = 0;
  for (size_t i = 1; i < pts.size(); ++i) {
    const PatchPoint p = pts[i - 1], q = pts[i];
    const float len = std::hypot(q.x - p.x, q.y - p.y), s0 = at, s1 = at + len;
    at = s1;
    if (len <= 0.f || s1 < lo || s0 > hi) continue;
    const auto along = [&](float s) {
      const float t = std::clamp((s - s0) / len, 0.f, 1.f);
      return PatchPoint{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t};
    };
    if (out.empty()) out.push_back(along(std::max(lo, s0)));
    out.push_back(along(std::min(hi, s1)));
  }
  return out;
}

// The cables as the canvas draws them (patchCableRoute, which app_window.cpp draws and
// hit tests with), flattened to polylines: how many pairs cross, and how much cable
// there is. Cables that share a socket fan out from it rather than cross, so those pairs
// are skipped.
Score score(const Graph& g) {
  struct Line {
    std::vector<PatchPoint> pts;  // the cable less its stubs
    float x0, y0, x1, y1;         // bounding box
    int from, to;
    float fromX, fromY, toX, toY;
  };
  std::vector<Line> lines;
  lines.reserve(g.edges.size());
  std::vector<PatchRect> cards;
  cards.reserve(g.nodes.size());
  for (const Node& n : g.nodes) cards.push_back({n.x, n.y, n.w, n.h});
  std::vector<PatchPoint> flat;
  Score s;
  for (const auto& e : g.edges) {
    const PatchRect &fromCard = cards[size_t(e.from)], &toCard = cards[size_t(e.to)];
    const PatchCablePath path =
        patchCableRoute({fromCard.x + e.fromX, fromCard.y + e.fromY}, e.fromN, {toCard.x + e.toX, toCard.y + e.toY},
                        e.toN, &fromCard, &toCard, e.lane, cards.data(), cards.size());
    flat.clear();
    patchCableFlatten(path, flat);
    float total = 0;
    for (size_t i = 1; i < flat.size(); ++i) total += std::hypot(flat[i].x - flat[i - 1].x, flat[i].y - flat[i - 1].y);
    s.length += total;
    Line l{};
    l.from = e.from;
    l.to = e.to;
    l.fromX = e.fromX;
    l.fromY = e.fromY;
    l.toX = e.toX;
    l.toY = e.toY;
    // Leave the stub at each socket out: cables meeting at one card touch there.
    const float stub = std::min(kPatchCableStub, total * 0.25f);
    l.pts = slice(flat, stub, total - stub);
    l.x0 = l.y0 = 1e9f;
    l.x1 = l.y1 = -1e9f;
    for (const PatchPoint& p : l.pts) {
      l.x0 = std::min(l.x0, p.x);
      l.y0 = std::min(l.y0, p.y);
      l.x1 = std::max(l.x1, p.x);
      l.y1 = std::max(l.y1, p.y);
    }
    lines.push_back(std::move(l));
  }
  auto cross = [](PatchPoint p, PatchPoint q, PatchPoint r, PatchPoint t) {
    auto side = [](PatchPoint o, PatchPoint a, PatchPoint b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    const float d1 = side(r, t, p), d2 = side(r, t, q), d3 = side(p, q, r), d4 = side(p, q, t);
    return ((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0));
  };
  for (size_t i = 0; i < lines.size(); ++i) {
    const Line& l = lines[i];
    for (size_t j = i + 1; j < lines.size(); ++j) {
      const Line& m = lines[j];
      if (l.x1 < m.x0 || m.x1 < l.x0 || l.y1 < m.y0 || m.y1 < l.y0) continue;
      if (l.from == m.from && l.fromX == m.fromX && l.fromY == m.fromY) continue;
      if (l.to == m.to && l.toX == m.toX && l.toY == m.toY) continue;
      bool hit = false;
      for (size_t a = 0; a + 1 < l.pts.size() && !hit; ++a)
        for (size_t b = 0; b + 1 < m.pts.size() && !hit; ++b) hit = cross(l.pts[a], l.pts[a + 1], m.pts[b], m.pts[b + 1]);
      s.crossings += hit;
    }
  }
  return s;
}

// Lays out one band (a part, or the whole patch) and returns its height.
float layoutBand(Patch& p, const std::vector<size_t>& members, float left, float top, float* right) {
  Graph g = buildGraph(p, members);
  if (g.nodes.empty()) {
    if (right) *right = left;
    return 0;
  }
  assignColumns(g);

  // Column x is fixed by which cards share a column.
  std::vector<float> widths(g.columns.size(), 0.f);
  for (const auto& n : g.nodes) widths[size_t(n.col)] = std::max(widths[size_t(n.col)], n.w);
  std::vector<float> xs(g.columns.size(), 0.f);
  for (size_t c = 1; c < xs.size(); ++c) xs[c] = xs[c - 1] + widths[c - 1] + kColumnGap;
  for (auto& n : g.nodes) n.x = xs[size_t(n.col)];

  // 2 and 3. Order by sweeps; keep the order whose laid-out cables score best.
  stackAll(g);
  Graph trial = g;
  alignHeights(trial);
  Score best = score(trial);
  std::vector<std::vector<int>> bestOrder = g.columns;
  for (int sweep = 0; sweep < kSweeps; ++sweep) {
    for (int c = 1; c < int(g.columns.size()); ++c) orderColumn(g, c, -1);
    for (int c = int(g.columns.size()) - 2; c >= 0; --c) orderColumn(g, c, +1);
    trial = g;
    alignHeights(trial);
    const Score now = score(trial);
    if (now < best) {
      best = now;
      bestOrder = g.columns;
    }
  }
  g.columns = bestOrder;
  alignHeights(g);

  // Move the band so its highest card sits at `top`.
  float minY = g.nodes.front().y, maxY = g.nodes.front().y + g.nodes.front().h;
  for (const auto& n : g.nodes) {
    minY = std::min(minY, n.y);
    maxY = std::max(maxY, n.y + n.h);
  }
  for (auto& n : g.nodes) {
    n.module->x = left + n.x;
    n.module->y = std::round(top + n.y - minY);
  }
  if (right) *right = left + xs.back() + widths.back();
  return maxY - minY;
}

}  // namespace

void autoLayout(Patch& p) {
  const std::vector<std::string> parts = p.noteIns();
  if (parts.size() < 2) {
    std::vector<size_t> all(p.modules.size());
    std::iota(all.begin(), all.end(), size_t(0));
    layoutBand(p, all, kLeft, kTop, nullptr);
    return;
  }
  // One band per part; the Final Output mixes them all, so it sits right of the bands.
  std::map<std::string, std::vector<size_t>> bands;
  std::vector<size_t> finals;
  for (size_t i = 0; i < p.modules.size(); ++i) {
    if (p.modules[i].type == "io.final") finals.push_back(i);
    else bands[p.partOf(p.modules[i])].push_back(i);
  }
  float top = kTop, right = kLeft;
  for (const auto& part : parts) {
    const auto it = bands.find(part);
    if (it == bands.end()) continue;
    float bandRight = kLeft;
    const float h = layoutBand(p, it->second, kLeft, top, &bandRight);
    if (h > 0) top += h + kBandGap;
    right = std::max(right, bandRight);
  }
  // Anything whose part is not a Note In (should not happen) goes below.
  for (const auto& [part, members] : bands) {
    if (std::find(parts.begin(), parts.end(), part) != parts.end()) continue;
    float bandRight = kLeft;
    const float h = layoutBand(p, members, kLeft, top, &bandRight);
    if (h > 0) top += h + kBandGap;
    right = std::max(right, bandRight);
  }
  // Stacked and centred on the bands' height.
  float stack = 0;
  for (size_t i : finals)
    if (const ModuleDef* d = findModule(p.modules[i].type)) stack += patchCardHeight(*d) + kRowGap;
  const float bandsBottom = top - kBandGap;
  float y = std::max(kTop, std::round((kTop + bandsBottom - stack + kRowGap) * 0.5f));
  for (size_t i : finals) {
    PatchModule& m = p.modules[i];
    m.x = right + kColumnGap;
    m.y = y;
    if (const ModuleDef* d = findModule(m.type)) y += patchCardHeight(*d) + kRowGap;
  }
}

}  // namespace alembic
