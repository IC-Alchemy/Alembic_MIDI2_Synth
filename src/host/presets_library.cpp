// The library: three everyday instruments, a clav, a pluck into echoes and a
// worn tape pad.
//
// Macros here use B::knob(): the patch as written is the sound at the
// macro's starting value, and each knob moves both ways from there.

#include "host/preset_builder.h"

namespace alembic::presetdetail {

void addLibraryPresets(std::vector<Patch>& v) {
  // ======================================================================
  // Keys
  // ======================================================================

  // Clav: a narrow pulse through a resonant band-pass that velocity snaps open.
  v.push_back(B("Funk Clav", "Keys")
                  .poly(8)
                  .m("pulse", "osc.bspline", {{"wave", 1}, {"pw", 0.18f}})
                  .m("env", "env.adsr", {{"a", 0.001f}, {"d", 0.5f}, {"s", 0.1f}, {"r", 0.04f}, {"velAmt", 0.9f}})
                  .m("flt", "filt.ladder", {{"cutoff", 700}, {"cvAmt", 3}, {"track", 0.6f}, {"mode", 3}, {"res", 0.405f}, {"pbg", 0.5f}})
                  .m("hp", "filt.onepole", {{"cutoff", 120}})
                  .m("amp", "util.vca")
                  .m("voice", "io.voice", {{"level", 0.6f}, {"spread", 0.3f}})
                  .m("comp", "dyn.comp", {{"thresh", -16}, {"ratio", 4}, {"atk", 2}, {"makeup", 3}})
                  .m("room", "fx.room", {{"size", 0.3f}, {"mix", 0.12f}})
                  .c("pulse.out", "flt.in")
                  .c("env.env", "flt.cv")
                  .c("flt.out", "hp.in")
                  .c("hp.hp", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .knob(0, "Width", 0.5f, {{"pulse.pw", 0.3f}})
                  .knob(1, "Quack", 0.5f, {{"flt.res", 0.132f}})
                  .knob(2, "Snap", 0.5f, {{"env.d", 0.3f}})
                  .out("voice", {"comp", "room"})
                  .done());

  // Echo pluck: a phase-distortion pluck whose shape is struck by its own
  // envelope, into a dotted ping-pong delay.
  v.push_back(B("Echo Pluck", "Keys")
                  .poly(10)
                  .m("pd", "osc.pdmorph", {{"shape", 0.1f}})
                  .m("penv", "env.adsr", {{"a", 0.001f}, {"d", 0.15f}, {"s", 0}, {"r", 0.1f}, {"velAmt", 0.7f}})
                  .m("env", "env.adsr", {{"a", 0.001f}, {"d", 0.6f}, {"s", 0}, {"r", 0.3f}, {"velAmt", 0.4f}})
                  .m("amp", "util.vca", {{"expo", 1}})
                  .m("voice", "io.voice", {{"level", 0.5f}, {"spread", 0.5f}})
                  .m("delay", "fx.delay", {{"div", 4}, {"fb", 0.5f}, {"mix", 0.35f}, {"ratio", 0.75f}})
                  .m("room", "fx.room", {{"size", 0.5f}, {"mix", 0.15f}})
                  .c("penv.env", "pd.shape")
                  .c("pd.out", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .knob(0, "Pluck", 0.5f, {{"penv.d", 0.3f}})
                  .knob(1, "Length", 0.5f, {{"env.d", 0.3f}})
                  .knob(2, "Feedback", 0.5f, {{"delay.fb", 0.3f}})
                  .knob(3, "Echo", 0.5f, {{"delay.mix", 0.4f}})
                  .out("voice", {"delay", "room"})
                  .done());

  // ======================================================================
  // Pads
  // ======================================================================

  // Tape memory: a soft phase-distortion pad through heavy wow and flutter,
  // like a cassette left in the sun.
  v.push_back(B("Tape Memory", "Pads")
                  .poly(8)
                  .m("a", "osc.pdmorph", {{"shape", 0.35f}})
                  .m("b", "osc.pdmorph", {{"shape", 0.2f}, {"oct", -1}, {"fine", 5}})
                  .m("mix", "util.mix", {{"a", 0.6f}, {"b", 0.5f}})
                  .m("flt", "filt.onepole", {{"cutoff", 1800}, {"track", 0.3f}})
                  .m("env", "env.analog", {{"a", 0.6f}, {"d", 1.2f}, {"s", 0.75f}, {"r", 2}})
                  .m("amp", "util.vca")
                  .m("voice", "io.voice", {{"level", 0.4f}, {"spread", 0.6f}})
                  .m("tape", "fx.tape", {{"ms", 60}, {"wow", 0.75f}, {"fb", 0.2f}, {"mix", 0.65f}})
                  .m("echo", "fx.tape", {{"ms", 640}, {"wow", 0.35f}, {"fb", 0.5f}, {"mix", 0.25f}})
                  .m("verb", "fx.dark", {{"decay", 5}, {"damp", 2500}, {"mix", 0.3f}})
                  .c("a.out", "mix.a")
                  .c("b.out", "mix.b")
                  .c("mix.out", "flt.in")
                  .c("flt.lp", "amp.in")
                  .c("env.env", "amp.cv")
                  .c("amp.out", "voice.in")
                  .knob(0, "Wow", 0.5f, {{"tape.wow", 0.4f}})
                  .knob(1, "Age", 0.5f, {{"flt.cutoff", -0.3f}})
                  .knob(2, "Echo", 0.5f, {{"echo.mix", 0.4f}})
                  .out("voice", {"tape", "echo", "verb"})
                  .done());
}

}  // namespace alembic::presetdetail
