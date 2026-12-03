// Cable routing on the patch canvas: straight runs out of each socket, axis-aligned legs
// with small rounded corners, and feedback cables that go round their cards.

#include <cmath>
#include <limits>
#include <vector>

#include "core/patch_cable_route.h"
#include "test_main.h"

using namespace alembic;

namespace {

constexpr PatchPoint kRight{1, 0}, kLeft{-1, 0}, kDown{0, 1}, kUp{0, -1};

bool same(PatchPoint p, PatchPoint q) { return p.x == q.x && p.y == q.y; }

bool finite(const PatchCablePath& path) {
  for (const auto& s : path)
    for (const PatchPoint& p : {s.a, s.c1, s.c2, s.b})
      if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
  return !path.empty();
}

int corners(const PatchCablePath& path) {
  int n = 0;
  for (const auto& s : path) n += !s.line;
  return n;
}

// Every leg between turning points runs along an axis.
bool axisAligned(const std::vector<PatchPoint>& w) {
  for (size_t i = 1; i < w.size(); ++i)
    if (w[i].x != w[i - 1].x && w[i].y != w[i - 1].y) return false;
  return true;
}

// Does the drawn path (corners included) pass through the inside of `r`?
bool entersCard(const PatchCablePath& path, const PatchRect& r) {
  std::vector<PatchPoint> pts;
  patchCableFlatten(path, pts, 8);
  for (size_t i = 1; i < pts.size(); ++i)
    for (int k = 0; k <= 64; ++k) {
      const float t = float(k) / 64.f;
      const float x = pts[i - 1].x + (pts[i].x - pts[i - 1].x) * t, y = pts[i - 1].y + (pts[i].y - pts[i - 1].y) * t;
      if (x > r.x + 0.5f && x < r.r() - 0.5f && y > r.y + 0.5f && y < r.b() - 0.5f) return true;
    }
  return false;
}

// The direction a segment leaves its start / arrives at its end, normalised.
PatchPoint leaving(const PatchCableSegment& s) {
  const PatchPoint d{s.c1.x - s.a.x, s.c1.y - s.a.y};
  const float len = std::hypot(d.x, d.y);
  return {d.x / len, d.y / len};
}
PatchPoint arriving(const PatchCableSegment& s) {
  const PatchPoint d{s.b.x - s.c2.x, s.b.y - s.c2.y};
  const float len = std::hypot(d.x, d.y);
  return {d.x / len, d.y / len};
}

// Two cards side by side, an audio output on the first's right edge and an input on the
// second's left edge.
const PatchRect kCardA{0, 0, 240, 120}, kCardB{400, 0, 240, 120};

}  // namespace

TEST(cable_route_aligned_sockets_run_straight) {
  const PatchPoint a{240, 60}, b{400, 60};
  const auto w = patchCableWaypoints(a, kRight, b, kLeft, &kCardA, &kCardB);
  CHECK(w.size() == 2);
  const PatchCablePath path = patchCableRoute(a, kRight, b, kLeft, &kCardA, &kCardB);
  CHECK(path.size() == 1);
  CHECK(corners(path) == 0);
  CHECK(path.size() == 1 && path[0].line && same(path[0].a, a) && same(path[0].b, b));
  // A hair off level still runs straight; a visible step does not.
  CHECK(corners(patchCableRoute(a, kRight, {400, 62}, kLeft, &kCardA, &kCardB)) == 0);
  CHECK(corners(patchCableRoute(a, kRight, {400, 80}, kLeft, &kCardA, &kCardB)) == 2);
}

TEST(cable_route_forward_audio_jogs_in_the_gutter) {
  const PatchRect to{400, 60, 240, 120};
  const PatchPoint a{240, 40}, b{400, 150};
  const auto w = patchCableWaypoints(a, kRight, b, kLeft, &kCardA, &to);
  CHECK(w.size() == 4);  // out, down the gutter, in
  CHECK(axisAligned(w));
  CHECK(same(w.front(), a) && same(w.back(), b));
  if (w.size() == 4) {
    CHECK(w[1].x == w[2].x);
    CHECK(w[1].x >= a.x + kPatchCableStub && w[1].x <= b.x - kPatchCableStub);  // between the cards, past both stubs
    CHECK(std::fabs(w[1].x - 320.f) < 0.01f);                                   // centred with no lane
  }
  const PatchCablePath path = patchCableRoute(a, kRight, b, kLeft, &kCardA, &to);
  CHECK(corners(path) == 2);
  for (const auto& s : path)
    if (s.line) CHECK(s.a.x == s.b.x || s.a.y == s.b.y);
  CHECK(!entersCard(path, kCardA) && !entersCard(path, to));
}

TEST(cable_route_forward_signal_mirrors_audio) {
  // Bottom output of a card into the top input of a card further down.
  const PatchRect to{60, 260, 240, 120};
  const PatchPoint a{120, 120}, b{200, 260};
  const auto w = patchCableWaypoints(a, kDown, b, kUp, &kCardA, &to);
  CHECK(w.size() == 4);
  CHECK(axisAligned(w));
  if (w.size() == 4) {
    CHECK(w[1].y == w[2].y);
    CHECK(w[1].y > a.y && w[1].y < b.y);
    CHECK(w[0].x == w[1].x && w[2].x == w[3].x);  // leaves and arrives vertically
  }
  // Straight down when they line up.
  CHECK(patchCableWaypoints(a, kDown, {120, 260}, kUp, &kCardA, &to).size() == 2);
}

TEST(cable_route_mixed_sockets_take_an_l) {
  // An audio output into a CV input on the top edge of a card down and to the right.
  const PatchRect to{400, 200, 240, 120};
  const PatchPoint a{240, 60}, b{520, 200};
  const auto w = patchCableWaypoints(a, kRight, b, kUp, &kCardA, &to);
  CHECK(w.size() == 3);
  CHECK(axisAligned(w));
  if (w.size() == 3) CHECK(w[1].x == b.x && w[1].y == a.y);
  // A gate output on a bottom edge into an audio input to the right and below.
  const auto v = patchCableWaypoints({120, 120}, kDown, {400, 300}, kLeft, &kCardA, nullptr);
  CHECK(v.size() == 3);
  CHECK(axisAligned(v));
  // Target above the output: out, up past the target, across, down into it.
  const PatchRect high{400, -300, 240, 120};
  const PatchCablePath up = patchCableRoute(a, kRight, {520, -300}, kUp, &kCardA, &high);
  CHECK(finite(up));
  CHECK(!entersCard(up, kCardA) && !entersCard(up, high));
  CHECK(axisAligned(patchCableWaypoints(a, kRight, {520, -300}, kUp, &kCardA, &high)));
}

TEST(cable_route_feedback_goes_round_the_cards) {
  // Output on the right card's right edge back into the left card's left edge.
  const PatchRect from{400, 0, 240, 120}, to{0, 40, 240, 120};
  const PatchPoint a{640, 30}, b{0, 60};
  const PatchCablePath path = patchCableRoute(a, kRight, b, kLeft, &from, &to);
  CHECK(finite(path));
  CHECK(!entersCard(path, from));
  CHECK(!entersCard(path, to));
  const auto w = patchCableWaypoints(a, kRight, b, kLeft, &from, &to);
  CHECK(axisAligned(w));
  CHECK(w.size() == 6);  // out, up or down, back across, to the socket's level, in
  // The shorter way round: both sockets sit high on their cards, so over the top.
  if (w.size() == 6) CHECK(w[2].y < 0.f);

  // A card patched into itself.
  const PatchCablePath self = patchCableRoute({240, 60}, kRight, {0, 90}, kLeft, &kCardA, &kCardA);
  CHECK(finite(self));
  CHECK(!entersCard(self, kCardA));

  // A gate from a bottom edge up into the top of a card level with it (common after Tidy).
  const PatchCablePath up = patchCableRoute({120, 120}, kDown, {520, 0}, kUp, &kCardA, &kCardB);
  CHECK(finite(up));
  CHECK(!entersCard(up, kCardA));
  CHECK(!entersCard(up, kCardB));
  CHECK(axisAligned(patchCableWaypoints({120, 120}, kDown, {520, 0}, kUp, &kCardA, &kCardB)));
}

TEST(cable_route_prefers_gutters_clear_of_other_cards) {
  // A gate from a bottom edge into the top of a card down and to the right, with another
  // card in between whose body the centred run would cross.
  const PatchRect to{500, 300, 240, 120}, middle{300, 100, 200, 150};
  const PatchRect all[] = {kCardA, middle, to};
  const PatchPoint a{50, 120}, b{550, 300};
  const auto plain = patchCableWaypoints(a, kDown, b, kUp, &kCardA, &to);
  CHECK(plain.size() == 4);
  if (plain.size() == 4) CHECK(std::fabs(plain[1].y - 210.f) < 0.01f);  // centred: behind the middle card
  const PatchCablePath clear = patchCableRoute(a, kDown, b, kUp, &kCardA, &to, 0, all, 3);
  CHECK(corners(clear) == 2);  // just as short, in the gap above the target instead
  CHECK(!entersCard(clear, middle));
  CHECK(!entersCard(clear, kCardA) && !entersCard(clear, to));

  // No clear way that is nearly as short: it passes behind rather than wander off.
  const PatchRect wall{300, -400, 100, 1000};
  const PatchRect walled[] = {kCardA, wall, to};
  const auto behind = patchCableWaypoints(a, kDown, b, kUp, &kCardA, &to, 0, walled, 3);
  CHECK(behind.size() == 4);
}

TEST(cable_route_ends_exactly_at_the_sockets_along_their_normals) {
  struct Case {
    PatchPoint a, an, b, bn;
    const PatchRect *from, *to;
  };
  const PatchRect below{60, 260, 240, 120}, behind{-400, 0, 240, 120};
  const Case cases[] = {
      {{240, 40}, kRight, {400, 90}, kLeft, &kCardA, &kCardB},
      {{120, 120}, kDown, {200, 260}, kUp, &kCardA, &below},
      {{240, 60}, kRight, {-400, 60}, kLeft, &kCardA, &behind},
      {{120, 120}, kDown, {520, 0}, kUp, &kCardA, &kCardB},
      {{240, 60}, kRight, {180, 260}, kUp, &kCardA, &below},
      {{120, 120}, kDown, {400, 30}, kLeft, &kCardA, &kCardB},
  };
  for (const Case& c : cases) {
    const PatchCablePath path = patchCableRoute(c.a, c.an, c.b, c.bn, c.from, c.to);
    CHECK(finite(path));
    if (path.empty()) continue;
    CHECK(same(path.front().a, c.a));
    CHECK(same(path.back().b, c.b));
    // Leaves straight along its normal, for a full stub when there is room.
    const PatchPoint out = leaving(path.front()), in = arriving(path.back());
    CHECK(std::fabs(out.x - c.an.x) < 1e-4f && std::fabs(out.y - c.an.y) < 1e-4f);
    CHECK(std::fabs(in.x + c.bn.x) < 1e-4f && std::fabs(in.y + c.bn.y) < 1e-4f);
    CHECK(path.front().line && path.back().line);
    if (path.size() > 1) {
      CHECK(std::hypot(path.front().b.x - c.a.x, path.front().b.y - c.a.y) >= kPatchCableStub - kPatchCableCorner - 0.01f);
      CHECK(std::hypot(c.b.x - path.back().a.x, c.b.y - path.back().a.y) >= kPatchCableStub - kPatchCableCorner - 0.01f);
    }
    // Consecutive pieces join up.
    for (size_t i = 1; i < path.size(); ++i) CHECK(same(path[i - 1].b, path[i].a));
  }
}

TEST(cable_route_corners_are_small_and_clamped) {
  const PatchCablePath path = patchCableRoute({240, 40}, kRight, {400, 150}, kLeft, &kCardA, nullptr);
  for (const auto& s : path)
    if (!s.line) CHECK(std::hypot(s.b.x - s.a.x, s.b.y - s.a.y) <= kPatchCableCorner * std::sqrt(2.f) + 0.01f);
  // A 6-unit step: the corners shrink to half of it rather than overlap.
  const auto w = patchCableWaypoints({240, 40}, kRight, {400, 46}, kLeft, &kCardA, nullptr);
  CHECK(w.size() == 4);
  for (const auto& s : patchCableRound(w))
    if (!s.line) CHECK(std::fabs(s.b.y - s.a.y) <= 3.f + 0.01f);
}

TEST(cable_route_close_and_degenerate_sockets_stay_sane) {
  // Facing sockets 12 apart: a tight jog between them, not a loop round the cards.
  const PatchRect left{0, 0, 240, 120}, right{252, 30, 240, 120};
  const auto w = patchCableWaypoints({240, 50}, kRight, {252, 80}, kLeft, &left, &right);
  CHECK(w.size() == 4);
  CHECK(axisAligned(w));
  if (w.size() == 4) CHECK(w[1].x > 240.f && w[1].x < 252.f);

  const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
  CHECK(finite(patchCableRoute({10, 10}, kRight, {10, 10}, kLeft)));               // the same point
  CHECK(finite(patchCableRoute({10, 10}, kRight, {10, 10}, kRight)));              // same point, same way
  CHECK(finite(patchCableRoute({10, 10}, {0, 0}, {50, 30}, {0, 0})));             // no normals
  CHECK(finite(patchCableRoute({nan, 10}, kRight, {50, inf}, kLeft)));            // garbage in
  CHECK(finite(patchCableRoute({300, 60}, kRight, {100, 60}, kLeft)));            // backwards, no cards
  CHECK(finite(patchCableRoute({300, 60}, kDown, {100, 60}, kUp)));
  const PatchRect empty{0, 0, 0, 0};
  CHECK(finite(patchCableRoute({300, 60}, kRight, {100, 60}, kLeft, &empty, &empty)));
}

TEST(cable_route_holds_still_as_an_end_moves) {
  // Dragging the free end a unit at a time moves the route a unit at a time.
  std::vector<PatchPoint> prev;
  for (int i = 0; i <= 80; ++i) {
    const PatchPoint b{420.f + float(i), 70.f + float(i) * 0.5f};
    const auto w = patchCableWaypoints({240, 40}, kRight, b, kLeft, &kCardA, nullptr, 1);
    if (!prev.empty() && prev.size() == w.size()) {
      float moved = 0;
      for (size_t k = 0; k < w.size(); ++k) moved = std::max(moved, std::hypot(w[k].x - prev[k].x, w[k].y - prev[k].y));
      CHECK_MSG(moved <= 1.2f, "step %d moved %.2f", i, moved);
    } else if (!prev.empty()) {
      CHECK_MSG(false, "step %d changed shape: %zu -> %zu points", i, prev.size(), w.size());
    }
    prev = w;
  }
}

TEST(cable_route_lanes_spread_cables_sharing_a_gutter) {
  for (const char* port : {"out", "gate", "pitch", "env"}) {
    const int lane = patchCableLane("osc1", port);
    CHECK(lane >= -2 && lane <= 2);
    CHECK(lane == patchCableLane("osc1", port));
  }
  int distinct = 0;
  for (int lane = -2; lane <= 2; ++lane) {
    const auto w = patchCableWaypoints({240, 40}, kRight, {400, 150}, kLeft, &kCardA, nullptr, lane);
    CHECK(w.size() == 4);
    if (w.size() == 4) {
      CHECK(std::fabs(w[1].x - (320.f + float(lane) * kPatchCableLaneSpacing)) < 0.01f);
      distinct += 1;
    }
  }
  CHECK(distinct == 5);
}

TEST(cable_route_distance_finds_the_drawn_path) {
  const PatchCablePath path = patchCableRoute({240, 40}, kRight, {400, 150}, kLeft, &kCardA, nullptr);
  CHECK(patchCableDistance(path, {250, 40}) < 0.01f);   // on the first run
  CHECK(patchCableDistance(path, {320, 95}) < 0.01f);   // on the jog
  CHECK(std::fabs(patchCableDistance(path, {250, 46}) - 6.f) < 0.01f);
  CHECK(patchCableDistance(path, {240, 150}) > 50.f);   // the corner the old Bezier cut through
}
