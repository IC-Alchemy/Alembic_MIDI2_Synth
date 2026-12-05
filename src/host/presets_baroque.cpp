// Dry electronic-orchestration voices inspired by Wendy Carlos's Baroque Moog recordings.

#include "host/preset_builder.h"

namespace alembic::presetdetail {
namespace {

enum class Wave { Sine, Triangle, Saw, Pulse, Formant, Noise };

struct Source {
  Wave wave = Wave::Sine;
  float level = 0.f;
  float oct = 0.f, semi = 0.f;
  float shape = 0.5f;  // Pulse width, formant in Hz, or noise cutoff in Hz.
};

constexpr Source sine(float level, float oct = 0.f, float semi = 0.f) { return {Wave::Sine, level, oct, semi}; }
constexpr Source tri(float level, float oct = 0.f) { return {Wave::Triangle, level, oct}; }
constexpr Source saw(float level, float oct = 0.f) { return {Wave::Saw, level, oct}; }
constexpr Source pulse(float level, float width, float oct = 0.f) { return {Wave::Pulse, level, oct, 0.f, width}; }
constexpr Source formant(float level, float hz) { return {Wave::Formant, level, 0.f, 0.f, hz}; }
constexpr Source noise(float level, float hz) { return {Wave::Noise, level, 0.f, 0.f, hz}; }

struct BaroqueVoice {
  const char* name;
  Source sources[3];
  float cutoff, resonance, sweep;
  float attack, decay, sustain, release;
};

void addSource(B& b, const char* id, const Source& s, const char* input) {
  switch (s.wave) {
    case Wave::Sine:
    case Wave::Triangle:
      b.m(id, "osc.basic", {{"wave", s.wave == Wave::Sine ? 0.f : 1.f}, {"oct", s.oct}, {"semi", s.semi}});
      break;
    case Wave::Saw:
    case Wave::Pulse:
      b.m(id, "osc.bspline", {{"wave", s.wave == Wave::Saw ? 0.f : 1.f}, {"oct", s.oct}, {"pw", s.shape}});
      break;
    case Wave::Formant:
      b.m(id, "osc.formant", {{"formant", s.shape}, {"decay", 0.9977f}});
      break;
    case Wave::Noise:
      b.m(id, "osc.noise", {{"tone", s.shape}});
      break;
  }
  b.c((std::string(id) + (s.wave == Wave::Noise ? ".dark" : ".out")).c_str(), input);
}

Patch baroqueVoice(const BaroqueVoice& s) {
  B b(s.name, "Moog Baroque");
  b.poly(8)
      .m("note", "io.note")
      .m("mix", "util.mix", {{"a", s.sources[0].level}, {"b", s.sources[1].level}, {"c", s.sources[2].level}})
      .m("tone", "filt.moog", {{"cutoff", s.cutoff}, {"res", s.resonance}, {"cvAmt", s.sweep},
                              {"track", 0.55f}, {"drive", 1.1f}, {"comp", 0.5f}, {"quality", kMoogQuality}})
      .m("env", "env.adsr", {{"a", s.attack}, {"d", s.decay}, {"s", s.sustain}, {"r", s.release}, {"velAmt", 0.5f}})
      .m("amp", "util.vca")
      .m("voice", "io.voice", {{"level", 0.38f}, {"spread", 0.12f}})
      .c("mix.out", "tone.in")
      .c("tone.out", "amp.in")
      .c("env.env", "amp.cv")
      .c("amp.out", "voice.in")
      .r("note.press", "tone.cutoff", 0.06f)
      .knob(0, "Brightness", 0.5f, {{"tone.cutoff", 0.24f}});
  if (s.sweep > 0.f) b.c("env.env", "tone.cv");
  constexpr const char* ids[] = {"osc1", "osc2", "osc3"};
  constexpr const char* inputs[] = {"mix.a", "mix.b", "mix.c"};
  for (size_t i = 0; i < 3; ++i) {
    if (s.sources[i].level > 0.f) addSource(b, ids[i], s.sources[i], inputs[i]);
  }
  return b.out("voice", {}, -5.f).done();
}

}  // namespace

void addBaroquePresets(std::vector<Patch>& v) {
  // Each instrument uses fixed intervals. The envelope and ladder give the
  // voices their articulation, from continuo plucks to slow string swells.
  const BaroqueVoice specs[] = {
      // Continuo and woodwinds.
      {"Sine Continuo", {sine(0.68f, -1.f), tri(0.21f)}, 720, 0.08f, 0.5f, 0.005f, 0.38f, 0.61f, 0.11f},
      {"Wood Flute", {tri(0.60f), sine(0.19f, 1.f), noise(0.055f, 3150)},
       2350, 0.12f, 0.15f, 0.028f, 0.28f, 0.86f, 0.12f},
      {"Fipple Recorder", {sine(0.54f), pulse(0.21f, 0.46f), sine(0.13f, 1.f, 7.f)},
       3100, 0.20f, 0.f, 0.013f, 0.16f, 0.79f, 0.075f},
      {"Brandenburg Oboe", {pulse(0.62f, 0.19f), saw(0.20f), tri(0.14f, 1.f)},
       1620, 0.46f, 0.46f, 0.019f, 0.23f, 0.82f, 0.095f},
      {"Hollow Clarinet", {pulse(0.60f, 0.5f), sine(0.17f, 1.f, 7.f)},
       1250, 0.18f, 0.25f, 0.035f, 0.32f, 0.91f, 0.13f},
      {"Bassoon Reed", {pulse(0.51f, 0.28f, -1.f), saw(0.30f), sine(0.17f, -1.f)},
       680, 0.34f, 0.55f, 0.038f, 0.33f, 0.76f, 0.16f},

      // Brass, from tight fanfare attacks to the low, swelling voices.
      {"Sinfonia Trumpet", {saw(0.62f), pulse(0.28f, 0.31f, 1.f)},
       1220, 0.31f, 2.1f, 0.014f, 0.29f, 0.81f, 0.105f},
      {"Hunting Horn", {tri(0.49f), saw(0.34f), sine(0.16f, 1.f)},
       600, 0.20f, 1.4f, 0.086f, 0.44f, 0.85f, 0.19f},
      {"Sackbut", {saw(0.63f, -1.f), pulse(0.24f, 0.36f)},
       730, 0.29f, 1.6f, 0.053f, 0.36f, 0.75f, 0.16f},

      // Bowed and plucked strings.
      {"Brandenburg Violin", {saw(0.57f), saw(0.20f, 1.f), tri(0.19f)},
       2150, 0.25f, 0.55f, 0.047f, 0.38f, 0.84f, 0.15f},
      {"Bowed Viola", {saw(0.53f), pulse(0.23f, 0.40f), sine(0.16f, -1.f)},
       1190, 0.38f, 0.64f, 0.095f, 0.47f, 0.80f, 0.18f},
      {"Air Cello", {saw(0.56f, -1.f), tri(0.28f, -1.f), saw(0.18f)},
       760, 0.26f, 0.62f, 0.14f, 0.42f, 0.86f, 0.24f},
      {"Pizzicato Strings", {tri(0.59f), pulse(0.30f, 0.29f, -1.f)},
       920, 0.16f, 1.55f, 0.003f, 0.26f, 0.f, 0.14f},
      {"Two-Manual Harpsichord", {pulse(0.58f, 0.17f), pulse(0.28f, 0.27f, 1.f), saw(0.16f)},
       1700, 0.18f, 1.8f, 0.002f, 0.52f, 0.f, 0.10f},
      {"Lute Pluck", {tri(0.63f), sine(0.23f, 1.f), pulse(0.16f, 0.23f)},
       710, 0.13f, 1.1f, 0.004f, 0.46f, 0.f, 0.17f},
      {"Clavichord", {pulse(0.49f, 0.35f), tri(0.31f), sine(0.11f, 2.f)},
       1230, 0.21f, 1.2f, 0.004f, 0.33f, 0.19f, 0.08f},

      // Pipe stops and a chorale with two fixed vowel resonances.
      {"Gedackt Flute Stop", {sine(0.65f), sine(0.20f, 1.f, 7.f), tri(0.14f, -1.f)},
       2300, 0.1f, 0.f, 0.021f, 0.18f, 1.f, 0.075f},
      {"Principal Plenum", {tri(0.53f), sine(0.31f, 1.f), sine(0.21f, 1.f, 7.f)},
       4600, 0.11f, 0.f, 0.008f, 0.12f, 1.f, 0.065f},
      {"Chorale Reed Organ", {pulse(0.55f, 0.37f), pulse(0.21f, 0.46f, -1.f), tri(0.23f, 1.f)},
       1970, 0.23f, 0.f, 0.026f, 0.21f, 0.95f, 0.09f},
      {"Synthetic Chorale", {formant(0.53f, 510.f), formant(0.28f, 1440.f), tri(0.31f)},
       2500, 0.18f, 0.22f, 0.115f, 0.41f, 0.92f, 0.22f},

      // Pitched percussion with fixed partials and a falling brightness envelope.
      {"Timpani", {sine(0.69f, -1.f), sine(0.24f, 0.f, 7.f), noise(0.16f, 1150.f)},
       680, 0.24f, 0.95f, 0.003f, 0.46f, 0.f, 0.26f},
      {"Bell Positive", {sine(0.56f), sine(0.26f, 1.f, 7.f), sine(0.19f, 2.f, 4.f)},
       2180, 0.13f, 1.55f, 0.002f, 1.15f, 0.f, 0.68f},
  };
  for (const auto& s : specs) v.push_back(baroqueVoice(s));
}

}  // namespace alembic::presetdetail
