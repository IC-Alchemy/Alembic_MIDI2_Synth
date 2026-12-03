#pragma once
// Cable routing for the patch canvas: sharp, right-angled runs with small rounded
// corners, like wiring on a schematic, instead of one loose Bezier per cable.
//
// A cable leaves each socket straight along its normal (away from its card), then runs
// along the axes, turning as few times as it can. Facing sockets that line up get one
// straight run; a forward cable jogs once in the gutter between its cards; a cable that
// goes backwards (feedback) runs around its cards, above or below, whichever is shorter.
// Given the other cards, it prefers gutters that are clear of them too.
// The canvas draws these paths, hit tests them, and Tidy scores layouts on them, so all
// three see the same geometry. Platform independent, deterministic, no allocation beyond
// the returned vectors.

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace alembic {

struct PatchPoint {
  float x = 0, y = 0;
};

struct PatchRect {
  float x = 0, y = 0, w = 0, h = 0;
  float r() const { return x + w; }
  float b() const { return y + h; }
};

// One piece of a cable: a cubic from `a` to `b`. Straight runs are flagged `line`; their
// handles sit a third and two thirds of the way along, so they are exact cubics too.
struct PatchCableSegment {
  PatchPoint a, c1, c2, b;
  bool line = false;
};
using PatchCablePath = std::vector<PatchCableSegment>;

inline constexpr float kPatchCableStub = 20.f;         // straight run out of a socket before a turn
inline constexpr float kPatchCableCorner = 10.f;       // corner radius (shrinks on short runs)
inline constexpr float kPatchCableLaneSpacing = 4.f;   // between neighbouring lanes in one gutter

// The turning points of the route from socket `a` (normal `an`, pointing away from its
// card) to socket `b` (normal `bn`): axis-aligned runs, first along `an`, last along
// -`bn`. The sockets' own cards, when given, are never run through. `lane` (-2..2, see
// patchCableLane) nudges the channels a cable turns in, so cables from different sockets
// sharing a gutter sit side by side rather than on top of each other. `cards` (every card
// on the canvas; the cable's own may be among them) are steered round when a route just
// as short, or nearly, keeps clear of them; otherwise the cable passes behind.
std::vector<PatchPoint> patchCableWaypoints(PatchPoint a, PatchPoint an, PatchPoint b, PatchPoint bn,
                                            const PatchRect* fromCard = nullptr, const PatchRect* toCard = nullptr,
                                            int lane = 0, const PatchRect* cards = nullptr, size_t cardCount = 0);

// patchCableWaypoints with its corners rounded: the path the canvas draws.
PatchCablePath patchCableRoute(PatchPoint a, PatchPoint an, PatchPoint b, PatchPoint bn,
                               const PatchRect* fromCard = nullptr, const PatchRect* toCard = nullptr, int lane = 0,
                               const PatchRect* cards = nullptr, size_t cardCount = 0);

// Rounds the corners of an orthogonal polyline. Each radius is at most `radius` and at
// most half of either run it joins, so neighbouring corners never overlap.
PatchCablePath patchCableRound(const std::vector<PatchPoint>& waypoints, float radius = kPatchCableCorner);

// A lane (-2..2) for cables leaving one output socket. Every cable from the same socket
// gets the same lane (so a fan-out shares one trunk); it does not depend on where the
// card is, so routes hold still while cards are dragged.
int patchCableLane(std::string_view module, std::string_view port);

// Appends the path as a polyline: its start, each straight run's end, and `cornerSteps`
// points along each corner.
void patchCableFlatten(const PatchCablePath& path, std::vector<PatchPoint>& out, int cornerSteps = 4);

// Shortest distance from `p` to the path.
float patchCableDistance(const PatchCablePath& path, PatchPoint p);

}  // namespace alembic
