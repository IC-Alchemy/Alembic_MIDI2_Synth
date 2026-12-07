// Behavioral control-smoothing tests: instantiate only through the public registry.
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "core/module.h"
#include "test_main.h"

using namespace alembic;

namespace {
using Stereo = std::array<float, 2>;
using Audio = std::vector<Stereo>;
using Signal = std::function<Stereo(int)>;
constexpr float kRates[] = {44100.f, 48000.f, 96000.f};
constexpr int kBlocks[] = {1, 7, 32};
constexpr float kTolerance = 3e-6f;
constexpr float kHalfDb = -6.020599913f;
constexpr float kFourDb = 12.041199826f;
constexpr double kPi = 3.14159265358979323846;

Signal constant(Stereo value) { return [value](int) { return value; }; }
int fadeSamples(float sr) { return int(std::ceil(double(sr) * 0.005)); }

struct Fixture {
  const ModuleDef* def = nullptr;
  std::unique_ptr<ModuleDsp> dsp;
  std::vector<float> params = std::vector<float>(kMaxParams, 0.f);
  float input[kMaxPorts][kBlock] = {};
  float output[kMaxPorts][kBlock] = {};
  GlobalInfo global;
  LaneInfo lane;
  ProcessArgs args;
  bool valid = true;
  int cursor = 0;
  int rightPort = 1;

  Fixture(const char* type, float sr) {
    def = findModule(type);
    CHECK_MSG(def != nullptr, "missing module %s", type);
    if (!def) { valid = false; return; }
    CHECK_MSG(bool(def->make), "%s has no factory", type);
    if (!def->make) { valid = false; return; }
    dsp = def->make();
    CHECK_MSG(bool(dsp), "%s factory returned null", type);
    if (!dsp) { valid = false; return; }
    for (size_t i = 0; i < def->params.size(); ++i) params[i] = def->params[i].def;
    args.sampleRate = global.sampleRate = sr;
    args.global = &global;
    args.p = params.data();
    if (def->rate == Rate::Voice) args.lane = &lane;
    const bool voice = def->type == "io.voice";
    const bool analyzer = def->type == "io.analyzer";
    const bool final = def->type == "io.final";
    const int left = def->inputIndex(voice || analyzer ? "in" : final ? "l1" : "l");
    rightPort = voice || analyzer ? -1 : def->inputIndex(final ? "r1" : "r");
    // Audio starts at port 0; Analyzer emits pitch/gate/level rather than stereo.
    valid = left == 0 && (voice || analyzer || rightPort == 1) &&
            (analyzer ? def->outputIndex("pitch") == 0 && def->outputIndex("gate") == 1 &&
                            def->outputIndex("level") == 2
                      : def->outputIndex("l") == 0 && def->outputIndex("r") == 1);
    CHECK_MSG(valid, "%s unexpected audio port layout", type);
    for (int p = 0; p < kMaxPorts; ++p) {
      args.in[p] = input[p];
      args.out[p] = output[p];
    }
    args.connected[0] = true;
    if (rightPort >= 0) args.connected[rightPort] = true;
    dsp->prepare(sr);  // Deliberately no reset: prepare alone must prime startup snapping.
  }

  void set(const char* key, float value) {
    if (!valid) return;
    const int p = def->paramIndex(key);
    CHECK_MSG(p >= 0 && p < kMaxParams, "%s missing parameter %s", def->type.c_str(), key);
    if (p < 0 || p >= kMaxParams) { valid = false; return; }
    params[size_t(p)] = value;
  }

  void restart(bool prepareAgain) {
    if (!valid) return;
    if (prepareAgain) dsp->prepare(args.sampleRate);
    else dsp->reset();
    cursor = 0;
    global.blockIndex = 0;
    global.beatPosition = 0;
  }

  Audio render(int count, int block, const Signal& signal) {
    Audio result(size_t(count), Stereo{});
    if (!valid) return result;
    for (int pos = 0; pos < count;) {
      args.frames = std::min(block, count - pos);
      for (int n = 0; n < args.frames; ++n) {
        const Stereo x = signal(cursor + n);
        input[0][n] = x[0];
        if (rightPort >= 0) input[rightPort][n] = x[1];
        output[0][n] = output[1][n] = std::numeric_limits<float>::quiet_NaN();
      }
      global.beatPosition = double(cursor) / args.sampleRate * 2.0;
      dsp->process(args);  // Unchanged targets are presented again on every call.
      for (int n = 0; n < args.frames; ++n)
        result[size_t(pos + n)] = {output[0][n], output[1][n]};
      pos += args.frames;
      cursor += args.frames;
      ++global.blockIndex;
    }
    return result;
  }
};

// Inputs are immutable original-block snapshots; only the span views advance.
// Keep the legacy whole-block call without span metadata to test its fallback too.
bool processSpanBlock(Fixture& f, bool split) {
  constexpr int frames = 32;
  static_assert(kBlock >= frames);
  const int sizes[] = {1, 7, 24};
  std::vector<float> readouts(size_t(f.def->readouts));
  for (size_t i = 0; i < readouts.size(); ++i) readouts[i] = f.dsp->readout(int(i));
  const auto peaks = f.dsp->mixerPeaks(0);
  for (size_t p = 0; p < f.def->outputs.size(); ++p)
    std::fill_n(f.output[p], frames, std::numeric_limits<float>::quiet_NaN());
  int offset = 0;
  for (int s = 0; s < (split ? 3 : 1); ++s) {
    ProcessArgs a = f.args;
    a.frames = split ? sizes[s] : frames;
    a.blockFrames = split ? frames : 0;
    a.blockOffset = offset;
    for (int p = 0; p < kMaxPorts; ++p) {
      a.in[p] = f.input[p] + offset;
      a.out[p] = f.output[p] + offset;
      a.blockIn[p] = split ? f.input[p] : nullptr;
    }
    GlobalInfo global = f.global;
    global.beatPosition = double(f.cursor + offset) / a.sampleRate * global.tempoBpm / 60.0;
    if (global.lastPitchBlock) global.lastPitchBlock += offset;
    if (global.anyGateBlock) global.anyGateBlock += offset;
    a.global = &global;
    LaneInfo lane = f.lane;
    if (lane.pitchBlock) lane.pitchBlock += offset;
    if (lane.pressureBlock) lane.pressureBlock += offset;
    if (lane.timbreBlock) lane.timbreBlock += offset;
    if (a.lane) a.lane = &lane;
    f.dsp->process(a);
    if (!a.lastSpan()) {
      for (size_t i = 0; i < readouts.size(); ++i) {
        const bool unchanged = f.dsp->readout(int(i)) == readouts[i];
        CHECK_MSG(unchanged, "%s published readout %zu before last span", f.def->type.c_str(), i);
        if (!unchanged) return false;
      }
      const auto current = f.dsp->mixerPeaks(0);
      const bool unchanged = current.left == peaks.left && current.right == peaks.right;
      CHECK_MSG(unchanged, "%s published mixer peaks before last span", f.def->type.c_str());
      if (!unchanged) return false;
    }
    offset += a.frames;
  }
  f.cursor += frames;
  ++f.global.blockIndex;
  return true;
}

bool checkSpanBlock(const Fixture& whole, const Fixture& split) {
  for (size_t p = 0; p < whole.def->outputs.size(); ++p) {
    for (int n = 0; n < 32; ++n) {
      const float expected = whole.output[p][n], actual = split.output[p][n];
      const bool ok = std::isfinite(expected) && std::isfinite(actual) &&
                      std::fabs(actual - expected) <= kTolerance;
      CHECK_MSG(ok, "%s block %llu port %zu sample %d: split %.9g, whole %.9g",
                whole.def->type.c_str(), static_cast<unsigned long long>(whole.global.blockIndex),
                p, n, actual, expected);
      if (!ok) return false;
    }
  }
  for (int i = 0; i < whole.def->readouts; ++i) {
    const float expected = whole.dsp->readout(i), actual = split.dsp->readout(i);
    const bool ok = std::isfinite(expected) && std::isfinite(actual) &&
                    std::fabs(actual - expected) <= kTolerance;
    CHECK_MSG(ok, "%s readout %d differs across spans: %.9g vs %.9g",
              whole.def->type.c_str(), i, actual, expected);
    if (!ok) return false;
  }
  const auto expected = whole.dsp->mixerPeaks(0), actual = split.dsp->mixerPeaks(0);
  const bool ok = std::fabs(actual.left - expected.left) <= kTolerance &&
                  std::fabs(actual.right - expected.right) <= kTolerance;
  CHECK_MSG(ok, "%s mixer peaks differ across spans", whole.def->type.c_str());
  return ok;
}

void unityOutput(Fixture& f) {
  f.set("vol", 0.f);
  f.set("clip", 0.f);
  if (f.def && f.def->type == "io.final") f.set("comp", 0.f);
}

void checkFlat(const Audio& audio, Stereo expected, const char* label) {
  for (size_t n = 0; n < audio.size(); ++n) {
    for (int c = 0; c < 2; ++c) {
      const float value = audio[n][size_t(c)];
      const bool ok = std::isfinite(value) && std::fabs(value - expected[size_t(c)]) <= kTolerance;
      CHECK_MSG(ok, "%s sample %zu ch %d: got %.9g, expected %.9g", label, n, c, value, expected[size_t(c)]);
      if (!ok) return;
    }
  }
}

void checkSame(const Audio& actual, const Audio& expected, const char* label) {
  CHECK(actual.size() == expected.size());
  if (actual.size() != expected.size()) return;
  for (size_t n = 0; n < actual.size(); ++n) {
    for (int c = 0; c < 2; ++c) {
      const float value = actual[n][size_t(c)], ref = expected[n][size_t(c)];
      const bool ok = std::isfinite(value) && std::isfinite(ref) && std::fabs(value - ref) <= kTolerance;
      CHECK_MSG(ok, "%s sample %zu ch %d: got %.9g, reference %.9g", label, n, c, value, ref);
      if (!ok) return;
    }
  }
}

// Accept advance-before-output or output-before-advance, and floor/ceil of
// 220.5 samples at 44.1 kHz. Neither block-sized fades nor repeated-target
// restarts fit this envelope; the target must be exact by sample ceil(5 ms).
void checkFade(const Audio& actual, const Audio& from, const Audio& to,
               float sr, int block, const char* label) {
  CHECK(actual.size() == from.size() && actual.size() == to.size());
  if (actual.size() != from.size() || actual.size() != to.size()) return;
  const int lowCount = int(std::floor(double(sr) * 0.005));
  const int highCount = fadeSamples(sr);
  CHECK(actual.size() > size_t(highCount));
  for (size_t n = 0; n < actual.size(); ++n) {
    const float low = std::min(1.f, float(n) / float(highCount));
    const float high = std::min(1.f, float(n + 1) / float(lowCount));
    for (int c = 0; c < 2; ++c) {
      const float a = from[n][size_t(c)], b = to[n][size_t(c)];
      const float lo = a + (b - a) * low, hi = a + (b - a) * high;
      const float y = actual[n][size_t(c)];
      const bool ok = std::isfinite(y) && y >= std::min(lo, hi) - kTolerance &&
                      y <= std::max(lo, hi) + kTolerance;
      CHECK_MSG(ok, "%s sr %.0f block %d sample %zu ch %d: %.9g outside [%.9g, %.9g]",
                label, sr, block, n, c, y, std::min(lo, hi), std::max(lo, hi));
      if (!ok) return;
    }
  }
}

void checkFade(const Audio& actual, Stereo from, Stereo to, float sr, int block, const char* label) {
  checkFade(actual, Audio(actual.size(), from), Audio(actual.size(), to), sr, block, label);
}

void checkSilentTail(const Audio& audio, int start, const char* label) {
  for (size_t n = size_t(start); n < audio.size(); ++n) {
    const bool silent = audio[n][0] == 0.f && audio[n][1] == 0.f;
    CHECK_MSG(silent, "%s sample %zu not true mute: %.9g, %.9g", label, n, audio[n][0], audio[n][1]);
    if (!silent) return;
  }
}

void noCompression(Fixture& f) {
  if (f.def && f.def->type == "dyn.fbcomp") {
    f.set("amount", 0.f);  // Feedback recipe's equivalent of ratio 1.
    f.set("thresh", 1.f);
  } else {
    f.set("ratio", 1.f);
    if (f.def && f.def->type == "io.final") {
      unityOutput(f);
      f.set("comp", 1.f);
    }
  }
}

void configureEffect(Fixture& f) {
  const std::string& type = f.def->type;
  if (type == "fx.delay" || type == "fx.tape" || type == "fx.bbd") {
    f.set("sync", 0.f);
    f.set("ms", 400.f);
    f.set("fb", 0.f);
  }
  if (type == "fx.delay") f.set("ratio", 1.f);
  if (type == "fx.tape") f.set("wow", 0.f);
  if (type == "fx.chorus") {
    f.set("depth", 0.f);
    f.set("base", 30.f);
  }
  if (type == "fx.swarm") f.set("regen", 0.f);
  // At the default size the first tap is ~146 samples late, after the window
  // where the crossfade test compares dry and wet; size 0 puts every tap one
  // sample back.
  if (type == "fx.diffuse") f.set("size", 0.f);
}
}  // namespace

TEST(fx_spans_effects_and_output_meters_match_whole_blocks) {
  for (const char* type : {"io.out", "io.final", "dyn.comp", "dyn.fbcomp", "fx.dark", "fx.room",
                           "fx.delay", "fx.tape", "fx.bbd", "fx.chorus", "fx.swarm", "fx.diffuse", "fx.grain"}) {
    for (float sr : kRates) {
      Fixture whole(type, sr), split(type, sr);
      if (!whole.valid || !split.valid) return;
      const std::string id = type;
      for (Fixture* f : {&whole, &split}) {
        configureEffect(*f);
        if (id == "io.out" || id == "io.final") unityOutput(*f);
        if (id == "io.final") f->set("comp", 1.f);
        if (f->def->paramIndex("ms") >= 0) f->set("ms", id == "fx.bbd" ? 90.f : 25.f);
        if (id == "fx.bbd" || id == "fx.swarm") f->args.connected[2] = true;
      }
      // Long enough for BBD/reverb histories and multiple 75-block meter windows.
      for (int b = 0; b < 512; ++b) {
        if (b == 96 || b == 256) {
          for (Fixture* f : {&whole, &split}) {
            const bool changed = b == 96;
            if (f->def->paramIndex("mix") >= 0) f->set("mix", changed ? 0.9f : 0.2f);
            if (f->def->paramIndex("width") >= 0) f->set("width", changed ? 2.f : 0.f);
            if (f->def->paramIndex("makeup") >= 0) f->set("makeup", changed ? kFourDb : 0.f);
            if (id == "io.out" || id == "io.final") {
              f->set("vol", changed ? kHalfDb : 0.f);
              f->set("clip", changed ? 1.f : 0.f);
            }
            if (id == "io.final") f->set("comp", changed ? 0.f : 1.f);
          }
        }
        for (int n = 0; n < 32; ++n) {
          const double t = double(b * 32 + n) / sr;
          const float left = 0.3f * float(std::sin(2.0 * kPi * 317.0 * t));
          const float right = 0.2f * float(std::sin(2.0 * kPi * 503.0 * t));
          for (Fixture* f : {&whole, &split}) {
            f->input[0][n] = left;
            f->input[1][n] = right;
            if (id == "fx.bbd" || id == "fx.swarm")
              f->input[2][n] = n == 0 ? -0.5f : n < 8 ? 0.4f : -0.1f;
          }
        }
        if (!processSpanBlock(whole, false) || !processSpanBlock(split, true) ||
            !checkSpanBlock(whole, split)) return;
        if (id == "io.out" || id == "io.final") {
          if (b == 73) CHECK(whole.dsp->readout(2) == 0.f);
          if (b == 74) CHECK(whole.dsp->readout(2) > 0.f);
        }
      }
    }
  }
}

TEST(fx_spans_voice_uses_full_pan_cv_and_sample_level_cv) {
  for (float sr : kRates) {
    Fixture whole("io.voice", sr), split("io.voice", sr);
    if (!whole.valid || !split.valid) return;
    for (Fixture* f : {&whole, &split}) {
      f->args.connected[1] = f->args.connected[2] = true;
      f->lane.perNoteVolume = 0.7f;
      f->lane.perNotePan = 0.1f;
      f->lane.random = 0.3f;
    }
    for (int b = 0; b < 160; ++b) {
      for (Fixture* f : {&whole, &split}) {
        f->set("level", b < 32 ? 0.8f : b < 96 ? 0.2f : 0.6f);
        for (int n = 0; n < 32; ++n) {
          f->input[0][n] = 0.25f + 0.1f * float(std::sin(2.0 * kPi * 317.0 * (b * 32 + n) / sr));
          // Different span means expose accidental averaging of the offset view.
          f->input[1][n] = (n == 0 ? 0.9f : n < 8 ? -0.8f : 0.35f) * (b < 64 ? 1.f : -1.f);
          f->input[2][n] = float(n % 9) / 8.f;
        }
      }
      if (!processSpanBlock(whole, false) || !processSpanBlock(split, true) ||
          !checkSpanBlock(whole, split)) return;
    }
  }
}

TEST(fx_spans_analyzer_pitch_gate_level_and_meter_cadence_match) {
  for (float sr : kRates) {
    Fixture whole("io.analyzer", sr), split("io.analyzer", sr);
    if (!whole.valid || !split.valid) return;
    bool heardPitch = false, heardLevel = false;
    for (int b = 0; b < 160; ++b) {
      for (int n = 0; n < 32; ++n) {
        const float x = 0.4f * float(std::sin(2.0 * kPi * 440.0 * (b * 32 + n) / sr));
        whole.input[0][n] = split.input[0][n] = x;
      }
      if (!processSpanBlock(whole, false) || !processSpanBlock(split, true) ||
          !checkSpanBlock(whole, split)) return;
      for (int n = 0; n < 32; ++n) {
        heardPitch = heardPitch || whole.output[1][n] > 0.5f;
        heardLevel = heardLevel || whole.output[2][n] > 0.1f;
      }
      if (b == 73) CHECK(whole.dsp->readout(4) == 0.f);
      if (b == 74) CHECK(whole.dsp->readout(4) > 0.3f);
    }
    CHECK_MSG(heardPitch, "Analyzer must detect the test tone at %.0f Hz sample rate", sr);
    CHECK(heardLevel);
  }
}

TEST(fx_smoothing_output_mute_gain_and_balance_are_5ms) {
  const Stereo input{0.625f, -0.25f};
  for (const char* type : {"io.out", "io.final"}) {
    const bool final = std::string(type) == "io.final";
    for (float sr : kRates) for (int block : kBlocks) {
      Fixture f(type, sr);
      if (!f.valid) return;
      unityOutput(f);
      const int count = fadeSamples(sr) + 2 * block;
      const char* mute = final ? "mute1" : "mute";
      const char* volume = final ? "lvl1" : "vol";
      const char* pan = final ? "pan1" : "pan";
      checkFlat(f.render(block, block, constant(input)), input, type);
      f.set(mute, 1.f);
      const auto muted = f.render(count, block, constant(input));
      checkFade(muted, input, Stereo{0.f, 0.f}, sr, block, type);
      checkSilentTail(muted, fadeSamples(sr), type);
      f.set(mute, 0.f);
      checkFade(f.render(count, block, constant(input)), Stereo{0.f, 0.f}, input, sr, block, type);
      const Stereo half{input[0] * 0.5f, input[1] * 0.5f};
      f.set(volume, kHalfDb);
      checkFade(f.render(count, block, constant(input)), input, half, sr, block, type);
      f.set(pan, 1.f);
      checkFade(f.render(count, block, constant(input)), half, Stereo{0.f, half[1]}, sr, block, type);
      f.set(volume, -60.f);
      const auto floor = f.render(count, block, constant(input));
      checkFade(floor, Stereo{0.f, half[1]}, Stereo{0.f, 0.f}, sr, block, type);
      checkSilentTail(floor, fadeSamples(sr), type);
    }
  }
}

TEST(fx_smoothing_voice_level_pan_and_note_volume_are_5ms) {
  for (float sr : kRates) for (int block : kBlocks) {
    Fixture f("io.voice", sr);
    if (!f.valid) return;
    f.set("level", 1.f);
    f.set("spread", 0.f);
    f.set("pan", -1.f);
    const auto input = constant({0.5f, 0.f});
    const int count = fadeSamples(sr) + 2 * block;
    checkFlat(f.render(block, block, input), {0.5f, 0.f}, "voice startup");
    f.set("level", 0.5f);
    checkFade(f.render(count, block, input), Stereo{0.5f, 0.f}, Stereo{0.25f, 0.f}, sr, block, "voice level");
    f.set("pan", 1.f);
    checkFade(f.render(count, block, input), Stereo{0.25f, 0.f}, Stereo{0.f, 0.25f}, sr, block, "voice pan");
    f.lane.perNoteVolume = 0.f;
    const auto muted = f.render(count, block, input);
    checkFade(muted, Stereo{0.f, 0.25f}, Stereo{0.f, 0.f}, sr, block, "note volume mute");
    checkSilentTail(muted, fadeSamples(sr), "note volume mute");
    f.lane.perNoteVolume = 1.f;
    checkFade(f.render(count, block, input), Stereo{0.f, 0.f}, Stereo{0.f, 0.25f}, sr, block, "note volume restore");
    f.lane.perNotePan = -1.f;
    const float center = 0.25f * std::sqrt(0.5f);
    checkFade(f.render(count, block, input), Stereo{0.f, 0.25f}, Stereo{center, center}, sr, block, "note pan");
  }
}

TEST(fx_smoothing_output_clip_crossfades_preserve_transfer_and_unclipped_headroom) {
  const Stereo dry{2.f, -3.f}, clipped{2.f / 3.f, -0.75f};
  for (const char* type : {"io.out", "io.final"}) {
    for (float sr : kRates) for (int block : kBlocks) {
      Fixture f(type, sr);
      if (!f.valid) return;
      unityOutput(f);
      const int count = fadeSamples(sr) + 2 * block;
      checkFlat(f.render(block, block, constant(dry)), dry, "clip initially off");
      f.set("clip", 1.f);
      const auto on = f.render(count, block, constant(dry));
      checkFade(on, dry, clipped, sr, block, type);
      // During the crossfade the dry branch can still exceed unity.
      for (size_t n = size_t(fadeSamples(sr)); n < on.size(); ++n)
        CHECK(std::isfinite(on[n][0]) && std::isfinite(on[n][1]) &&
              std::fabs(on[n][0]) <= 1.f && std::fabs(on[n][1]) <= 1.f);
      f.set("clip", 0.f);
      const auto off = f.render(count, block, constant(dry));
      checkFade(off, clipped, dry, sr, block, type);
      CHECK(off.back()[0] > 1.f && off.back()[1] < -1.f);
      f.set("clip", 1.f);
      f.restart(false);
      checkFlat(f.render(block, block, constant(dry)), clipped, "clip snaps after reset");
      for (float x : {-8.f, -1.f, -0.25f, 0.f, 0.25f, 1.f, 8.f}) {
        const float y = x / (1.f + std::fabs(x));
        checkFlat(f.render(block, block, constant({x, -x})), {y, -y}, "unchanged softClip transfer");
      }
    }
  }
}

TEST(fx_smoothing_final_master_floor_is_true_mute_and_fades_back) {
  for (float sr : kRates) for (int block : kBlocks) {
    Fixture f("io.final", sr);
    if (!f.valid) return;
    unityOutput(f);
    const Stereo input{0.5f, -0.25f};
    const int count = fadeSamples(sr) + 2 * block;
    checkFlat(f.render(block, block, constant(input)), input, "final master startup");
    f.set("vol", -60.f);
    const auto muted = f.render(count, block, constant(input));
    checkFade(muted, input, Stereo{0.f, 0.f}, sr, block, "final master mute");
    checkSilentTail(muted, fadeSamples(sr), "final master mute");
    f.set("vol", 0.f);
    checkFade(f.render(count, block, constant(input)), Stereo{0.f, 0.f}, input, sr, block, "final master restore");
  }
}

TEST(fx_smoothing_makeup_is_linear_gain_at_unity_ratio) {
  for (const char* type : {"dyn.comp", "dyn.fbcomp", "io.final"}) {
    for (float sr : kRates) for (int block : kBlocks) {
      Fixture f(type, sr);
      if (!f.valid) return;
      noCompression(f);
      f.set("makeup", 0.f);
      const Stereo dry{0.125f, -0.0625f}, wet{0.5f, -0.25f};
      const int count = fadeSamples(sr) + 2 * block;
      checkFlat(f.render(block, block, constant(dry)), dry, type);
      f.set("makeup", kFourDb);
      checkFade(f.render(count, block, constant(dry)), dry, wet, sr, block, type);
      f.set("makeup", 0.f);
      checkFade(f.render(count, block, constant(dry)), wet, dry, sr, block, type);
      for (bool prepareAgain : {false, true}) {
        f.set("makeup", kFourDb);
        f.restart(prepareAgain);
        checkFlat(f.render(block, block, constant(dry)), wet, "makeup startup snap");
        f.set("makeup", 0.f);
        checkFade(f.render(count, block, constant(dry)), wet, dry, sr, block, "makeup after restart");
      }
    }
  }
}

TEST(fx_smoothing_final_compressor_bypass_converges_without_restarting) {
  // Ratio 1 with nonzero makeup distinguishes wet from dry without relying on
  // detector attack/release. Re-enable must not reset the bypass ramp each block.
  for (float sr : kRates) for (int block : kBlocks) {
    Fixture f("io.final", sr);
    if (!f.valid) return;
    noCompression(f);
    f.set("makeup", kFourDb);
    const Stereo dry{0.125f, -0.0625f}, wet{0.5f, -0.25f};
    const int count = fadeSamples(sr) + 2 * block;
    checkFlat(f.render(block, block, constant(dry)), wet, "compressor initially enabled");
    for (int cycle = 0; cycle < 2; ++cycle) {
      f.set("comp", 0.f);
      checkFade(f.render(count, block, constant(dry)), wet, dry, sr, block, "compressor bypass");
      checkFlat(f.render(count, block, constant(dry)), dry, "compressor stays bypassed");
      f.set("comp", 1.f);
      checkFade(f.render(count, block, constant(dry)), dry, wet, sr, block, "compressor re-enable");
      checkFlat(f.render(count, block, constant(dry)), wet, "compressor stays enabled");
    }
  }
}

TEST(fx_dark_registry_has_no_freeze_and_keeps_mix_width_indices) {
  const auto* def = findModule("fx.dark");
  CHECK(def != nullptr);
  if (!def) return;
  CHECK(def->dspInputCount() == 2);
  CHECK(def->inputIndex("l") == 0);
  CHECK(def->inputIndex("r") == 1);
  CHECK(def->inputIndex("freeze") == -1);
  CHECK(def->inputIndex(paramPortKey("freeze")) == -1);
  CHECK(def->paramIndex("freeze") == -1);
  CHECK(def->params.size() == 11);
  CHECK(def->paramIndex("mix") == 6);
  CHECK(def->paramIndex("width") == 7);
  CHECK(def->paramIndex("voicing") == 8);
  for (const char* key : {"mix", "width", "bassdecay", "trebledecay"}) {
    const int port = def->inputIndex(paramPortKey(key));
    CHECK(port >= 0);
    if (port >= 0) CHECK(def->inputs[size_t(port)].paramIndex == def->paramIndex(key));
  }
}

TEST(fx_dark_fdn8_renders_a_distinct_stereo_tail) {
  Fixture character("fx.dark", 48000.f), fdn("fx.dark", 48000.f);
  if (!character.valid || !fdn.valid) return;
  character.set("mix", 1.f);
  fdn.set("mix", 1.f);
  fdn.set("voicing", 1.f);
  fdn.set("bassdecay", 0.6f);
  fdn.set("trebledecay", 0.4f);
  const Signal impulse = [](int n) -> Stereo { return {n == 0 ? 0.5f : 0.f, 0.f}; };
  const auto a = character.render(24000, 128, impulse), b = fdn.render(24000, 128, impulse);
  float response = 0.f, stereo = 0.f, difference = 0.f;
  for (size_t i = 0; i < b.size(); ++i) {
    CHECK(std::isfinite(b[i][0]) && std::isfinite(b[i][1]));
    response = std::max(response, std::fabs(b[i][0]));
    stereo = std::max(stereo, std::fabs(b[i][0] - b[i][1]));
    difference = std::max(difference, std::fabs(b[i][0] - a[i][0]));
  }
  CHECK(response > 1e-5f);
  CHECK(stereo > 1e-5f);
  CHECK(difference > 1e-5f);
}

TEST(fx_dark_width_controls_wet_stereo_without_changing_dry_mix) {
  for (float sr : kRates) for (int block : kBlocks) {
    Fixture f("fx.dark", sr);
    if (!f.valid) return;
    f.set("mix", 1.f);
    f.set("width", 0.f);
    const Signal input = [sr](int n) -> Stereo {
      const float x = 0.25f * float(std::sin(2.0 * kPi * 317.0 * n / sr));
      return {x, x * 0.5f};
    };
    const int warmCount = int(sr / 4);
    const auto mono = f.render(warmCount, block, input);
    float energy = 0.f;
    for (const auto& sample : mono) {
      CHECK(std::isfinite(sample[0]) && std::isfinite(sample[1]));
      CHECK(std::fabs(sample[0] - sample[1]) <= kTolerance);
      energy = std::max(energy, std::fabs(sample[0]));
    }
    CHECK_MSG(energy > 1e-5f, "mono wet reference must not be silent");
    f.set("width", 2.f);
    const auto wide = f.render(warmCount, block, input);
    float separation = 0.f;
    for (const auto& sample : wide) {
      CHECK(std::isfinite(sample[0]) && std::isfinite(sample[1]));
      separation = std::max(separation, std::fabs(sample[0] - sample[1]));
    }
    CHECK_MSG(separation > 1e-5f, "width must change the wet stereo image");
    f.set("mix", 0.f);
    f.render(fadeSamples(sr) + block, block, input);
    checkFlat(f.render(block, block, constant({0.375f, -0.25f})),
              {0.375f, -0.25f}, "wide reverb at mix zero stays dry");
  }
}

TEST(fx_smoothing_all_effect_mixes_follow_5ms_dry_wet_crossfades) {
  for (const char* type : {"fx.dark", "fx.room", "fx.delay", "fx.tape", "fx.bbd",
                           "fx.chorus", "fx.swarm", "fx.diffuse", "fx.grain"}) {
    for (float sr : kRates) for (int block : kBlocks) {
      Fixture changing(type, sr), dry(type, sr), wet(type, sr);
      if (!changing.valid || !dry.valid || !wet.valid) return;
      for (Fixture* f : {&changing, &dry, &wet}) configureEffect(*f);
      changing.set("mix", 0.f);
      dry.set("mix", 0.f);
      wet.set("mix", 1.f);
      // Prime controls on silence, keeping delay/reverb histories empty. Matched
      // reference instances also handle swarm's immediate allpass feedthrough.
      for (Fixture* f : {&changing, &dry, &wet}) f->render(block, block, constant({0.f, 0.f}));
      const int count = fadeSamples(sr) + 2 * block;
      const auto input = constant({0.375f, -0.25f});
      for (int direction = 0; direction < 2; ++direction) {
        changing.set("mix", direction == 0 ? 1.f : 0.f);
        const auto actual = changing.render(count, block, input);
        const auto dryAudio = dry.render(count, block, input);
        const auto wetAudio = wet.render(count, block, input);
        checkFlat(dryAudio, {0.375f, -0.25f}, type);
        float separation = 0.f;
        for (int n = 0; n < fadeSamples(sr) / 4; ++n)
          for (int c = 0; c < 2; ++c)
            separation = std::max(separation, std::fabs(dryAudio[size_t(n)][size_t(c)] - wetAudio[size_t(n)][size_t(c)]));
        if (direction == 0) CHECK_MSG(separation > 0.02f, "%s needs distinguishable dry/wet at transition", type);
        checkFade(actual, direction == 0 ? dryAudio : wetAudio, direction == 0 ? wetAudio : dryAudio, sr, block, type);
      }
      // Reset every history together: nonzero first mix must snap, not fade in.
      changing.set("mix", 0.25f);
      for (Fixture* f : {&changing, &dry, &wet}) f->restart(false);
      const auto actual = changing.render(block, block, input);
      const auto dryAudio = dry.render(block, block, input);
      const auto wetAudio = wet.render(block, block, input);
      Audio expected = dryAudio;
      for (size_t n = 0; n < expected.size(); ++n)
        for (int c = 0; c < 2; ++c)
          expected[n][size_t(c)] += 0.25f * (wetAudio[n][size_t(c)] - dryAudio[n][size_t(c)]);
      checkSame(actual, expected, "FX mix snaps after reset");
    }
  }
}

TEST(fx_smoothing_output_nonfinite_input_does_not_poison_audio_or_meters) {
  for (const char* type : {"io.out", "io.final"}) for (float clip : {0.f, 1.f}) {
    Fixture dirty(type, 48000.f), clean(type, 48000.f);
    if (!dirty.valid || !clean.valid) return;
    for (Fixture* f : {&dirty, &clean}) {
      unityOutput(*f);
      f->set("clip", clip);
      if (std::string(type) == "io.final") {
        f->set("comp", 1.f);
        f->set("thresh", -24.f);
        f->set("ratio", 8.f);  // Exercise detector state, not just ratio-1 passthrough.
        f->set("atk", 0.1f);
        f->set("rel", 20.f);
      }
    }
    const auto input = constant({0.375f, -0.125f});
    checkSame(dirty.render(4096, 32, input), clean.render(4096, 32, input), "finite warmup");
    const Signal poison = [](int n) -> Stereo {
      const float bad[] = {std::numeric_limits<float>::quiet_NaN(),
                           std::numeric_limits<float>::infinity(),
                           -std::numeric_limits<float>::infinity()};
      return n % 2 ? Stereo{bad[n % 3], -0.125f} : Stereo{0.375f, bad[n % 3]};
    };
    const Signal sanitized = [poison](int n) {
      Stereo x = poison(n);
      for (float& v : x) if (!std::isfinite(v)) v = 0.f;
      return x;
    };
    checkSame(dirty.render(32, 32, poison), clean.render(32, 32, sanitized), "nonfinite treated as zero before state");
    // Cross multiple meter publication windows without resetting the DSP. Check
    // each block so even the first contaminated meter window cannot be hidden.
    for (int b = 0; b < 160; ++b) {
      const auto recovered = dirty.render(32, 32, input);
      checkSame(recovered, clean.render(32, 32, input), "nonfinite recovery without reset");
      CHECK(std::fabs(recovered.back()[0]) > 0.001f);
      for (int i = 0; i < dirty.def->readouts; ++i) {
        const float value = dirty.dsp->readout(i), ref = clean.dsp->readout(i);
        CHECK_MSG(std::isfinite(value) && std::fabs(value - ref) <= kTolerance,
                  "%s clip %.0f meter %d after block %d: %g vs %g", type, clip, i, b, value, ref);
      }
      const int channels = std::string(type) == "io.final" ? dirty.def->dspInputCount() / 2 : 1;
      for (int i = 0; i < channels; ++i) {
        const auto a = dirty.dsp->mixerPeaks(i), ref = clean.dsp->mixerPeaks(i);
        CHECK_MSG(std::isfinite(a.left) && std::isfinite(a.right) &&
                  std::fabs(a.left - ref.left) <= kTolerance && std::fabs(a.right - ref.right) <= kTolerance,
                  "%s mixer meter %d after nonfinite input", type, i);
      }
    }
  }
}

TEST(fx_smoothing_mono_normal_matches_explicit_dual_mono) {
  for (const char* type : {"io.out", "io.final", "dyn.comp", "dyn.fbcomp", "fx.dark", "fx.room",
                           "fx.delay", "fx.tape", "fx.bbd", "fx.chorus", "fx.swarm", "fx.diffuse", "fx.grain"}) {
    Fixture mono(type, 48000.f), stereo(type, 48000.f);
    if (!mono.valid || !stereo.valid) return;
    mono.args.connected[mono.rightPort] = false;
    const Signal leftOnly = [](int n) -> Stereo {
      return {0.25f * float(std::sin(2.0 * kPi * 137.0 * n / 48000.0)), 0.f};
    };
    const Signal dualMono = [leftOnly](int n) { const float x = leftOnly(n)[0]; return Stereo{x, x}; };
    // Do not require L == R: chorus/tape/reverbs deliberately decorrelate stereo.
    for (int phase = 0; phase < 2; ++phase) {
      if (phase == 1) {
        for (Fixture* f : {&mono, &stereo}) {
          if (f->def->type == "io.out" || f->def->type == "io.final") f->set("vol", kHalfDb);
          else if (f->def->type == "dyn.comp" || f->def->type == "dyn.fbcomp") f->set("makeup", kFourDb);
          else f->set("mix", 0.9f);
        }
      }
      checkSame(mono.render(1024, 7, leftOnly), stereo.render(1024, 7, dualMono), type);
    }
  }
}

TEST(fx_smoothing_prepare_and_reset_snap_output_and_voice_controls) {
  for (const char* type : {"io.out", "io.final", "io.voice"}) {
    const bool voice = std::string(type) == "io.voice";
    Fixture f(type, 48000.f);
    if (!f.valid) return;
    if (voice) { f.set("spread", 0.f); f.set("pan", -1.f); f.set("level", 1.f); }
    else unityOutput(f);
    const Stereo input{0.5f, -0.25f};
    const Stereo expected = voice ? Stereo{0.5f, 0.f} : input;
    checkFlat(f.render(7, 7, constant(input)), expected, type);
    for (bool prepareAgain : {false, true}) {
      if (voice) f.set("level", 0.f);
      else f.set("vol", -60.f);
      f.restart(prepareAgain);
      checkFlat(f.render(7, 7, constant(input)), {0.f, 0.f}, "silent startup snap");
      if (voice) f.set("level", 1.f);
      else f.set("vol", 0.f);
      f.render(7, 7, constant(input));  // Interrupt an unfinished fade with a restart.
      f.restart(prepareAgain);
      checkFlat(f.render(7, 7, constant(input)), expected, "audible startup snap");
      if (!voice) {
        f.set("clip", 1.f);
        f.restart(prepareAgain);
        checkFlat(f.render(7, 7, constant(input)), {1.f / 3.f, -0.2f}, "clip startup snap");
        f.set("clip", 0.f);
        f.restart(prepareAgain);
      }
    }
  }
}

TEST(fx_smoothing_delay_and_tape_time_changes_start_continuously_and_settle_30ms) {
  for (const char* type : {"fx.delay", "fx.tape"}) {
    for (float sr : kRates) for (int block : kBlocks) {
      Fixture changing(type, sr), oldTime(type, sr), newTime(type, sr);
      if (!changing.valid || !oldTime.valid || !newTime.valid) return;
      for (Fixture* f : {&changing, &oldTime, &newTime}) {
        configureEffect(*f);
        f->set("mix", 1.f);
        f->set("ms", f == &newTime ? 400.f : 40.f);
      }
      const Signal sine = [sr](int n) -> Stereo {
        const float x = 0.4f * float(std::sin(2.0 * kPi * 37.0 * n / sr));
        return {x, -0.5f * x};
      };
      // Both old and new heads have real history; a jump to empty memory would
      // otherwise be an easy but unrepresentative continuity test.
      const int warmCount = int(double(sr) * 0.75);
      const auto warm = changing.render(warmCount, block, sine);
      oldTime.render(warmCount, block, sine);
      newTime.render(warmCount, block, sine);
      changing.set("ms", 400.f);
      const int glide = int(std::ceil(double(sr) * 0.030));
      const int count = glide + 2 * block + 2;
      const auto actual = changing.render(count, block, sine);
      const auto oldAudio = oldTime.render(count, block, sine);
      const auto newAudio = newTime.render(count, block, sine);
      CHECK_MSG(std::fabs(oldAudio[0][0] - newAudio[0][0]) > 0.15f,
                "%s sr %.0f needs distinct old/new read heads", type, sr);
      // Moving 360 ms in 30 ms can produce ~0.028/sample at 44.1 kHz on
      // this sine. Test the first sample, not an unrealistically tiny bound
      // on every derivative throughout the pitch glide.
      CHECK_MSG(std::fabs(actual[0][0] - oldAudio[0][0]) < 0.04f,
                "%s sr %.0f block %d first sample jumped: %g vs %g", type, sr, block, actual[0][0], oldAudio[0][0]);
      CHECK(std::fabs(actual[0][0] - warm.back()[0]) < 0.04f);
      // At halfway, the left read head should be near 220 ms, not already at
      // 400 ms (a 5 ms/block fade) or still at 40 ms (no automation).
      const int mid = glide / 2;
      const double time = double(warmCount + mid) / sr - 0.220;
      const float halfway = 0.4f * float(std::sin(2.0 * kPi * 37.0 * time));
      CHECK_MSG(std::fabs(actual[size_t(mid)][0] - halfway) < 0.04f,
                "%s sr %.0f block %d wrong 30ms midpoint: %g vs %g", type, sr, block, actual[size_t(mid)][0], halfway);
      for (size_t n = 0; n < actual.size(); ++n) {
        for (int c = 0; c < 2; ++c) {
          const float y = actual[n][size_t(c)];
          const bool ok = std::isfinite(y) && std::fabs(y) <= 0.401f &&
                          (n < size_t(glide + 1) || std::fabs(y - newAudio[n][size_t(c)]) < 1e-4f);
          CHECK_MSG(ok, "%s sr %.0f block %d sample %zu ch %d time glide failed: %g vs target %g",
                    type, sr, block, n, c, y, newAudio[n][size_t(c)]);
          if (!ok) break;
        }
      }
    }
  }
}
