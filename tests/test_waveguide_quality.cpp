#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "rpdspx86/waveguide.h"
#include "test_main.h"

namespace {
constexpr size_t kCapacity = 8192;
using Classic = rpdspx86::KarplusStrongVoice<kCapacity>;
using Extended = rpdspx86::ExtendedKarplusStrongVoice<kCapacity>;
using Plucked = rpdspx86::PluckedStringVoice<kCapacity>;
using Excitation = Extended::Excitation;
constexpr double kPi = 3.14159265358979323846;

const char* excitationName(Excitation excitation) {
  switch (excitation) {
    case Excitation::Noise: return "Noise";
    case Excitation::FilteredNoise: return "FilteredNoise";
    case Excitation::Pulse: return "Pulse";
    case Excitation::Impulse: return "Impulse";
  }
  return "unknown";
}

template <class Voice>
std::vector<float> render(Voice& voice, int count) {
  std::vector<float> samples(size_t(count), 0.f);
  for (float& sample : samples) sample = voice.process();
  return samples;
}

double rms(const std::vector<float>& samples, int begin, int end) {
  double energy = 0;
  for (int i = begin; i < end; ++i) energy += double(samples[size_t(i)]) * samples[size_t(i)];
  return std::sqrt(energy / double(end - begin));
}

float peak(const std::vector<float>& samples, int begin, int end) {
  float result = 0;
  for (int i = begin; i < end; ++i) {
    if (!std::isfinite(samples[size_t(i)])) return std::numeric_limits<float>::infinity();
    result = std::max(result, std::fabs(samples[size_t(i)]));
  }
  return result;
}

// Fixed-length, independently mean-centred windows avoid both DC bias and
// the shrinking-overlap bias of an unnormalised autocorrelation.
double correlation(const std::vector<float>& samples, int begin, int count, int lag) {
  double x = 0, y = 0, xx = 0, yy = 0, xy = 0;
  for (int i = 0; i < count; ++i) {
    const double a = samples[size_t(begin + i)];
    const double b = samples[size_t(begin + i + lag)];
    x += a;
    y += b;
    xx += a * a;
    yy += b * b;
    xy += a * b;
  }
  const double vx = xx - x * x / count;
  const double vy = yy - y * y / count;
  if (!(vx > 0 && vy > 0)) return -1;
  return (xy - x * y / count) / std::sqrt(vx * vy);
}

struct PitchEstimate {
  double hz = 0;
  double confidence = 0;
};

PitchEstimate estimatePitch(const std::vector<float>& samples, double sampleRate,
                            double expectedHz, int attackPeriods) {
  const double period = sampleRate / expectedHz;
  // Eight periods reduce sub-sample interpolation bias at high notes. The
  // narrow search excludes adjacent periods, but still allows +/- ~68 cents.
  constexpr int cycles = 8;
  const int first = int(std::floor(cycles * period * 0.96));
  const int last = int(std::ceil(cycles * period * 1.04));
  const int begin = int(std::ceil(attackPeriods * period));
  const int count = int(std::ceil(24 * period));
  if (first < 2 || begin + count + last >= int(samples.size())) return {};

  int best = first;
  double bestCorrelation = -1;
  std::vector<double> scores(size_t(last - first + 1), 0.0);
  for (int lag = first; lag <= last; ++lag) {
    const double score = correlation(samples, begin, count, lag);
    scores[size_t(lag - first)] = score;
    if (score > bestCorrelation) {
      best = lag;
      bestCorrelation = score;
    }
  }
  if (best == first || best == last || bestCorrelation < 0.9) return {};
  const double left = scores[size_t(best - first - 1)];
  const double right = scores[size_t(best - first + 1)];
  const double curvature = left - 2 * bestCorrelation + right;
  if (!(curvature < 0)) return {};
  const double offset = 0.5 * (left - right) / curvature;
  if (!std::isfinite(offset) || std::fabs(offset) > 1) return {};
  return {cycles * sampleRate / (best + offset), bestCorrelation};
}

template <class Voice>
void checkPitch(Voice& voice, const char* name, float sampleRate, float frequency,
                int attackPeriods) {
  voice.pluck(frequency, 0.8f);
  const double period = double(sampleRate) / frequency;
  const auto samples = render(voice, int(std::ceil((attackPeriods + 34) * period)));
  const int begin = int(std::ceil(attackPeriods * period));
  const double level = rms(samples, begin, int(samples.size()));
  CHECK_MSG(std::isfinite(level) && level > 1e-6, "%s sr %.0f Hz %.0f analysis RMS %.9g",
            name, sampleRate, frequency, level);
  const auto pitch = estimatePitch(samples, sampleRate, frequency, attackPeriods);
  CHECK_MSG(pitch.hz > 0, "%s sr %.0f Hz %.0f no reliable correlation peak",
            name, sampleRate, frequency);
  if (!(pitch.hz > 0)) return;
  const double cents = 1200 * std::log2(pitch.hz / frequency);
  CHECK_MSG(std::fabs(cents) < 3, "%s sr %.0f target %.0f measured %.6f cents %+.4f correlation %.6f",
            name, sampleRate, frequency, pitch.hz, cents, pitch.confidence);
}

template <class Voice>
void checkBounded(Voice& voice, const char* name, float sampleRate, float frequency, int corner) {
  voice.pluck(frequency, 1.f);
  // Includes several trips around the delay even at the capacity clamp.
  const int count = int(sampleRate * 0.25f) + int(2 * kCapacity);
  const auto samples = render(voice, count);
  const float maximum = peak(samples, 0, count);
  // This is a runaway/NaN guard, not a timbre-dependent gain specification.
  CHECK_MSG(std::isfinite(maximum) && maximum < 32.f,
            "%s sr %.0f Hz %.0f corner %d peak %.9g", name, sampleRate, frequency, corner, maximum);
}

template <class Voice>
void checkSilence(Voice& voice, const char* name, float sampleRate) {
  const int count = int(2 * kCapacity + sampleRate * 0.002f);
  CHECK_MSG(!voice.isActive(), "%s active after prepare at %.0f", name, sampleRate);
  auto samples = render(voice, count);
  CHECK_MSG(peak(samples, 0, count) == 0.f, "%s prepare silence at %.0f", name, sampleRate);

  voice.pluck(220.f, 0.8f);
  samples = render(voice, int(sampleRate * 0.03f));
  CHECK_MSG(peak(samples, 0, int(samples.size())) > 1e-5f, "%s reset precondition: audible note", name);
  // Reset during an active retrigger also needs to clear any fade history.
  voice.pluck(440.f, 0.8f);
  voice.process();
  voice.reset();
  CHECK_MSG(!voice.isActive(), "%s active after reset at %.0f", name, sampleRate);
  samples = render(voice, count);
  CHECK_MSG(peak(samples, 0, count) == 0.f, "%s reset leaked audio at %.0f", name, sampleRate);

  voice.pluck(110.f, 0.f);
  samples = render(voice, count);
  CHECK_MSG(peak(samples, 0, count) == 0.f, "%s zero-amplitude pluck at %.0f", name, sampleRate);
  // Do not require immediate deactivation: sustained silence detection may
  // deliberately keep a silent voice active until its quiet window expires.
}
}  // namespace

TEST(waveguide_quality_pitch_estimator_resolves_detuning) {
  for (float sr : {44100.f, 48000.f, 96000.f}) {
    for (float frequency : {220.f, 440.f, 1760.f}) {
      for (double detune : {-12.0, 0.0, 12.0}) {
        const double actual = frequency * std::pow(2.0, detune / 1200);
        std::vector<float> samples(size_t(std::ceil(98 * double(sr) / frequency)), 0.f);
        for (size_t i = 0; i < samples.size(); ++i) {
          const double phase = 2 * kPi * actual * double(i) / sr;
          samples[i] = float(0.13 + std::exp(-2 * double(i) / sr) *
                            (std::sin(phase + 0.37) + 0.25 * std::sin(2 * phase + 0.2)));
        }
        const auto pitch = estimatePitch(samples, sr, frequency, 64);
        CHECK_MSG(pitch.hz > 0, "estimator sr %.0f Hz %.0f detune %+.0f", sr, frequency, detune);
        if (pitch.hz > 0) {
          const double cents = 1200 * std::log2(pitch.hz / actual);
          CHECK_MSG(std::fabs(cents) < 0.5, "estimator sr %.0f Hz %.0f detune %+.0f error %+.6f",
                    sr, frequency, detune, cents);
        }
      }
    }
  }
}

TEST(waveguide_quality_classic_fractional_tuning) {
  for (float sr : {44100.f, 48000.f, 96000.f}) {
    for (float frequency : {220.f, 440.f, 1760.f}) {
      Classic voice;
      voice.prepare(sr);
      voice.setDecay(0.9999f);
      checkPitch(voice, "classic", sr, frequency, 64);
    }
  }
}

TEST(waveguide_quality_plucked_dark_and_stiff_phase_tuning) {
  for (float sr : {44100.f, 48000.f, 96000.f}) {
    for (float frequency : {440.f, 1760.f}) {
      Plucked voice;
      voice.prepare(sr);
      voice.setDecayTimeSeconds(10.f);
      voice.setDetuneCents(0.f);
      voice.setPickPosition(0.3f);
      voice.setPickHardness(0.8f);
      voice.setStiffness(1.f);
      // Dark at A4 exercises frequency-dependent lowpass phase. The high
      // note needs an open cutoff to remain audible after the attack.
      voice.setBrightness(frequency == 440.f ? 0.35f : 0.85f);
      checkPitch(voice, "plucked dark/stiff", sr, frequency, frequency == 440.f ? 32 : 64);
    }
  }
}

TEST(waveguide_quality_extended_sparse_excitation_survives_quiet_gaps) {
  for (float sr : {44100.f, 48000.f, 96000.f}) {
    for (float frequency : {27.5f, 55.f}) {
      for (Excitation excitation : {Excitation::Pulse, Excitation::Impulse}) {
        for (float brightness : {0.f, 1.f}) {
          Extended voice;
          voice.prepare(sr);
          voice.setDecay(0.999f);
          voice.setBrightness(brightness);
          voice.setExcitation(excitation);
          voice.setExcitationTone(0.f);  // The sparsest Pulse: one sample.
          voice.setPickPosition(0.25f);
          voice.setSympatheticLevel(0.f);
          voice.setBodyAmount(0.f);  // A body tail must not mask a dead string.
          voice.pluck(frequency, 0.8f);
          const double period = double(sr) / frequency;
          for (int cycle = 0; cycle < 5; ++cycle) {
            const int begin = int(std::ceil(cycle * period));
            const int end = int(std::ceil((cycle + 1) * period));
            const auto samples = render(voice, end - begin);
            const float maximum = peak(samples, 0, int(samples.size()));
            CHECK_MSG(std::isfinite(maximum) && maximum > 1e-4f,
                      "%s sr %.0f Hz %.1f brightness %.0f period %d peak %.9g",
                      excitationName(excitation), sr, frequency, brightness, cycle + 1, maximum);
            CHECK_MSG(voice.isActive(), "%s sr %.0f Hz %.1f brightness %.0f died by period %d",
                      excitationName(excitation), sr, frequency, brightness, cycle + 1);
          }
        }
      }
    }
  }
}

TEST(waveguide_quality_finite_bounded_at_parameter_extremes) {
  for (float sr : {44100.f, 48000.f, 96000.f}) {
    for (float frequency : {1.f, 55.f, 1760.f, sr * 0.49f}) {
      for (int corner : {0, 1}) {
        Classic classic;
        classic.prepare(sr);
        classic.setDecay(corner ? 0.9999f : 0.f);
        checkBounded(classic, "classic", sr, frequency, corner);

        Plucked plucked;
        plucked.prepare(sr);
        plucked.setDecayTimeSeconds(corner ? 10.f : 0.05f);
        plucked.setBrightness(float(corner));
        plucked.setStiffness(float(1 - corner));
        plucked.setPickHardness(float(corner));
        plucked.setPickPosition(corner ? 0.5f : 0.02f);
        plucked.setDetuneCents(corner ? 30.f : 0.f);
        checkBounded(plucked, "plucked", sr, frequency, corner);

        for (Excitation excitation : {Excitation::Noise, Excitation::FilteredNoise,
                                      Excitation::Pulse, Excitation::Impulse}) {
          Extended extended;
          extended.prepare(sr);
          extended.setDecay(corner ? 0.9999f : 0.f);
          extended.setBrightness(float(corner));
          extended.setExcitation(excitation);
          extended.setExcitationTone(float(corner));
          extended.setPickPosition(corner ? 0.5f : 0.02f);
          extended.setSympatheticDetune(float(corner));
          extended.setSympatheticLevel(1.f);
          extended.setBodyFrequency(corner ? 500.f : 50.f);
          extended.setBodyAmount(1.f);
          checkBounded(extended, excitationName(excitation), sr, frequency, corner);
        }
      }
    }
  }
}

TEST(waveguide_quality_reset_and_zero_amplitude_are_silent) {
  for (float sr : {44100.f, 48000.f, 96000.f}) {
    Classic classic;
    classic.prepare(sr);
    checkSilence(classic, "classic", sr);

    Plucked plucked;
    plucked.prepare(sr);
    plucked.setStiffness(1.f);
    plucked.setDetuneCents(30.f);
    checkSilence(plucked, "plucked", sr);

    for (Excitation excitation : {Excitation::Noise, Excitation::FilteredNoise,
                                  Excitation::Pulse, Excitation::Impulse}) {
      Extended extended;
      extended.prepare(sr);
      extended.setExcitation(excitation);
      extended.setSympatheticLevel(1.f);
      extended.setSympatheticDetune(1.f);
      extended.setBodyAmount(1.f);
      checkSilence(extended, excitationName(excitation), sr);
    }
  }
}
