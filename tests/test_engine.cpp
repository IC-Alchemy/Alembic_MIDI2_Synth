// Engine: patch compile, voice allocation, MIDI 2.0 / 1.0 handling, macros,
// clock, hot recompiles and patch serialisation.
#include <cmath>

#include "core/engine.h"
#include "core/midi_clip_player.h"
#include "core/patch.h"
#include "core/patch_layout.h"
#include "test_main.h"

using namespace alembic;

namespace {

constexpr float kSr = 48000;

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
  PatchBuilder& cable(const char* fm, const char* fp, const char* tm, const char* tp) {
    p.cables.push_back(Cable{{fm, fp}, {tm, tp}});
    p.enableCableAmounts(p.cables.back());
    return *this;
  }
  PatchBuilder& route(const char* fm, const char* fp, const char* tm, const char* param, float depth) {
    p.mods.push_back(ModRoute{{fm, fp}, {tm, param}, depth});
    p.enableModRouteAmounts(p.mods.back());
    return *this;
  }
};

// Sine -> VCA (ADSR) -> Voice Out -> Output, with an analyzer on the voice sum.
Patch sinePatch(int poly = 4, VoiceMode mode = VoiceMode::Poly) {
  PatchBuilder b;
  b.p.polyphony = poly;
  b.p.voiceMode = mode;
  b.mod("osc", "osc.basic", {{"wave", 0}})
      .mod("env", "env.adsr", {{"a", 0.002f}, {"d", 0.05f}, {"s", 1.f}, {"r", 0.03f}})
      .mod("vca", "util.vca")
      .mod("vo", "io.voice", {{"level", 1.f}, {"spread", 0.f}})
      .mod("out", "io.out", {{"vol", 0.f}, {"clip", 0}})
      .mod("tuner", "io.analyzer")
      .cable("osc", "out", "vca", "in")
      .cable("env", "env", "vca", "cv")
      .cable("vca", "out", "vo", "in")
      .cable("vo", "l", "out", "l")
      .cable("vo", "r", "out", "r")
      .cable("vca", "out", "tuner", "in");
  b.p.wireAllNoteInputs();  // Note In -> osc pitch, env gate (visible cables)
  return b.p;
}

struct Rig {
  Engine e;
  std::vector<float> l, r;
  explicit Rig(const Patch& p) {
    e.prepare(kSr, 512);
    e.loadPatch(p);
  }
  // Renders `seconds`; returns peak |L|.
  float run(float seconds, MidiClipPlayer* clip = nullptr) {
    const int total = int(seconds * kSr);
    float peak = 0;
    l.assign(256, 0);
    r.assign(256, 0);
    for (int done = 0; done < total; done += 256) {
      const int n = std::min(256, total - done);
      e.process(l.data(), r.data(), n, clip);
      for (int i = 0; i < n; ++i) {
        if (!std::isfinite(l[size_t(i)]) || !std::isfinite(r[size_t(i)])) return -1;
        peak = std::max(peak, std::fabs(l[size_t(i)]));
      }
      e.collectGarbage();
    }
    return peak;
  }
  void on(int note, int ch = 0, uint16_t vel = 0xC000) { e.sendUmp(m2NoteOn(uint8_t(ch), uint8_t(note), vel)); }
  void off(int note, int ch = 0) { e.sendUmp(m2NoteOff(uint8_t(ch), uint8_t(note))); }
};

int activeLanes(const Engine& e) {
  int n = 0;
  for (int i = 0; i < kMaxLanes; ++i) n += e.laneView(i).active ? 1 : 0;
  return n;
}

float noteHz(float note) { return 440.f * std::exp2((note - 69.f) / 12.f); }
float lanePitchHz(const Engine& e, int lane) { return voctToHz(e.laneView(lane).pitchVoct); }

}  // namespace

TEST(engine_is_silent_without_notes) {
  Rig rig(sinePatch());
  CHECK(rig.run(0.2f) < 1e-6f);
  CHECK(rig.e.activeVoices() == 0);
}

TEST(engine_note_sounds_at_the_right_pitch_and_frees_its_voice) {
  Rig rig(sinePatch());
  rig.on(69);
  const float peak = rig.run(0.5f);
  CHECK_MSG(peak > 0.3f, "peak %g", peak);
  CHECK(rig.e.activeVoices() == 1);
  CHECK(rig.e.noteHeld(69));
  const float hz = rig.e.readout("tuner", 0);
  CHECK_MSG(std::fabs(hz - 440.f) < 2.f, "tuner %g Hz", hz);
  rig.off(69);
  rig.run(0.3f);
  CHECK(!rig.e.noteHeld(69));
  CHECK_MSG(rig.e.activeVoices() == 0, "voices %d", rig.e.activeVoices());
  CHECK(rig.run(0.05f) < 1e-5f);
}

TEST(engine_polyphony_limit_and_stealing) {
  Rig rig(sinePatch(4));
  for (int n : {60, 62, 64, 65, 67, 69}) rig.on(n);
  rig.run(0.1f);
  CHECK(rig.e.activeVoices() == 4);
  // The two oldest notes were stolen.
  CHECK(!rig.e.noteHeld(60));
  CHECK(!rig.e.noteHeld(62));
  CHECK(rig.e.noteHeld(69));
}

TEST(engine_short_note_still_opens_the_gate) {
  Rig rig(sinePatch());
  rig.on(60);
  rig.off(60);  // same block
  const float peak = rig.run(0.05f);
  CHECK_MSG(peak > 0.01f, "peak %g", peak);
}

TEST(midi_clip_player_follows_audio_time_and_chases_a_held_note) {
  Rig rig(sinePatch());
  MidiClipPlayer player;
  auto clip = std::make_shared<MidiClip>();
  clip->events = {{0.1, m2NoteOn(0, 60, 0xC000)}, {0.45, m2NoteOff(0, 60)}};
  clip->duration = 0.5;
  player.load(clip);
  player.toggle();
  CHECK(rig.run(0.05f, &player) < 1e-6f);
  CHECK(player.position() > 0.049 && player.position() < 0.051);
  CHECK(rig.run(0.1f, &player) > 0.05f);
  CHECK(rig.e.noteHeld(60));

  player.toggle();
  const double pausedAt = player.position();
  CHECK(rig.run(0.05f, &player) < 1e-6f);
  CHECK(!player.playing() && player.position() == pausedAt);
  player.seek(0.25);
  rig.run(0.01f, &player);
  CHECK(!rig.e.noteHeld(60) && player.position() == 0.25);
  player.toggle();
  CHECK(rig.run(0.05f, &player) > 0.05f);
  CHECK(rig.e.noteHeld(60));
  rig.run(0.25f, &player);
  CHECK(!player.playing() && player.position() == clip->duration);
  CHECK(!rig.e.noteHeld(60));
}

TEST(midi_clip_player_group_and_live_voices_survive_unrelated_releases) {
  Rig rig(sinePatch());
  MidiClipPlayer player;
  auto clip = std::make_shared<MidiClip>();
  clip->events = {{0, m2NoteOn(0, 60, 0xC000, 0, 0, 1)}, {0, m2NoteOn(0, 60, 0xC000, 0, 0, 2)},
                  {0.05, m2NoteOff(0, 60, 0, 1)}};
  clip->duration = 0.5;
  player.load(clip);
  rig.on(60);
  player.toggle();
  rig.run(0.02f, &player);
  CHECK(rig.e.laneView(0).gate && rig.e.laneView(1).gate && rig.e.laneView(2).gate);
  rig.run(0.1f, &player);
  CHECK(rig.e.laneView(0).gate && !rig.e.laneView(1).gate && rig.e.laneView(2).gate);
  player.stop();
  rig.run(0.02f, &player);
  CHECK(rig.e.laneView(0).gate && !rig.e.laneView(2).active);
  CHECK(!player.playing() && player.position() == 0);
}

TEST(midi_clip_player_chases_sustain_across_repeated_pedal_messages) {
  Rig rig(sinePatch());
  MidiClipPlayer player;
  auto clip = std::make_shared<MidiClip>();
  clip->events = {{0, m2ControlChange(0, 64, 0xFFFFFFFF)}, {0.05, m2NoteOn(0, 60, 0xC000)},
                  {0.1, m2NoteOff(0, 60)}, {0.15, m2ControlChange(0, 64, 0xFFFFFFFF)},
                  {0.4, m2ControlChange(0, 64, 0)}};
  clip->duration = 0.5;
  player.load(clip);
  player.seek(0.2);
  player.toggle();
  rig.run(0.03f, &player);
  CHECK(rig.e.laneView(0).gate);
  rig.run(0.2f, &player);
  CHECK(!rig.e.laneView(0).gate);
}

TEST(engine_midi2_per_note_bend_moves_one_note_only) {
  Rig rig(sinePatch());
  rig.on(60);
  rig.on(64);
  rig.run(0.05f);
  rig.e.sendUmp(m2PerNoteBend(0, 64, fromBipolar(1.f / 48.f)));  // +1 semitone of 48
  rig.run(0.05f);
  int l60 = -1, l64 = -1;
  for (int i = 0; i < 4; ++i) {
    if (rig.e.laneView(i).note == 60 && rig.e.laneView(i).active) l60 = i;
    if (rig.e.laneView(i).note == 64 && rig.e.laneView(i).active) l64 = i;
  }
  CHECK(l60 >= 0 && l64 >= 0);
  CHECK_MSG(std::fabs(lanePitchHz(rig.e, l60) - noteHz(60)) < 0.5f, "%g", lanePitchHz(rig.e, l60));
  CHECK_MSG(std::fabs(lanePitchHz(rig.e, l64) - noteHz(65)) < 0.5f, "%g", lanePitchHz(rig.e, l64));
}

TEST(engine_midi2_pitch_attribute_and_registered_pitch) {
  Rig rig(sinePatch());
  // Note 60 with attribute type 3: pitch 7.9 = 60.5 semitones.
  rig.e.sendUmp(m2NoteOn(0, 60, 0xC000, 3, uint16_t(60 * 512 + 256)));
  rig.run(0.05f);
  CHECK_MSG(std::fabs(lanePitchHz(rig.e, 0) - noteHz(60.5f)) < 0.5f, "%g", lanePitchHz(rig.e, 0));
  // Registered per-note controller #3 (pitch 7.25) retunes it to 62.25.
  rig.e.sendUmp(m2PerNoteCtrl(true, 0, 60, 3, uint32_t(62.25 * 33554432.0)));
  rig.run(0.05f);
  CHECK_MSG(std::fabs(lanePitchHz(rig.e, 0) - noteHz(62.25f)) < 0.5f, "%g", lanePitchHz(rig.e, 0));
  // Per-note management reset (S) restores the note number's pitch.
  rig.e.sendUmp(m2PerNoteMgmt(0, 60, false, true));
  rig.run(0.05f);
  CHECK_MSG(std::fabs(lanePitchHz(rig.e, 0) - noteHz(60)) < 0.5f, "%g", lanePitchHz(rig.e, 0));
}

TEST(engine_note_table_tunes_plain_notes_only) {
  Rig rig(sinePatch());
  // A quarter-tone table: note n plays 60 + (n - 60) / 2.
  std::array<float, 128> t{};
  for (int n = 0; n < 128; ++n) t[size_t(n)] = 60.f + float(n - 60) * 0.5f;
  rig.e.setNoteTable(t);
  rig.on(64);
  rig.run(0.05f);
  CHECK_MSG(std::fabs(lanePitchHz(rig.e, 0) - noteHz(62.f)) < 0.5f, "%g", lanePitchHz(rig.e, 0));
  // A pitch attribute still wins: the sender already tuned the note.
  rig.e.sendUmp(m2NoteOn(0, 70, 0xC000, 3, uint16_t(66 * 512 + 256)));
  rig.run(0.05f);
  bool seen = false;
  for (int i = 0; i < kMaxLanes; ++i)
    if (rig.e.laneView(i).active && rig.e.laneView(i).note == 70) {
      seen = true;
      CHECK_MSG(std::fabs(lanePitchHz(rig.e, i) - noteHz(66.5f)) < 0.5f, "%g", lanePitchHz(rig.e, i));
    }
  CHECK(seen);
  // A new table moves the held plain note.
  for (int n = 0; n < 128; ++n) t[size_t(n)] = float(n);
  rig.e.setNoteTable(t);
  rig.run(0.05f);
  for (int i = 0; i < kMaxLanes; ++i)
    if (rig.e.laneView(i).active && rig.e.laneView(i).note == 64)
      CHECK_MSG(std::fabs(lanePitchHz(rig.e, i) - noteHz(64.f)) < 0.5f, "%g", lanePitchHz(rig.e, i));
}

TEST(engine_midi2_pressure_and_timbre_per_note) {
  Rig rig(sinePatch());
  rig.on(60);
  rig.on(67);
  rig.run(0.02f);
  rig.e.sendUmp(m2PolyPressure(0, 67, 0xFFFFFFFFu));
  rig.e.sendUmp(m2PerNoteCtrl(true, 0, 67, 74, 0x20000000u));
  rig.run(0.05f);
  for (int i = 0; i < 2; ++i) {
    const auto v = rig.e.laneView(i);
    if (v.note == 67) {
      CHECK_MSG(v.pressure > 0.99f, "%g", v.pressure);
      CHECK_MSG(std::fabs(v.timbre - 0.125f) < 0.01f, "%g", v.timbre);
    } else {
      CHECK(v.pressure < 0.01f);
      CHECK(std::fabs(v.timbre - 0.5f) < 0.01f);
    }
  }
}

TEST(engine_midi1_bytes_play_too) {
  Rig rig(sinePatch());
  Midi1ToUmp conv;
  auto feed = [&](std::initializer_list<uint8_t> bytes) {
    for (uint8_t b : bytes) conv.feed(b, 0, 0, [&](const Ump& u) { rig.e.sendUmp(u); });
  };
  feed({0x90, 69, 100});
  CHECK(rig.run(0.1f) > 0.2f);
  feed({0xE0, 0x7F, 0x7F});  // bend up 2 semitones
  rig.run(0.05f);
  CHECK_MSG(std::fabs(lanePitchHz(rig.e, 0) - noteHz(71)) < 1.f, "%g", lanePitchHz(rig.e, 0));
  feed({0xB0, 101, 0, 0xB0, 100, 0, 0xB0, 6, 12});  // RPN 0: bend range 12
  rig.run(0.05f);
  CHECK_MSG(std::fabs(lanePitchHz(rig.e, 0) - noteHz(81)) < 2.f, "%g", lanePitchHz(rig.e, 0));
  feed({0x90, 69, 0});  // velocity 0 = note off
  rig.run(0.3f);
  CHECK(rig.e.activeVoices() == 0);
}

TEST(engine_sustain_pedal_holds_notes) {
  Rig rig(sinePatch());
  rig.e.sendUmp(m2ControlChange(0, 64, 0xFFFFFFFFu));
  rig.on(60);
  rig.run(0.05f);
  rig.off(60);
  rig.run(0.3f);
  CHECK(rig.e.activeVoices() == 1);
  rig.e.sendUmp(m2ControlChange(0, 64, 0));
  rig.run(0.3f);
  CHECK(rig.e.activeVoices() == 0);
}

TEST(engine_mono_and_legato_note_stack) {
  for (VoiceMode m : {VoiceMode::Mono, VoiceMode::Legato}) {
    Rig rig(sinePatch(8, m));
    rig.on(60);
    rig.run(0.05f);
    rig.on(64);
    rig.run(0.05f);
    CHECK(rig.e.laneView(0).note == 64);
    CHECK(activeLanes(rig.e) == 1);
    rig.off(64);
    rig.run(0.05f);
    CHECK(rig.e.laneView(0).note == 60);
    CHECK(rig.e.laneView(0).gate);
    rig.off(60);
    rig.run(0.3f);
    CHECK(rig.e.activeVoices() == 0);
  }
}

TEST(engine_drone_always_sounds) {
  Rig rig(sinePatch(8, VoiceMode::Drone));
  CHECK(rig.run(0.2f) > 0.2f);
  rig.on(72);
  rig.run(0.05f);
  CHECK(rig.e.laneView(0).note == 72);
  rig.off(72);
  CHECK(rig.run(0.3f) > 0.2f);
}

TEST(engine_mpe_member_channel_bend) {
  Rig rig(sinePatch());
  // MPE Configuration Message on the master channel: 15 member channels.
  rig.e.sendUmp(m2Controller(true, 0, 0, 6, uint32_t(15) << 25));
  rig.run(0.01f);
  CHECK(rig.e.mpe());
  rig.on(60, 1);
  rig.on(64, 2);
  rig.run(0.02f);
  rig.e.sendUmp(m2PitchBend(2, fromBipolar(2.f / 48.f)));  // +2 semitones on channel 2 only
  rig.run(0.05f);
  for (int i = 0; i < 2; ++i) {
    const auto v = rig.e.laneView(i);
    const float want = v.note == 64 ? noteHz(66) : noteHz(60);
    CHECK_MSG(std::fabs(voctToHz(v.pitchVoct) - want) < 1.f, "note %d %g", v.note, voctToHz(v.pitchVoct));
  }
}

TEST(engine_program_change_is_reported) {
  Rig rig(sinePatch());
  rig.e.sendUmp(m2ProgramChange(3, 17, true, 0, 2));
  rig.run(0.01f);
  EngineEvent ev;
  CHECK(rig.e.popEvent(ev));
  CHECK(ev.type == EventType::ProgramChange && ev.value == 17 && ev.channel == 3 && ev.bank == 2);
}

TEST(engine_macros_and_knob_pickup) {
  Rig rig(sinePatch());
  rig.e.command(Command{CommandType::SetMacro, 0, 0.8f});
  rig.run(0.01f);
  CHECK(std::fabs(rig.e.macro(0) - 0.8f) < 1e-6f);
  // A hardware knob far from 0.8 does not grab the macro ...
  rig.e.sendUmp(m2ControlChange(0, 16, fromUnit(0.1f)));
  rig.run(0.01f);
  CHECK(std::fabs(rig.e.macro(0) - 0.8f) < 1e-6f);
  CHECK(!rig.e.macroPickedUp(0));
  // ... until it passes through it, then it follows.
  rig.e.sendUmp(m2ControlChange(0, 16, fromUnit(0.805f)));
  rig.e.sendUmp(m2ControlChange(0, 16, fromUnit(0.5f)));
  rig.run(0.01f);
  CHECK_MSG(std::fabs(rig.e.macro(0) - 0.5f) < 1e-3f, "%g", rig.e.macro(0));
  // Page B through the assignable controller bank 1 (macros directly).
  rig.e.sendUmp(m2Controller(false, 0, 1, 9, fromUnit(0.25f)));
  rig.run(0.01f);
  CHECK_MSG(std::fabs(rig.e.macro(9) - 0.25f) < 1e-3f, "%g", rig.e.macro(9));
}

TEST(engine_modulation_route_moves_a_parameter) {
  // Macro 1 opens a low-pass on a saw; the voice gets louder/brighter.
  PatchBuilder b;
  b.mod("osc", "osc.basic", {{"wave", 2}})
      .mod("flt", "filt.svf", {{"cutoff", 60.f}, {"cvAmt", 0.f}})
      .mod("mac", "io.macros")
      .mod("vo", "io.voice", {{"level", 1.f}, {"spread", 0.f}})
      .mod("out", "io.out", {{"vol", 0.f}, {"clip", 0}})
      .cable("osc", "out", "flt", "in")
      .cable("flt", "lp", "vo", "in")
      .cable("vo", "l", "out", "l")
      .cable("vo", "r", "out", "r")
      .route("mac", "m1", "flt", "cutoff", 1.f);
  Rig rig(b.p);
  rig.on(48);
  const float dark = rig.run(0.2f);
  rig.e.command(Command{CommandType::SetMacro, 0, 1.f});
  rig.run(0.05f);
  const float bright = rig.run(0.2f);
  CHECK_MSG(bright > dark * 1.5f, "dark %g bright %g", dark, bright);
}

TEST(engine_parameter_cv_cable_moves_adsr_sustain) {
  Patch p = sinePatch(1);
  p.find("env")->params["s"] = 0.5f;
  PatchModule cv;
  cv.id = "bias";
  cv.type = "util.cv";
  cv.global = true;
  cv.params["offset"] = 0.25f;
  p.modules.push_back(cv);
  p.cables.push_back(Cable{{"bias", "out"}, {"env", "param:s"}});

  Rig rig(p);
  rig.on(69);
  rig.run(0.15f);
  CHECK(p.find("bias")->portAmount("out", false) == 0.f);
  CHECK(p.find("env")->portAmount("param:s", true) == 0.f);
  CHECK(std::fabs(rig.e.outputMean("env", 0) - 0.5f) < 0.001f);

  CHECK(rig.e.setPortAmount("bias", "out", false, 1.f));
  CHECK(rig.e.setPortAmount("env", "param:s", true, 1.f));
  rig.run(0.02f);
  CHECK(std::fabs(rig.e.outputMean("env", 0) - 0.75f) < 0.001f);

  CHECK(rig.e.setPortAmount("bias", "out", false, 0.5f));
  CHECK(rig.e.setPortAmount("env", "param:s", true, -0.5f));
  rig.run(0.02f);
  CHECK(std::fabs(rig.e.outputMean("env", 0) - 0.4375f) < 0.001f);

  CHECK(rig.e.setPortAmount("env", "param:s", true, 0.f));
  rig.run(0.02f);
  CHECK(std::fabs(rig.e.outputMean("env", 0) - 0.5f) < 0.001f);

  CHECK(rig.e.setPortAmount("bias", "out", false, 2.f));
  CHECK(rig.e.setPortAmount("env", "param:s", true, -2.f));
  rig.run(0.02f);
  CHECK(std::fabs(rig.e.outputMean("env", 0) - 0.25f) < 0.001f);
  CHECK(rig.e.param("env", "s") == 0.5f);
  CHECK(rig.e.noteHeld(69));
}

TEST(engine_legacy_modulation_respects_both_port_amounts) {
  PatchBuilder b;
  b.mod("bias", "util.cv", {{"offset", 0.25f}}, true)
      .mod("target", "util.cv", {}, true)
      .route("bias", "out", "target", "offset", 0.5f);
  b.p.find("target")->outputAmounts["out"] = 1.f;
  Rig rig(b.p);
  rig.run(0.02f);
  CHECK(std::fabs(rig.e.outputMean("target", 0) - 1.f) < 0.001f);

  CHECK(rig.e.setPortAmount("bias", "out", false, 0.5f));
  CHECK(rig.e.setPortAmount("target", "param:offset", true, -0.5f));
  rig.run(0.02f);
  CHECK(std::fabs(rig.e.outputMean("target", 0) + 0.25f) < 0.001f);
}

TEST(engine_discrete_parameter_cv_tracks_the_current_quantized_value) {
  PatchBuilder b;
  b.mod("bias", "util.cv", {{"offset", 0.2f}}, true)
      .mod("target", "util.cv", {}, true)
      .cable("bias", "out", "target", "param:mode");
  Rig rig(b.p);
  const int mode = findModule("util.cv")->paramIndex("mode");
  rig.run(0.02f);
  CHECK(rig.e.paramModulated("target", mode) == 0.f);

  CHECK(rig.e.setParam("target", "mode", 1.f));
  rig.run(0.02f);
  CHECK(rig.e.paramModulated("target", mode) == 0.5f);
}

TEST(engine_moving_a_cv_output_amount_preserves_the_envelope_release) {
  PatchBuilder b;
  b.mod("env", "env.adsr", {{"a", 0.002f}, {"s", 1.f}, {"r", 1.f}})
      .mod("tap", "util.cv", {}, true)
      .cable("env", "env", "tap", "in");
  b.p.find("tap")->outputAmounts["out"] = 1.f;
  b.p.wireAllNoteInputs();
  Rig rig(b.p);
  rig.on(69);
  rig.run(0.05f);
  rig.off(69);
  CHECK(rig.e.setPortAmount("env", "env", false, 0.f));
  rig.run(0.1f);
  CHECK(rig.e.outputMean("tap", 0) == 0.f);

  CHECK(rig.e.setPortAmount("env", "env", false, 1.f));
  rig.run(0.02f);
  CHECK(rig.e.outputMean("tap", 0) > 0.5f);
  rig.run(1.1f);
  CHECK(rig.e.activeVoices() == 0);
}

TEST(engine_audio_port_levels_remain_at_unity) {
  Rig rig(sinePatch(1));
  rig.on(69);
  const float peak = rig.run(0.15f);
  CHECK(peak > 0.3f);
  CHECK(!rig.e.setPortAmount("osc", "out", false, 0.f));
  CHECK(!rig.e.setPortAmount("vca", "in", true, 0.f));
  CHECK(std::fabs(rig.run(0.1f) - peak) < 0.001f);
}

TEST(engine_unpatched_input_amounts_leave_audio_and_sustain_unchanged) {
  Patch p = sinePatch(1);
  p.cables.erase(std::remove_if(p.cables.begin(), p.cables.end(), [](const Cable& c) {
    return c.to.module == "vca" && c.to.port == "cv";
  }), p.cables.end());
  Rig control(p), adjusted(p);
  control.on(69);
  adjusted.on(69);
  CHECK(control.run(0.15f) > 0.3f);
  adjusted.run(0.15f);
  for (float amount : {-1.f, -0.5f, 0.f, 0.5f, 1.f}) {
    CHECK(adjusted.e.setPortAmount("vca", "cv", true, amount));
    CHECK(adjusted.e.setPortAmount("env", "param:s", true, amount));
    control.run(0.02f);
    adjusted.run(0.02f);
    CHECK(control.l == adjusted.l && control.r == adjusted.r);
    CHECK(control.e.outputMean("env", 0) == adjusted.e.outputMean("env", 0));
  }
}

TEST(engine_unwired_inputs_hear_no_midi) {
  // Without the Note In cables, notes reach nothing: no hidden routing.
  Patch p = sinePatch();
  std::vector<Cable> kept;
  for (const auto& c : p.cables)
    if (p.find(c.from.module)->type != "io.note") kept.push_back(c);
  CHECK(kept.size() + 2 <= p.cables.size());  // pitch, gate (and velocity)
  p.cables = kept;
  Rig rig(p);
  rig.on(69);
  CHECK_MSG(rig.run(0.2f) < 1e-6f, "sound with no note cables");
}

TEST(patch_wiring_adds_visible_note_cables) {
  Patch p;
  p.modules.push_back(PatchModule{"osc", "osc.basic", 0, 0, false, {}});
  p.modules.push_back(PatchModule{"env", "env.adsr", 200, 0, false, {}});
  p.modules.push_back(PatchModule{"seq", "env.adsr", 200, 0, true, {}});  // global
  CHECK(p.wireNoteInputs("osc") == 1);
  CHECK(p.wireNoteInputs("osc") == 0);  // already cabled
  const PatchModule* note = nullptr;
  for (const auto& m : p.modules)
    if (m.type == "io.note") note = &m;
  CHECK(note != nullptr);
  CHECK(p.wireNoteInputs("seq") >= 1);  // a global envelope gets Last Note
  bool last = false;
  for (const auto& c : p.cables)
    if (c.to.module == "seq" && p.find(c.from.module)->type == "io.lastnote") last = true;
  CHECK(last);
  CHECK(p.sanitize().empty());
  // Version 1 files relied on hidden normals; loading one cables them.
  Patch v1;
  v1.modules.push_back(PatchModule{"osc", "osc.basic", 0, 0, false, {}});
  Json j = v1.toJson();
  j.set("version", 1);
  const Patch up = Patch::fromJson(j);
  CHECK(up.cables.size() == 1 && up.cables[0].to.port == "pitch");
  j.set("version", 2);
  CHECK(Patch::fromJson(j).cables.empty());
}

TEST(patch_legacy_positions_make_room_for_larger_cards_once) {
  Patch p;
  p.modules.push_back({"a", "env.adsr", 40.f, 40.f, false, {}});
  p.modules.push_back({"b", "env.adsr", 250.f, 40.f, false, {}});
  p.modules.push_back({"c", "env.adsr", 40.f, 190.f, false, {}});
  Json j = p.toJson();
  j.set("version", 2);
  const Patch migrated = Patch::fromJson(j);
  CHECK(migrated.find("a")->x == 40.f);
  CHECK(migrated.find("b")->x == 40.f + patchCardWidth(*findModule("env.adsr")) + 34.f);
  CHECK(migrated.find("c")->y == 40.f + patchCardHeight(*findModule("env.adsr")) + 82.f);
  const Patch reloaded = Patch::fromJson(migrated.toJson());
  CHECK(reloaded.find("b")->x == migrated.find("b")->x);
  CHECK(reloaded.find("c")->y == migrated.find("c")->y);
}

TEST(engine_recompile_keeps_sound_going) {
  Rig rig(sinePatch());
  rig.on(69);
  rig.run(0.2f);
  // Add a module and a cable while the note sounds.
  PatchModule m;
  m.id = "lfo";
  m.type = "mod.lfo";
  rig.e.edit().modules.push_back(m);
  rig.e.commit();
  float minPeak = 1;
  for (int i = 0; i < 10; ++i) minPeak = std::min(minPeak, rig.run(0.01f));
  CHECK_MSG(minPeak > 0.3f, "dropped to %g", minPeak);
  CHECK(rig.e.activeVoices() == 1);
  // Parameter change without a recompile.
  CHECK(rig.e.setParam("osc", "semi", 12));
  rig.run(0.2f);
  const float hz = rig.e.readout("tuner", 0);
  CHECK_MSG(std::fabs(hz - 880.f) < 4.f, "tuner %g", hz);
  CHECK(!rig.e.setParam("osc", "nope", 1));
  CHECK(!rig.e.setParam("nope", "semi", 1));
}

TEST(engine_feedback_cycle_is_allowed) {
  PatchBuilder b;
  b.mod("a", "osc.fbfm")
      .mod("b", "osc.basic", {{"wave", 0}})
      .mod("vo", "io.voice")
      .mod("out", "io.out")
      .cable("a", "out", "b", "fm")
      .cable("b", "out", "a", "mod")
      .cable("a", "out", "vo", "in")
      .cable("vo", "l", "out", "l");
  Rig rig(b.p);
  rig.on(57);
  const float peak = rig.run(0.3f);
  CHECK_MSG(peak > 0.01f && peak < 10.f, "%g", peak);
}

TEST(engine_global_effects_chain_and_voice_sum) {
  PatchBuilder b;
  b.mod("ks", "phys.ks")
      .mod("vo", "io.voice")
      .mod("dly", "fx.delay", {{"sync", 0}, {"ms", 100}})
      .mod("rev", "fx.dark")
      .mod("out", "io.out")
      .cable("ks", "out", "vo", "in")
      .cable("vo", "l", "dly", "l")
      .cable("vo", "r", "dly", "r")
      .cable("dly", "l", "rev", "l")
      .cable("dly", "r", "rev", "r")
      .cable("rev", "l", "out", "l")
      .cable("rev", "r", "out", "r");
  CHECK(b.p.wireAllNoteInputs() >= 2);  // the string's pitch and gate
  Rig rig(b.p);
  for (int n : {48, 55, 60, 64}) rig.on(n);
  CHECK(rig.run(0.5f) > 0.05f);
  for (int n : {48, 55, 60, 64}) rig.off(n);
  rig.run(1.0f);
  // The reverb tail outlives the voices.
  CHECK(rig.e.activeVoices() == 0);
  CHECK(rig.run(0.1f) > 1e-4f);
}

TEST(engine_external_midi_clock_sets_tempo) {
  Rig rig(sinePatch());
  rig.e.sendUmp(umpSystem(0xFA));
  // 100 BPM: 24 clocks per beat, one every 25 ms.
  const int samplesPerClock = int(kSr * 60.f / (100.f * 24.f));
  std::vector<float> l(static_cast<size_t>(samplesPerClock)), r(static_cast<size_t>(samplesPerClock));
  for (int i = 0; i < 24 * 8; ++i) {
    rig.e.sendUmp(umpSystem(0xF8));
    rig.e.process(l.data(), r.data(), samplesPerClock);
  }
  CHECK(rig.e.externalClock());
  CHECK_MSG(std::fabs(rig.e.tempo() - 100.f) < 3.f, "%g", rig.e.tempo());
  CHECK_MSG(std::fabs(rig.e.beatPosition() - 8.0) < 0.2, "%g", rig.e.beatPosition());
  rig.e.sendUmp(umpSystem(0xFC));
  rig.run(0.01f);
  CHECK(!rig.e.running());
}

TEST(patch_json_round_trip_and_sanitize) {
  Patch p = sinePatch();
  p.name = "Round trip";
  p.macros[3] = 0.4f;
  p.macroNames[3] = "Bright";
  p.mods.push_back(ModRoute{{"env", "env"}, {"osc", "fine"}, -0.5f});
  const std::string text = p.toJson().dump(true);
  std::vector<std::string> problems;
  Patch q = Patch::fromJson(Json::parse(text), &problems);
  CHECK(problems.empty());
  CHECK(q.toJson().dump() == p.toJson().dump());
  CHECK(q.name == "Round trip" && q.macroNames[3] == "Bright");

  Patch bad = p;
  bad.modules.push_back(PatchModule{"x", "no.such", 0, 0, false, {}});
  bad.modules.push_back(PatchModule{"final1", "io.final", 0, 0, false, {}});
  bad.modules.push_back(PatchModule{"final2", "io.final", 0, 0, false, {}});
  bad.cables.push_back(Cable{{"osc", "out"}, {"vca", "in"}});  // input already used
  bad.cables.push_back(Cable{{"osc", "nope"}, {"vo", "pan"}});
  bad.mods.push_back(ModRoute{{"osc", "out"}, {"vca", "nope"}, 0.5f});
  bad.modules[0].params["semi"] = 1000;
  const auto dropped = bad.sanitize();
  CHECK_MSG(dropped.size() == 5, "%zu", dropped.size());
  CHECK(bad.modules[0].params["semi"] <= 48);
}

TEST(patch_json_preserves_cv_port_amounts_and_parameter_cables) {
  PatchBuilder b;
  b.mod("bias", "util.cv", {{"offset", 0.25f}}, true)
      .mod("scale", "util.cv", {}, true)
      .mod("offset", "util.cv", {}, true)
      .cable("bias", "out", "scale", "in")
      .cable("bias", "out", "offset", "param:offset");
  b.p.find("bias")->outputAmounts["out"] = 0.5f;
  b.p.find("scale")->inputAmounts["in"] = -0.5f;
  b.p.find("offset")->inputAmounts["param:offset"] = 0.5f;
  b.p.find("scale")->outputAmounts["out"] = 1.f;
  b.p.find("offset")->outputAmounts["out"] = 1.f;

  std::vector<std::string> problems;
  const Patch restored = Patch::fromJson(Json::parse(b.p.toJson().dump()), &problems);
  CHECK(problems.empty());
  CHECK(restored.cables.size() == 2);
  CHECK(restored.mods.empty());
  Rig rig(restored);
  rig.run(0.02f);
  CHECK(std::fabs(rig.e.outputMean("scale", 0) + 0.0625f) < 0.001f);
  CHECK(std::fabs(rig.e.outputMean("offset", 0) - 0.5f) < 0.001f);
}

TEST(patch_migrates_legacy_amounts_for_existing_connections_only) {
  Patch p;
  p.modules.push_back({"cv", "util.cv", 0, 0, true, {{"offset", 0.25f}}});
  p.modules.push_back({"target", "util.cv", 0, 0, true, {}});
  p.modules.push_back({"mute", "util.cv", 0, 0, true, {}});
  p.cables.push_back({{"cv", "out"}, {"target", "in"}});
  p.cables.push_back({{"cv", "out"}, {"mute", "in"}});
  p.mods.push_back({{"cv", "out"}, {"target", "offset"}, 0.5f});
  p.find("mute")->inputAmounts["in"] = 0.f;
  const Patch current = Patch::fromJson(p.toJson());
  CHECK(current.find("cv")->portAmount("out", false) == 0.f);
  CHECK(current.find("target")->portAmount("param:offset", true) == 0.f);

  Json old = p.toJson();
  old.set("version", 3);
  const Patch migrated = Patch::fromJson(old);
  CHECK(migrated.find("cv")->portAmount("out", false) == 1.f);
  CHECK(migrated.find("target")->portAmount("in", true) == 1.f);
  CHECK(migrated.find("target")->portAmount("param:offset", true) == 1.f);
  CHECK(migrated.find("target")->portAmount("param:scale", true) == 0.f);
  CHECK(migrated.find("mute")->portAmount("in", true) == 0.f);

  const Patch saved = Patch::fromJson(migrated.toJson());
  CHECK(saved.toJson().dump() == migrated.toJson().dump());
  CHECK(saved.find("mute")->inputAmounts.count("in") == 1);
}

// --- Per-note controllers as modulation sources ------------------------------------

namespace {

Patch perNotePatch(float kind, float index, float range, int poly = 4) {
  Patch p = sinePatch(poly);
  PatchModule m;
  m.id = "pn";
  m.type = "io.pernote";
  m.params = {{"kind", kind}, {"index", index}, {"range", range}};
  p.modules.push_back(std::move(m));
  p.enableModRouteAmounts(ModRoute{{"pn", "out"}, {"vo", "level"}, 0.f});  // opens the output
  return p;
}

int laneOf(const Engine& e, int note) {
  for (int i = 0; i < kMaxLanes; ++i)
    if (e.laneView(i).active && e.laneView(i).gate && e.laneView(i).note == note) return i;
  return -1;
}

float perNoteOut(const Engine& e, int note) {
  const int lane = laneOf(e, note);
  return lane < 0 ? -99.f : e.laneOutput("pn", 0, lane);
}

}  // namespace

TEST(pernote_controller_moves_only_its_own_note) {
  Rig rig(perNotePatch(0, 91, 0));
  rig.on(60);
  rig.on(67);
  rig.run(0.02f);
  CHECK(!rig.e.perNoteReceived(0, perNoteSlot(true, 91)));
  rig.e.sendUmp(m2PerNoteCtrl(true, 0, 67, 91, 0xC0000000u));
  rig.e.sendUmp(m2PerNoteCtrl(false, 0, 60, 91, 0xFFFFFFFFu));  // assignable 91 is another controller
  rig.run(0.1f);
  CHECK_MSG(std::fabs(perNoteOut(rig.e, 67) - 0.75f) < 0.01f, "%g", perNoteOut(rig.e, 67));
  CHECK_MSG(std::fabs(perNoteOut(rig.e, 60)) < 0.001f, "%g", perNoteOut(rig.e, 60));
  CHECK(rig.e.perNoteReceived(0, perNoteSlot(true, 91)));
  CHECK(rig.e.perNoteReceived(0, perNoteSlot(false, 91)));
  CHECK(!rig.e.perNoteReceived(0, perNoteSlot(true, 75)));
}

TEST(pernote_assignable_and_centered_ranges) {
  Rig rig(perNotePatch(1, 200, 1));
  rig.on(60);
  rig.run(0.05f);
  CHECK(std::fabs(perNoteOut(rig.e, 60)) < 0.001f);  // nothing received: no offset
  rig.e.sendUmp(m2PerNoteCtrl(false, 0, 60, 200, 0x40000000u));
  rig.run(0.1f);
  CHECK_MSG(std::fabs(perNoteOut(rig.e, 60) + 0.5f) < 0.01f, "%g", perNoteOut(rig.e, 60));
  rig.e.sendUmp(m2PerNoteMgmt(0, 60, false, true));  // Reset
  rig.run(0.1f);
  CHECK_MSG(std::fabs(perNoteOut(rig.e, 60)) < 0.01f, "%g", perNoteOut(rig.e, 60));
}

// The order in the KeyLab capture: Detach+Reset, 74, 75, note on.
TEST(pernote_values_sent_before_the_note_start_with_it) {
  Rig rig(perNotePatch(0, 75, 1));
  for (int pass = 0; pass < 2; ++pass) {  // the second strike lands on a release tail
    rig.e.sendUmp(m2PerNoteMgmt(0, 60, true, true));
    rig.e.sendUmp(m2PerNoteCtrl(true, 0, 60, 74, 0x40000000u));
    rig.e.sendUmp(m2PerNoteCtrl(true, 0, 60, 75, 0xC0000000u));
    rig.on(60);
    rig.run(0.05f);
    const int lane = laneOf(rig.e, 60);
    CHECK(lane >= 0);
    CHECK_MSG(std::fabs(rig.e.laneView(lane).timbre - 0.25f) < 0.01f, "%g", rig.e.laneView(lane).timbre);
    CHECK_MSG(std::fabs(perNoteOut(rig.e, 60) - 0.5f) < 0.01f, "%g", perNoteOut(rig.e, 60));
    rig.e.sendUmp(m2NoteOff(0, 60, 0));
    rig.run(0.01f);
  }
}

TEST(pernote_early_values_do_not_leak_into_other_notes) {
  Rig rig(perNotePatch(0, 75, 0));
  rig.e.sendUmp(m2PerNoteCtrl(true, 0, 60, 75, 0xFFFFFFFFu));
  rig.on(62);
  rig.run(0.05f);
  CHECK(std::fabs(perNoteOut(rig.e, 62)) < 0.001f);
  rig.run(0.2f);  // too old by now
  rig.on(60);
  rig.run(0.05f);
  CHECK_MSG(std::fabs(perNoteOut(rig.e, 60)) < 0.001f, "%g", perNoteOut(rig.e, 60));
  rig.e.sendUmp(m2PerNoteCtrl(true, 0, 65, 75, 0xFFFFFFFFu));
  rig.e.sendUmp(m2PerNoteMgmt(0, 65, false, true));  // Reset discards it
  rig.on(65);
  rig.run(0.05f);
  CHECK_MSG(std::fabs(perNoteOut(rig.e, 65)) < 0.001f, "%g", perNoteOut(rig.e, 65));
}

TEST(pernote_note_bend_follows_both_bend_messages) {
  Rig rig(perNotePatch(2, 0, 0));
  // Struck at 60.5 by its pitch attribute: that is its rest position.
  rig.e.sendUmp(m2NoteOn(0, 60, 0xC000, 3, uint16_t(60 * 512 + 256)));
  rig.run(0.05f);
  CHECK(std::fabs(perNoteOut(rig.e, 60)) < 0.001f);
  rig.e.sendUmp(m2PerNoteCtrl(true, 0, 60, 3, uint32_t(63.5 * 33554432.0)));
  rig.run(0.1f);
  CHECK_MSG(std::fabs(perNoteOut(rig.e, 60) - 0.25f) < 0.01f, "%g", perNoteOut(rig.e, 60));
  CHECK(rig.e.perNoteReceived(0, kPerNoteBendSlot));
  rig.on(67);
  rig.e.sendUmp(m2PerNoteBend(0, 67, fromBipolar(-6.f / 48.f)));
  rig.run(0.1f);
  CHECK_MSG(std::fabs(perNoteOut(rig.e, 67) + 0.5f) < 0.01f, "%g", perNoteOut(rig.e, 67));
}

TEST(pernote_route_changes_the_sound_and_is_saved) {
  Patch p = perNotePatch(0, 91, 0);
  p.mods.push_back(ModRoute{{"pn", "out"}, {"vo", "level"}, -0.5f});
  p.enableModRouteAmounts(p.mods.back());
  const Patch back = Patch::fromJson(p.toJson());
  const PatchModule* m = back.find("pn");
  CHECK(m && m->params.count("index") && m->params.at("index") == 91.f);
  Rig rig(back);
  rig.on(60);
  rig.run(0.05f);
  const float before = rig.run(0.05f);
  rig.e.sendUmp(m2PerNoteCtrl(true, 0, 60, 91, 0xFFFFFFFFu));
  rig.run(0.1f);
  const float after = rig.run(0.05f);
  CHECK_MSG(after < before * 0.5f, "%g -> %g", before, after);
}
