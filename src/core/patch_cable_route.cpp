#include "core/patch_cable_route.h"

// The router tries a handful of route shapes and keeps the cheapest. Every route is a
// run of axis-aligned legs that alternate between horizontal and vertical, so it can
// never double back on itself. Turned so the first leg is horizontal, the shapes are:
//
//   1 leg   straight across (facing sockets that line up)
//   2 legs  an L (one socket on a side edge, the other on a top/bottom edge)
//   3 legs  a Z through one channel x (forward cables jog in the gutter)
//   4 legs  out, a channel x, a channel y, in
//   5 legs  out, a channel x, a channel y, a channel x, in (round the cards: feedback)
//
// Channels come from the cable's own two cards (just clear of each edge), the midpoint
// between the sockets and the end of each socket's stub. A route costs its length, plus
// a fixed amount per turn, plus a penalty for stubs cut short. A leg through either of
// its own cards costs far more than any detour, so routes go round them whenever they
// can. A leg behind some other card costs a little, enough to pick a clear gutter over
// an equally long run behind a card (the edges of those cards are tried as channels
// too), not enough for a long detour. Shapes are tried from the fewest legs up, and a
// longer shape is skipped once its shortest possible length can no longer win, so a
// typical cable costs a few dozen candidates. Ties go to the first candidate, the
// centred jog, so routes are stable as things move.

#include <algorithm>
#include <cmath>
#include <limits>

namespace alembic {

namespace {

constexpr float kMinStub = 4.f;                // a socket's straight run, when sockets are close
constexpr float kMinRun = 1.f;                 // shorter inner legs would be a kink, not a turn
constexpr float kTurnCost = 24.f;              // canvas units one corner is worth
constexpr float kShortStubCost = 2.f;          // per unit a stub falls short of kPatchCableStub
constexpr float kThroughCard = 10000.f;        // a leg through its own card...
constexpr float kThroughCardPerUnit = 10.f;    // ...and per unit of it inside
constexpr float kBehindCard = 8.f;             // a leg behind another card...
constexpr float kBehindCardPerUnit = 0.3f;     // ...and per unit of it behind
constexpr float kStraightSlack = 3.f;          // sockets this close to level still run straight
constexpr float kClearance = kPatchCableStub;  // how far a run round a card keeps off it
constexpr float kKappa = 0.5522848f;           // cubic handle for a quarter circle
constexpr float kFar = 1e6f;
constexpr int kMaxOthers = 32;                 // other cards near a cable that it steers round

float sane(float v) { return std::isfinite(v) ? std::clamp(v, -kFar, kFar) : 0.f; }
PatchPoint sane(PatchPoint p) { return {sane(p.x), sane(p.y)}; }

// The axis direction nearest `n`; `fallback` when it has none.
PatchPoint axisOf(PatchPoint n, PatchPoint fallback) {
  n = sane(n);
  if (n.x == 0.f && n.y == 0.f) return fallback;
  if (std::fabs(n.x) >= std::fabs(n.y)) return {n.x > 0.f ? 1.f : -1.f, 0.f};
  return {0.f, n.y > 0.f ? 1.f : -1.f};
}

PatchPoint swapXY(PatchPoint p) { return {p.y, p.x}; }
PatchRect swapXY(const PatchRect& r) { return {r.y, r.x, r.h, r.w}; }

bool usable(const PatchRect* r) {
  return r && std::isfinite(r->x) && std::isfinite(r->y) && std::isfinite(r->w) && std::isfinite(r->h) &&
         r->w > 1.f && r->h > 1.f && std::fabs(r->x) < kFar && std::fabs(r->y) < kFar && r->w < kFar && r->h < kFar;
}

bool sameRect(const PatchRect& a, const PatchRect& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

// How much of segment pq lies inside r (Liang-Barsky). r is shrunk by half a unit, so a
// run along an edge, or out of a socket on it, is not inside.
float insideLength(PatchPoint p, PatchPoint q, const PatchRect& r) {
  const float x0 = r.x + 0.5f, x1 = r.r() - 0.5f, y0 = r.y + 0.5f, y1 = r.b() - 0.5f;
  if (!(x1 > x0 && y1 > y0)) return 0.f;
  if (std::max(p.x, q.x) <= x0 || std::min(p.x, q.x) >= x1 || std::max(p.y, q.y) <= y0 || std::min(p.y, q.y) >= y1)
    return 0.f;
  const float dx = q.x - p.x, dy = q.y - p.y;
  const float den[4] = {-dx, dx, -dy, dy};
  const float num[4] = {p.x - x0, x1 - p.x, p.y - y0, y1 - p.y};
  float t0 = 0.f, t1 = 1.f;
  for (int i = 0; i < 4; ++i) {
    if (den[i] == 0.f) {
      if (num[i] <= 0.f) return 0.f;
      continue;
    }
    const float t = num[i] / den[i];
    if (den[i] < 0.f) t0 = std::max(t0, t);
    else t1 = std::min(t1, t);
    if (t0 >= t1) return 0.f;
  }
  return (t1 - t0) * std::hypot(dx, dy);
}

// A short list of channel coordinates, first come first kept (the order breaks ties).
template <int N>
struct Channels {
  float v[N];
  int n = 0;
  void add(float x) {
    if (n == N || !std::isfinite(x)) return;
    for (int i = 0; i < n; ++i)
      if (std::fabs(v[i] - x) < 0.25f) return;
    v[n++] = x;
  }
  const float* begin() const { return v; }
  const float* end() const { return v + n; }
};

// The search, turned so the route leaves `a` horizontally.
struct Search {
  PatchPoint a, b;
  PatchPoint out;  // direction out of a
  PatchPoint in;   // direction of travel into b
  PatchRect cards[2];  // the cable's own cards: never through these
  int cardCount = 0;
  PatchRect others[kMaxOthers];  // cards nearby: better not behind these
  int otherCount = 0;

  float best = std::numeric_limits<float>::infinity();
  bool bestBehind = false;  // the best so far runs behind another card
  PatchPoint pts[6];
  int count = 0;

  void consider(const PatchPoint* p, int n) {
    const int last = n - 1;
    float cost = kTurnCost * float(n - 2);
    if (n > 2) {
      const float first = (p[1].x - p[0].x) * out.x + (p[1].y - p[0].y) * out.y;
      const float final = (p[last].x - p[last - 1].x) * in.x + (p[last].y - p[last - 1].y) * in.y;
      if (first < kMinStub || final < kMinStub) return;
      cost += kShortStubCost * (std::max(0.f, kPatchCableStub - first) + std::max(0.f, kPatchCableStub - final));
    }
    for (int i = 0; i < last; ++i) {
      const float run = std::fabs(p[i + 1].x - p[i].x) + std::fabs(p[i + 1].y - p[i].y);
      if (i > 0 && i < last - 1 && run < kMinRun) return;
      cost += run;
    }
    if (cost >= best - 1e-3f) return;
    bool behind = false;
    for (int i = 0; i < last; ++i) {
      for (int c = 0; c < cardCount; ++c) {
        const float inside = insideLength(p[i], p[i + 1], cards[c]);
        if (inside > 0.f) cost += kThroughCard + kThroughCardPerUnit * inside;
      }
      for (int c = 0; c < otherCount; ++c) {
        const float inside = insideLength(p[i], p[i + 1], others[c]);
        if (inside > 0.f) {
          cost += kBehindCard + kBehindCardPerUnit * inside;
          behind = true;
        }
      }
      if (cost >= best - 1e-3f) return;
    }
    best = cost;
    bestBehind = behind;
    count = n;
    std::copy(p, p + n, pts);
  }

  void run(float lane) {
    const bool sameAxis = in.y == 0.f;  // b's socket is on a side edge too
    const float manhattan = std::fabs(b.x - a.x) + std::fabs(b.y - a.y);
    const auto worthTrying = [&](int legs) { return manhattan + kTurnCost * float(legs - 1) < best - 1e-3f; };

    Channels<12> xs, ys;
    const float midX = (a.x + b.x) * 0.5f, midY = (a.y + b.y) * 0.5f;
    xs.add(midX + lane);
    xs.add(midX);
    xs.add(a.x + out.x * kPatchCableStub + lane);
    if (sameAxis) xs.add(b.x - in.x * kPatchCableStub + lane);
    ys.add(midY + lane);
    ys.add(midY);
    if (!sameAxis) ys.add(b.y - in.y * kPatchCableStub + lane);
    for (int c = 0; c < cardCount; ++c) {
      xs.add(cards[c].x - kClearance + lane);
      xs.add(cards[c].r() + kClearance + lane);
      ys.add(cards[c].y - kClearance + lane);
      ys.add(cards[c].b() + kClearance + lane);
    }
    if (cardCount == 0) {  // room to turn round in, with no cards to steer by
      ys.add(a.y - 2.f * kPatchCableStub + lane);
      ys.add(a.y + 2.f * kPatchCableStub + lane);
    }
    // Channels each end can turn into without doubling back.
    Channels<12> first, last;
    for (float x : xs) {
      if ((x - a.x) * out.x >= kMinStub) first.add(x);
      if (sameAxis && (b.x - x) * in.x >= kMinStub) last.add(x);
    }

    if (sameAxis) {
      if (in.x == out.x && std::fabs(b.y - a.y) <= kStraightSlack && (b.x - a.x) * out.x >= 0.f) {
        const PatchPoint p[2] = {a, b};
        consider(p, 2);
      }
      if (worthTrying(3)) {
        for (float m : first)
          if ((b.x - m) * in.x >= kMinStub) jog(m);
      }
      if (bestBehind && worthTrying(3)) {  // a clear gutter beside another card
        for (int c = 0; c < otherCount; ++c) {
          for (float m : {others[c].x - kClearance + lane, others[c].r() + kClearance + lane})
            if ((m - a.x) * out.x >= kMinStub && (b.x - m) * in.x >= kMinStub) jog(m);
        }
      }
      if (worthTrying(5))
        for (float m1 : first)
          for (float m2 : ys)
            for (float m3 : last) {
              const PatchPoint p[6] = {a, {m1, a.y}, {m1, m2}, {m3, m2}, {m3, b.y}, b};
              consider(p, 6);
            }
    } else {
      const PatchPoint l[3] = {a, {b.x, a.y}, b};
      consider(l, 3);
      const auto step = [&](float m1, float m2) {
        if ((m1 - a.x) * out.x < kMinStub || (b.y - m2) * in.y < kMinStub) return;
        const PatchPoint p[5] = {a, {m1, a.y}, {m1, m2}, {b.x, m2}, b};
        consider(p, 5);
      };
      if (worthTrying(4))
        for (float m1 : first)
          for (float m2 : ys) step(m1, m2);
      if (bestBehind && worthTrying(4)) {  // a clear gutter beside another card
        for (int c = 0; c < otherCount; ++c) {
          const PatchRect& o = others[c];
          for (float m2 : ys) {
            step(o.x - kClearance + lane, m2);
            step(o.r() + kClearance + lane, m2);
          }
          for (float m1 : first) {
            step(m1, o.y - kClearance + lane);
            step(m1, o.b() + kClearance + lane);
          }
        }
      }
    }
  }

  void jog(float m) {
    const PatchPoint p[4] = {a, {m, a.y}, {m, b.y}, b};
    consider(p, 4);
  }
};

PatchCableSegment lineSegment(PatchPoint a, PatchPoint b) {
  return {a, {a.x + (b.x - a.x) / 3.f, a.y + (b.y - a.y) / 3.f}, {a.x + (b.x - a.x) * 2.f / 3.f, a.y + (b.y - a.y) * 2.f / 3.f},
          b, true};
}

PatchPoint cubicAt(const PatchCableSegment& s, float t) {
  const float u = 1.f - t;
  const float w0 = u * u * u, w1 = 3.f * u * u * t, w2 = 3.f * u * t * t, w3 = t * t * t;
  return {w0 * s.a.x + w1 * s.c1.x + w2 * s.c2.x + w3 * s.b.x, w0 * s.a.y + w1 * s.c1.y + w2 * s.c2.y + w3 * s.b.y};
}

float segmentDistance(PatchPoint p, PatchPoint a, PatchPoint b) {
  const float dx = b.x - a.x, dy = b.y - a.y;
  const float d2 = dx * dx + dy * dy;
  const float t = d2 > 0.f ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / d2, 0.f, 1.f) : 0.f;
  return std::hypot(a.x + t * dx - p.x, a.y + t * dy - p.y);
}

}  // namespace

std::vector<PatchPoint> patchCableWaypoints(PatchPoint a, PatchPoint an, PatchPoint b, PatchPoint bn,
                                            const PatchRect* fromCard, const PatchRect* toCard, int lane,
                                            const PatchRect* cards, size_t cardCount) {
  a = sane(a);
  b = sane(b);
  an = axisOf(an, {1.f, 0.f});
  bn = axisOf(bn, {-an.x, -an.y});
  const bool turned = an.x == 0.f;  // search with the first leg horizontal
  const auto frame = [turned](PatchPoint p) { return turned ? swapXY(p) : p; };

  Search s;
  s.a = frame(a);
  s.b = frame(b);
  s.out = frame(an);
  s.in = frame({-bn.x, -bn.y});
  // Where the route can reach: its sockets and own cards, plus room to go round them.
  float x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y), x1 = std::max(a.x, b.x), y1 = std::max(a.y, b.y);
  for (const PatchRect* card : {fromCard, toCard}) {
    if (!usable(card)) continue;
    x0 = std::min(x0, card->x);
    y0 = std::min(y0, card->y);
    x1 = std::max(x1, card->r());
    y1 = std::max(y1, card->b());
    const PatchRect r = turned ? swapXY(*card) : *card;
    if (s.cardCount == 1 && sameRect(r, s.cards[0])) continue;
    s.cards[s.cardCount++] = r;
  }
  constexpr float reach = 3.f * kPatchCableStub;
  for (size_t i = 0; cards && i < cardCount && s.otherCount < kMaxOthers; ++i) {
    const PatchRect& o = cards[i];
    if (!usable(&o) || (fromCard && sameRect(o, *fromCard)) || (toCard && sameRect(o, *toCard))) continue;
    if (o.r() < x0 - reach || o.x > x1 + reach || o.b() < y0 - reach || o.y > y1 + reach) continue;
    s.others[s.otherCount++] = turned ? swapXY(o) : o;
  }
  s.run(float(std::clamp(lane, -2, 2)) * kPatchCableLaneSpacing);

  std::vector<PatchPoint> pts;
  if (s.count == 0) {
    // Nothing fits (only for inputs no socket pair produces): out, across, in.
    pts = {a, {a.x + an.x * kPatchCableStub, a.y + an.y * kPatchCableStub},
           {b.x + bn.x * kPatchCableStub, b.y + bn.y * kPatchCableStub}, b};
    return pts;
  }
  pts.reserve(size_t(s.count));
  for (int i = 0; i < s.count; ++i) pts.push_back(frame(s.pts[i]));
  return pts;
}

PatchCablePath patchCableRoute(PatchPoint a, PatchPoint an, PatchPoint b, PatchPoint bn, const PatchRect* fromCard,
                               const PatchRect* toCard, int lane, const PatchRect* cards, size_t cardCount) {
  return patchCableRound(patchCableWaypoints(a, an, b, bn, fromCard, toCard, lane, cards, cardCount));
}

PatchCablePath patchCableRound(const std::vector<PatchPoint>& w, float radius) {
  PatchCablePath path;
  if (w.empty()) return path;
  path.reserve(w.size() * 2);
  PatchPoint at = w.front();
  for (size_t i = 1; i + 1 < w.size(); ++i) {
    const PatchPoint p = w[i - 1], c = w[i], n = w[i + 1];
    const float lin = std::hypot(c.x - p.x, c.y - p.y), lout = std::hypot(n.x - c.x, n.y - c.y);
    const float r = std::min({radius, lin * 0.5f, lout * 0.5f});
    if (!(r > 0.01f)) {
      if (c.x != at.x || c.y != at.y) path.push_back(lineSegment(at, c));
      at = c;
      continue;
    }
    const PatchPoint din{(c.x - p.x) / lin, (c.y - p.y) / lin}, dout{(n.x - c.x) / lout, (n.y - c.y) / lout};
    const PatchPoint s{c.x - din.x * r, c.y - din.y * r}, e{c.x + dout.x * r, c.y + dout.y * r};
    if (std::hypot(s.x - at.x, s.y - at.y) > 0.01f) path.push_back(lineSegment(at, s));
    const float h = r * kKappa;
    path.push_back({s, {s.x + din.x * h, s.y + din.y * h}, {e.x - dout.x * h, e.y - dout.y * h}, e, false});
    at = e;
  }
  const PatchPoint end = w.back();
  if (path.empty() || end.x != at.x || end.y != at.y) path.push_back(lineSegment(at, end));
  return path;
}

int patchCableLane(std::string_view module, std::string_view port) {
  uint32_t h = 2166136261u;  // FNV-1a over module, a separator, port
  for (const char ch : module) h = (h ^ uint8_t(ch)) * 16777619u;
  h = (h ^ 0x1fu) * 16777619u;
  for (const char ch : port) h = (h ^ uint8_t(ch)) * 16777619u;
  h ^= h >> 15;
  return int(h % 5u) - 2;
}

void patchCableFlatten(const PatchCablePath& path, std::vector<PatchPoint>& out, int cornerSteps) {
  if (path.empty()) return;
  out.push_back(path.front().a);
  const int steps = std::max(1, cornerSteps);
  for (const auto& s : path) {
    if (s.line) {
      out.push_back(s.b);
      continue;
    }
    for (int i = 1; i <= steps; ++i) out.push_back(cubicAt(s, float(i) / float(steps)));
  }
}

float patchCableDistance(const PatchCablePath& path, PatchPoint p) {
  float best = std::numeric_limits<float>::infinity();
  for (const auto& s : path) {
    if (s.line) {
      best = std::min(best, segmentDistance(p, s.a, s.b));
      continue;
    }
    PatchPoint prev = s.a;
    for (int i = 1; i <= 6; ++i) {
      const PatchPoint q = cubicAt(s, float(i) / 6.f);
      best = std::min(best, segmentDistance(p, prev, q));
      prev = q;
    }
  }
  return best;
}

}  // namespace alembic
