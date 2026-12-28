// Public-engine regressions: Gate routes preserve edges; CV routes keep block means; audio routes
// (oscillators on a modulation input) keep their waveform.
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string>
#include <utility>

#include "core/engine.h"
#include "core/patch.h"
#include "rpdspx86/transport.h"
#include "test_main.h"

using namespace alembic;

namespace {
constexpr float kSr = 48000.f;
constexpr float kTolerance = 2e-6f;

struct PatchBuilder {
  Patch p;
  PatchBuilder& mod(const char* id, const char* type, std::map<std::string, float> params = {}, bool global = false) {
    PatchModule m;
    m.id = id;
    m.type = type;
    m.params = std::move(params);
    m.global = global;
    p.modules.push_back(std::move(m));
    return *this;
  }
  PatchBuilder& cable(const char* from, const char* output, const char* to, const char* input) {
    p.cables.push_back(Cable{{from, output}, {to, input}});
    p.enableCableAmounts(p.cables.back());
    return *this;
  }
  PatchBuilder& route(const char* from, const char* output, const char* to, const char* param, float depth) {
    p.mods.push_back(ModRoute{{from, output}, {to, param}, depth});
    p.enableModRouteAmounts(p.mods.back());
    return *this;
  }
  PatchBuilder& seq(const char* id = "seq") {
    // seq.steps is not registered; seq.gates exposes the eight-sample trig output.
    return mod(id, "seq.gates", {{"custom", 1}, {"mask", 65535}, {"range", 1},
                                {"div", float(rpdspx86::transport::Division::Sixteenth)}});
  }
  PatchBuilder& output() {
    return mod("out", "io.out", {{"vol", 0}, {"clip", 0}});
  }
};

struct Rig {
  // Engine publishes to rpDSPx86's shared transport; leave other tests' state intact.
  rpdspx86::transport::State saved = rpdspx86::transport::read();
  uint32_t ppqn = rpdspx86::transport::ppqn();
  float sampleRate = rpdspx86::transport::sampleRate();
  Engine e;
  std::array<float, kBlock> left{}, right{};
  int frames = kBlock;

  explicit Rig(Patch p) {
    const auto dropped = p.sanitize();
    for (const auto& problem : dropped) CHECK_MSG(false, "%s", problem.c_str());
    e.prepare(kSr, kBlock);
    e.loadPatch(p);
  }
  ~Rig() {
    rpdspx86::transport::configure(ppqn, sampleRate);
    rpdspx86::transport::publish(saved.tick, saved.micros, saved.shuffleTicks);
    rpdspx86::transport::setRunning(saved.running);
  }
  void block(int count = kBlock) {
    frames = count;
    e.process(left.data(), right.data(), count);
    e.collectGarbage();
  }
  void on(int note, int channel = 0, uint16_t velocity = 0xC000) {
    CHECK(e.sendUmp(m2NoteOn(uint8_t(channel), uint8_t(note), velocity)));
  }
  void off(int note, int channel = 0) {
    CHECK(e.sendUmp(m2NoteOff(uint8_t(channel), uint8_t(note))));
  }
  template <class Expected>
  void expect(const std::array<float, kBlock>& actual, Expected expected, const char* label) const {
    for (int n = 0; n < frames; ++n) {
      const float want = expected(n);
      if (!std::isfinite(actual[size_t(n)]) || std::fabs(actual[size_t(n)] - want) > kTolerance) {
        CHECK_MSG(false, "%s block %llu sample %d: got %.9g, expected %.9g", label,
                  static_cast<unsigned long long>(e.blocksProcessed()), n, actual[size_t(n)], want);
        return;
      }
    }
  }
  void constant(float l, float r) const {
    expect(left, [=](int) { return l; }, "left");
    expect(right, [=](int) { return r; }, "right");
  }
};
}  // namespace

TEST(dark_reverb_legacy_freeze_is_removed_without_shifting_controls) {
  PatchBuilder b;
  b.mod("ctl", "io.controls")
      .mod("verb", "fx.dark", {{"freeze", 1.f}, {"mix", 0.65f}, {"width", 1.4f}});
  b.p.cables.push_back({{"ctl", "sustain"}, {"verb", "freeze"}});
  b.p.cables.push_back({{"ctl", "sustain"}, {"verb", "param:freeze"}});
  b.p.mods.push_back({{"ctl", "sustain"}, {"verb", "freeze"}, 1.f});
  b.p.find("verb")->inputAmounts["freeze"] = 1.f;
  b.p.find("verb")->inputAmounts["param:freeze"] = 1.f;
  std::vector<std::string> problems;
  const Patch restored = Patch::fromJson(b.p.toJson(), &problems);
  CHECK(!problems.empty());
  CHECK(restored.cables.empty());
  CHECK(restored.mods.empty());
  const auto* verb = restored.find("verb");
  CHECK(verb != nullptr);
  if (!verb) return;
  CHECK(verb->params.count("freeze") == 0);
  CHECK(verb->inputAmounts.count("freeze") == 0);
  CHECK(verb->inputAmounts.count("param:freeze") == 0);
  CHECK(verb->params.at("mix") == 0.65f);
  CHECK(verb->params.at("width") == 1.4f);
}

TEST(gate_modulation_sequencer_pulses_reach_global_and_voice_parameters) {
  for (bool global : {false, true}) {
    PatchBuilder b;
    b.p.voiceMode = VoiceMode::Drone;
    b.p.tempo = 120.f;
    b.seq()
        .mod("legacy", "util.cv", {}, global)
        .mod("socket", "util.cv", {}, global)
        .output()
        .route("seq", "trig", "legacy", "offset", 0.125f)
        .cable("seq", "trig", "socket", "param:offset")
        .cable("legacy", "out", "out", "l")
        .cable("socket", "out", "out", "r");
    // Offset spans -4..4: a 1/8 normalized displacement produces exactly one.
    b.p.find("socket")->inputAmounts["param:offset"] = 0.125f;
    {
      Rig rig(b.p);
      int previousStep = -1, pulses = 0;
      for (int block = 0; block < 400; ++block) {
        rig.block();
        const int step = int(rig.e.beatPosition() * 4.0);
        const bool trigger = step != previousStep;
        previousStep = step;
        pulses += trigger ? 1 : 0;
        const auto expected = [=](int n) { return trigger && n < 8 ? 1.f : 0.f; };
        rig.expect(rig.left, expected, "legacy Gate route");
        rig.expect(rig.right, expected, "parameter socket Gate route");
      }
      CHECK(pulses == 3);
      CHECK(rig.e.param("legacy", "offset") == 0.f);
      CHECK(rig.e.param("socket", "offset") == 0.f);
    }
    // A short callback truncates the trigger; it must not spill into the next block.
    Rig shortBlock(b.p);
    shortBlock.block(4);
    shortBlock.constant(1.f, 1.f);
    shortBlock.block();
    shortBlock.constant(0.f, 0.f);
  }
}

TEST(gate_modulation_note_retrigger_keeps_the_one_sample_hole) {
  PatchBuilder b;
  b.p.polyphony = 1;
  b.mod("note", "io.note")
      .mod("legacy", "util.cv")
      .mod("socket", "util.cv")
      .output()
      .route("note", "gate", "legacy", "offset", 0.125f)
      .cable("note", "gate", "socket", "param:offset")
      .cable("legacy", "out", "out", "l")
      .cable("socket", "out", "out", "r");
  b.p.find("socket")->inputAmounts["param:offset"] = 0.125f;
  Rig rig(b.p);
  rig.block();
  rig.constant(0.f, 0.f);
  for (int attack = 0; attack < 2; ++attack) {
    rig.on(60);
    rig.block();
    CHECK(rig.e.activeVoices() == 1);
    const auto hole = [](int n) { return n == 0 ? 0.f : 1.f; };
    rig.expect(rig.left, hole, "legacy note retrigger");
    rig.expect(rig.right, hole, "socket note retrigger");
    rig.block();
    rig.constant(1.f, 1.f);
  }
  rig.off(60);
  rig.block();
  rig.constant(0.f, 0.f);
}

TEST(gate_modulation_voice_to_global_preserves_signed_gate_with_overlap_and_release_tails) {
  PatchBuilder b;
  b.p.polyphony = 4;
  b.mod("note", "io.note")
      .mod("env", "env.adsr", {{"a", 0.001f}, {"d", 0.005f}, {"s", 1}, {"r", 1}})
      .mod("target", "util.cv", {}, true)
      .output()
      .cable("note", "gate", "env", "gate")
      .cable("env", "env", "out", "r")
      .route("note", "gate", "target", "offset", 0.125f)
      .cable("target", "out", "out", "l");
  // Reverse polarity only at the ADSR input, keeping its gate above the >0.5 threshold.
  b.p.find("note")->outputAmounts["gate"] = -0.75f;
  b.p.find("env")->inputAmounts["gate"] = -1.f;
  b.p.find("target")->inputAmounts["param:offset"] = 0.5f;
  Rig rig(b.p);
  rig.on(60);
  for (int i = 0; i < 80; ++i) rig.block();
  rig.expect(rig.left, [](int) { return -0.375f; }, "one held voice");
  rig.on(64);
  rig.block();
  // The older voice fills the new voice's sample-zero hole; overlap never doubles it.
  rig.expect(rig.left, [](int) { return -0.375f; }, "overlapping voices");
  for (int i = 0; i < 80; ++i) rig.block();
  rig.off(64);
  for (int i = 0; i < 8; ++i) {
    rig.block();
    rig.expect(rig.left, [](int) { return -0.375f; }, "held plus release tail");
  }
  CHECK(rig.e.activeVoices() == 2);
  CHECK(!rig.e.laneView(1).gate);
  CHECK(rig.e.laneOutput("env", 0, 1) > 0.5f);
  rig.off(60);
  rig.block();
  rig.expect(rig.left, [](int) { return 0.f; }, "release tails are not held gates");
  CHECK(rig.e.activeVoices() == 2);
  CHECK(rig.right[0] > 0.5f);
}

TEST(gate_modulation_fractional_amounts_depth_and_cancellation_are_applied_once) {
  struct Case { float source, depth, input, otherSource, otherDepth, base; };
  const Case cases[] = {
      {0.5f, 0.25f, 0.5f, 0.f, 0.f, 0.25f},
      {-0.5f, 0.25f, 0.5f, 0.f, 0.f, 0.25f},
      {0.5f, -0.25f, -0.5f, 0.f, 0.f, 0.25f},
      {0.5f, 0.25f, -0.5f, -0.25f, 0.5f, 0.25f},
      // Each contribution alone would clamp; cancellation must precede clamping.
      {1.f, 1.f, 1.f, 1.f, -1.f, 3.75f},
      {0.f, 0.25f, 0.5f, 0.f, 0.f, 0.25f},
      {0.5f, 0.25f, 0.f, 0.f, 0.f, 0.25f},
      {0.5f, 0.f, 0.5f, 0.f, 0.f, 0.25f},
  };
  for (const auto& c : cases) {
    PatchBuilder b;
    b.seq("a").seq("b")
        .mod("target", "util.cv", {{"offset", c.base}}, true)
        .output()
        .route("a", "trig", "target", "offset", c.depth)
        .route("b", "trig", "target", "offset", c.otherDepth)
        .cable("target", "out", "out", "l");
    b.p.find("a")->outputAmounts["trig"] = c.source;
    b.p.find("b")->outputAmounts["trig"] = c.otherSource;
    b.p.find("target")->inputAmounts["param:offset"] = c.input;
    Rig rig(b.p);
    rig.block();
    const float delta = 8.f * c.input * (c.source * c.depth + c.otherSource * c.otherDepth);
    rig.expect(rig.left, [=](int n) { return c.base + (n < 8 ? delta : 0.f); }, "signed Gate arithmetic");
    rig.block();
    rig.constant(c.base, c.base);
    CHECK(rig.e.param("target", "offset") == c.base);
  }
}

TEST(gate_modulation_mixed_continuous_route_uses_the_full_block_mean) {
  PatchBuilder b;
  b.seq()
      .mod("cv", "util.cv", {}, true)
      .mod("mixed", "util.cv", {}, true)
      .mod("continuous", "util.cv", {}, true)
      .output()
      .cable("seq", "trig", "cv", "in")
      .route("cv", "out", "mixed", "offset", 0.125f)
      .route("seq", "trig", "mixed", "offset", 0.0625f)
      .route("cv", "out", "continuous", "offset", 0.125f)
      .cable("mixed", "out", "out", "l")
      .cable("continuous", "out", "out", "r");
  Rig rig(b.p);
  rig.block();
  // Identical samples, different port kinds: CV contributes 8/32 throughout,
  // while Gate adds 1/2 only during the first eight samples.
  rig.expect(rig.left, [](int n) { return 0.25f + (n < 8 ? 0.5f : 0.f); }, "Gate plus CV");
  rig.expect(rig.right, [](int) { return 0.25f; }, "CV without Gate");
  rig.block();
  rig.constant(0.f, 0.f);
}

TEST(audio_modulation_follows_the_waveform_instead_of_the_block_mean) {
  // An oscillator's block mean is close to zero, so an audio source on a modulation input is
  // followed every four samples. A trigger through a VCA is an exact audio-kind stand-in.
  PatchBuilder b;
  b.seq()
      .mod("vca", "util.vca", {}, true)
      .mod("legacy", "util.cv", {}, true)
      .mod("socket", "util.cv", {}, true)
      .output()
      .cable("seq", "trig", "vca", "in")
      .route("vca", "out", "legacy", "offset", 0.125f)
      .cable("vca", "out", "socket", "param:offset")
      .cable("legacy", "out", "out", "l")
      .cable("socket", "out", "out", "r");
  b.p.find("socket")->inputAmounts["param:offset"] = 0.125f;
  {
    Rig rig(b.p);
    rig.block();
    const auto pulse = [](int n) { return n < 8 ? 1.f : 0.f; };
    rig.expect(rig.left, pulse, "audio route");
    rig.expect(rig.right, pulse, "audio cable into a parameter socket");
    rig.block();
    rig.constant(0.f, 0.f);
  }
  // A step straddling a short callback's end only averages the samples it has.
  Rig shortBlock(b.p);
  shortBlock.block(6);
  shortBlock.constant(1.f, 1.f);
}

TEST(audio_modulation_from_an_oscillator_moves_within_a_block) {
  PatchBuilder b;
  b.p.voiceMode = VoiceMode::Drone;
  // C6 (~1 kHz): about 0.7 cycles per 32-sample block, so a block mean is small and flat.
  b.mod("osc", "osc.basic", {{"oct", 2}}, true)
      .mod("target", "util.cv", {}, true)
      .output()
      .route("osc", "out", "target", "offset", 0.125f)
      .cable("target", "out", "out", "l");
  Rig rig(b.p);
  float widest = 0.f;
  for (int block = 0; block < 64; ++block) {
    rig.block();
    const auto [lo, hi] = std::minmax_element(rig.left.begin(), rig.left.end());
    widest = std::max(widest, *hi - *lo);
  }
  // A full-depth sine moves the offset by up to +-1 inside one block.
  CHECK_MSG(widest > 1.f, "widest swing within a block %.3f", widest);
}

TEST(gate_modulation_mixed_voice_cv_still_averages_active_lanes) {
  PatchBuilder b;
  b.p.polyphony = 2;
  b.mod("note", "io.note")
      .mod("target", "util.cv", {}, true)
      .output()
      .route("note", "vel", "target", "offset", 0.0625f)
      .route("note", "gate", "target", "offset", 0.0625f)
      .cable("target", "out", "out", "l");
  Rig rig(b.p);
  rig.on(60, 0, 0x4000);
  rig.block();
  rig.block();
  const float first = 0.5f * float(0x4000) / 65535.f;
  rig.constant(first + 0.5f, first + 0.5f);
  rig.on(64, 0, 0xC000);
  rig.block();
  const float mean = 0.5f * (float(0x4000) + float(0xC000)) / (2.f * 65535.f);
  rig.constant(mean + 0.5f, mean + 0.5f);
  rig.off(64);
  rig.block();
  CHECK(rig.e.activeVoices() == 2);  // No audio tap: released lane remains active for the engine's tail timeout.
  rig.constant(mean + 0.5f, mean + 0.5f);
  rig.off(60);
  rig.block();
  rig.constant(mean, mean);
}

TEST(gate_modulation_cross_part_voice_destination_uses_source_focus) {
  PatchBuilder b;
  b.mod("source", "io.note", {{"channel", 1}, {"voices", 2}})
      .mod("receiver", "io.note", {{"channel", 2}, {"voices", 1}})
      .mod("target", "util.cv")
      .output()
      .route("source", "gate", "target", "offset", 0.125f)
      .cable("target", "out", "out", "l");
  b.p.find("target")->part = "receiver";
  Rig rig(b.p);
  const auto live = [&](Ump packet) {
    // The default kSourceUi bypasses channel filters and targets only part 0.
    packet.source = 3;
    CHECK(rig.e.sendUmp(packet));
  };
  live(m2NoteOn(1, 72, 0xC000));
  live(m2NoteOn(0, 60, 0xC000));
  rig.block();
  CHECK(rig.e.activeVoices() == 2);
  CHECK(rig.e.laneView(0).gate && rig.e.laneView(0).note == 60);
  CHECK(rig.e.laneView(2).gate && rig.e.laneView(2).note == 72);
  rig.block();
  rig.constant(1.f, 1.f);
  live(m2NoteOn(0, 64, 0xC000));
  rig.block();
  CHECK(rig.e.activeVoices() == 3);
  // Unlike voice->global reduction, cross-part voice modulation must not let
  // the older held voice fill the newest (focused) voice's retrigger hole.
  rig.expect(rig.left, [](int n) { return n == 0 ? 0.f : 1.f; }, "cross-part focus hole");
  rig.block();
  rig.constant(1.f, 1.f);
  live(m2NoteOff(0, 64));
  rig.block();
  rig.constant(1.f, 1.f);
  live(m2NoteOff(0, 60));
  rig.block();
  rig.constant(0.f, 0.f);
  CHECK(rig.e.noteHeld(72));
}

TEST(gate_modulation_self_feedback_snapshots_previous_gate_and_continuous_outputs) {
  PatchBuilder b;
  b.seq()
      .output()
      .route("seq", "trig", "seq", "root", 0.25f)
      .route("seq", "pitch", "seq", "root", 0.25f)
      .cable("seq", "pitch", "out", "l")
      .cable("seq", "trig", "out", "r");
  // range=1 fixes pitch at root/12; root's 48-semitone range makes each
  // quarter-depth route contribute one octave per unit of its source.
  Rig rig(b.p);
  rig.block();
  rig.expect(rig.left, [](int) { return 0.f; }, "empty feedback history");
  rig.expect(rig.right, [](int n) { return n < 8 ? 1.f : 0.f; }, "initial trigger");
  rig.block();
  rig.expect(rig.left, [](int n) { return n < 8 ? 1.f : 0.f; }, "previous trigger snapshot");
  rig.expect(rig.right, [](int) { return 0.f; }, "trigger overwritten this block");
  for (int i = 0; i < 3; ++i) {
    rig.block();
    // The previous pitch pulse averages to 1/4. It must not be re-read from
    // partially overwritten output while processing spans of this same node.
    rig.constant(0.25f, 0.f);
  }
}
