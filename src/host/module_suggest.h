#pragma once
// Module suggestions for a wire dropped on empty canvas: given the port a wire
// was dragged from, the module types that could be cabled to it, most likely
// first, learned from the connections in the factory presets: cables, and
// modulation routes, which count as cables into the target's parameter socket
// (param:<key>), since that is how the editor draws and patches them.
//
// Compatibility. The editor lets any output feed any input, and the presets do
// cross kinds (envelope Cv into a Gate input, a Mixer summing pitch, an
// audio-rate oscillator into a Cv FM input). A candidate port is compatible when
// its kind equals the dragged port's kind, or when the (output kind, input kind)
// pair occurs in at least one factory preset cable. Types with no compatible
// port are never listed.
//
// Scoring. Every preset cable S.o -> D.i is one unit of evidence, split evenly
// over the cables between the same two module instances (a stereo pair counts
// as one connection; a modulation route always counts as one), and credited by
// following the signal from S.o:
//  - D.i gets the unit. If D merges f > 1 distinct modules on inputs of that
//    kind (a Mixer, a ring modulator), D keeps only 1/f: one Mixer serves all
//    f sources. The other (f-1)/f passes on to wherever D's output goes, as if
//    the merge node were a wire.
//  - A pass-through module (it has an output of the kind the signal entered on:
//    VCA in -> out, filter in -> lp, Attenuverter in -> out; not VCA cv -> out)
//    also hands half its credit on to the next stage, for up to two stages.
//    "osc -> VCA -> filter" thus counts 1 for the VCA and 0.5 for the filter.
//  - A parameter socket ends the walk: it is never a merge or a pass-through,
//    and an upstream walk does not climb through a module's parameter sockets.
// Drags from an input mirror this upstream. Why: the presets almost never cable
// an oscillator straight into a filter. Their chains run [Mixer ->] VCA ->
// [Drive ->] filter -> Voice Out, so raw next-hop counts put the Mixer first and
// leave filters behind FM and ring-mod inputs. The walk ranks what the signal
// actually passes through, with no per-type priors.
// The evidence is pooled at three levels, for drags from an output and,
// mirrored, from an input:
//   L0  (type, port)          exact: this port of this module type
//   L1  (category, kind)      e.g. any Sources Audio output
//   L2  (kind)                any Audio output
// and blended by count-based interpolation (Jelinek-Mercer, lambda = n/(n+K)):
//   P = l0*P0 + (1-l0)*(l1*P1 + (1-l1)*P2),  li = ni/(ni+K),
// where Pi is the share of the level's evidence going to a (type, port) and ni
// the raw number of cables observed at that level (K0 = 16, K1 = 8). Well-observed
// ports follow their own data; rare or unseen modules lean on their category,
// then kind.
// A type's score is the sum over its compatible ports; the port returned is the
// one with the highest score (ties: same kind as the dragged port first, then
// declaration order). Score 0 means compatible but never seen in presets.

#include <string>
#include <vector>

#include "core/module.h"
#include "core/patch.h"

namespace alembic {

struct ModuleSuggestion {
  const ModuleDef* def = nullptr;
  std::string port;    // the port on the suggested module to cable: an input key if the drag
                       // started on an output, an output key if it started on an input
  float score = 0;     // higher = more likely; 0 = compatible but never seen in presets
  int seen = 0;        // number of preset cables backing this suggestion (exact or backed-off)
};

// `type`/`port`: the module type and port key the wire was dragged from.
// `fromOutput`: true if that port is an output (so suggestions are modules with a compatible input).
// `patch`: optional; when given, singleton types already in it and Note In at its limit are left out.
// Returns every compatible module type exactly once, best first. Never includes types with no
// compatible port. Deterministic order (ties broken by category order, then name).
std::vector<ModuleSuggestion> suggestModules(const std::string& type, const std::string& port,
                                             bool fromOutput, const Patch* patch = nullptr);

// Number of suggestions at the head of the list that are backed by preset data (score > 0),
// so the UI can draw a "Suggested" section above an "All compatible" section.
int suggestedCount(const std::vector<ModuleSuggestion>& s);

// True if a cable from an output of kind `out` into an input of kind `in` is
// compatible under the rule above.
bool kindsCompatible(PortKind out, PortKind in);

}  // namespace alembic
