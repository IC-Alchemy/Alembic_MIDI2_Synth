#pragma once
// Desktop Moog ladder: a nonlinear, implicitly solved transistor-ladder model
// with properly filtered oversampling. Written for desktop CPU budgets; the
// rpDSPx86 LadderFilter (filt.ladder) stays as the Legacy model.
//
// Model (Huovilainen's nonlinear ladder, per-stage form):
//   dy_i/dt = wc * (tanh(y_{i-1}) - tanh(y_i)),   i = 1..4
//   y_0     = x * (1 + comp * k) - k * y_4           (feedback node)
// Each integrator is trapezoidal (topology-preserving transform) with the
// cutoff prewarped, and the four coupled nonlinear equations are solved every
// oversampled step with Newton-Raphson: no unit delay in the feedback path, so
// the small-signal resonance sits exactly on the cutoff and self-oscillation
// starts exactly at k = 4.
//
// Resampling: cascaded linear-phase half-band FIRs (Kaiser, ~100 dB stopband),
// 2x / 4x / 8x. Upsampling runs chronologically (the Legacy filter's linear
// crossfade runs from the current input back toward the previous one).
// Response modes are mixed from the stage outputs and the feedback node at the
// oversampled rate, before decimation, so the HP/BP cancellations line up.
//
// Controls are per sample (audio-rate filter FM works) and linearly
// interpolated across the substeps. They are delayed by the upsampler's group
// delay so they meet the audio they were computed with.
//
// Real-time safe: no allocation after construction; prepare()/setOversampling()
// only reset fixed-size state.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace alembic::dsp {

// tanh as a [13/6] rational, clamped where tanh rounds to +-1 in float. About
// 1e-7 absolute error: indistinguishable from std::tanh for audio, several
// times cheaper, and smooth enough for Newton's derivative (1 - t*t).
inline double ladderTanh(double x) {
  constexpr double kClamp = 7.90531110763549805;
  x = std::clamp(x, -kClamp, kClamp);
  const double x2 = x * x;
  double p = -2.76076847742355e-16;
  p = p * x2 + 2.00018790482477e-13;
  p = p * x2 - 8.60467152213735e-11;
  p = p * x2 + 5.12229709037114e-08;
  p = p * x2 + 1.48572235717979e-05;
  p = p * x2 + 6.37261928875436e-04;
  p = p * x2 + 4.89352455891786e-03;
  p *= x;
  double q = 1.19825839466702e-06;
  q = q * x2 + 1.18534705686654e-04;
  q = q * x2 + 2.26843463243900e-03;
  q = q * x2 + 4.89352518554385e-03;
  return p / q;
}

// Linear-phase half-band FIR with 2L+1 taps (L odd, so the end taps are
// nonzero). Only the L+1 side taps that aren't zero are stored, plus the 0.5
// centre tap implicitly. Coefficients are normalised so DC gain is exactly 1.
class HalfbandFir {
 public:
  static constexpr int kMaxL = 63;

  void design(int L, double kaiserBeta) {
    L_ = std::clamp(L | 1, 1, kMaxL);  // force odd
    double sum = 0;
    for (int j = 0; j <= L_; ++j) {
      const int n = 2 * j - L_;  // odd offset from the centre
      const double r = double(n) / double(L_ + 1);
      const double w = besselI0(kaiserBeta * std::sqrt(std::max(0.0, 1.0 - r * r))) / besselI0(kaiserBeta);
      const double ideal = std::sin(kPi * n / 2.0) / (kPi * n);
      h_[size_t(j)] = ideal * w;
      sum += h_[size_t(j)];
    }
    for (int j = 0; j <= L_; ++j) h_[size_t(j)] *= 0.5 / sum;
  }

  int L() const { return L_; }
  int taps() const { return L_ + 1; }
  double tap(int j) const { return h_[size_t(j)]; }

  // Magnitude response (linear) at f, given as a fraction of this stage's
  // (high) sample rate, 0..0.5. For tests and diagnostics.
  double magnitudeAt(double f) const {
    const double w = 2.0 * kPi * f;
    double re = 0.5, im = 0;  // centre tap at offset 0 (zero phase reference)
    for (int j = 0; j <= L_; ++j) {
      const int n = 2 * j - L_;
      re += h_[size_t(j)] * std::cos(w * n);
      im -= h_[size_t(j)] * std::sin(w * n);
    }
    return std::sqrt(re * re + im * im);
  }

 private:
  static constexpr double kPi = 3.14159265358979323846;
  static double besselI0(double x) {
    double sum = 1, term = 1;
    const double hx = x * 0.5;
    for (int k = 1; k < 200; ++k) {
      term *= (hx / k) * (hx / k);
      sum += term;
      if (term < 1e-21 * sum) break;
    }
    return sum;
  }
  int L_ = 1;
  std::array<double, kMaxL + 1> h_{};
};

inline constexpr int kHalfbandStages = 3;

inline const std::array<HalfbandFir, kHalfbandStages>& halfbandStageFirs() {
  static const auto firs = [] {
    std::array<HalfbandFir, kHalfbandStages> result;
    // Stage 0 carries the whole transition band; later stages clear their wide image gaps.
    constexpr double kBeta = 10.06;  // Kaiser beta for ~100 dB
    result[0].design(41, kBeta);
    result[1].design(11, kBeta);
    result[2].design(9, kBeta);
    return result;
  }();
  return firs;
}

// 2x interpolator, polyphase: the even phase is the side taps, the odd phase is
// the delayed input (the centre tap). Latency: L samples at the output rate.
class HalfbandUp {
 public:
  void setup(const HalfbandFir* fir) {
    fir_ = fir;
    reset();
  }
  void reset() {
    buf_.fill(0.f);
    pos_ = 0;
  }
  // One input sample in, two output samples (chronological) out.
  void process(float x, float& outEven, float& outOdd) {
    const int T = fir_->taps();
    pos_ = pos_ == 0 ? T - 1 : pos_ - 1;
    buf_[size_t(pos_)] = buf_[size_t(pos_ + T)] = x;
    const float* b = &buf_[size_t(pos_)];
    double acc = 0;
    for (int j = 0; j < T; ++j) acc += fir_->tap(j) * b[j];
    outEven = float(2.0 * acc);
    outOdd = b[(fir_->L() - 1) / 2];
  }

 private:
  const HalfbandFir* fir_ = nullptr;
  std::array<float, 2 * (HalfbandFir::kMaxL + 1)> buf_{};
  int pos_ = 0;
};

// 2x decimator, polyphase. Latency: L samples at the input rate.
class HalfbandDown {
 public:
  void setup(const HalfbandFir* fir) {
    fir_ = fir;
    reset();
  }
  void reset() {
    even_.fill(0.f);
    odd_.fill(0.f);
    pe_ = po_ = 0;
  }
  // Two input samples (chronological) in, one output sample out.
  float process(float xEven, float xOdd) {
    const int T = fir_->taps();
    pe_ = pe_ == 0 ? T - 1 : pe_ - 1;
    even_[size_t(pe_)] = even_[size_t(pe_ + T)] = xEven;
    const float* e = &even_[size_t(pe_)];
    double acc = 0;
    for (int j = 0; j < T; ++j) acc += fir_->tap(j) * e[j];
    // Centre tap: v[2m - L] = odd[m - (L+1)/2]; read before pushing odd[m].
    const int D = (fir_->L() + 1) / 2;
    const int OT = D + 1;
    po_ = po_ == 0 ? OT - 1 : po_ - 1;
    odd_[size_t(po_)] = odd_[size_t(po_ + OT)] = xOdd;
    acc += 0.5 * odd_[size_t(po_ + D)];
    return float(acc);
  }

 private:
  const HalfbandFir* fir_ = nullptr;
  std::array<float, 2 * (HalfbandFir::kMaxL + 1)> even_{};
  std::array<float, 2 * (HalfbandFir::kMaxL / 2 + 2)> odd_{};
  int pe_ = 0, po_ = 0;
};

// The nonlinear ladder at the oversampled rate. Double precision state: the
// Newton solve and the trapezoidal states benefit, the cost is negligible.
class NonlinearLadderCore {
 public:
  static constexpr int kMaxIterations = 8;

  void reset() {
    s_.fill(0.0);
    y_.fill(0.0);
    iterations_ = 0;
  }

  // One step. g = tan(pi * fc / fsOversampled), k = feedback (4 = onset of
  // self-oscillation), comp = passband compensation 0..1. Returns via y():
  // y(0) is the feedback node, y(1..4) the stage outputs.
  void tick(double x, double g, double k, double comp) {
    const double xc = x * (1.0 + comp * k);
    double y1 = y_[1], y2 = y_[2], y3 = y_[3], y4 = y_[4];
    const double s1 = s_[0], s2 = s_[1], s3 = s_[2], s4 = s_[3];
    int it = 0;
    for (; it < kMaxIterations; ++it) {
      const double y0 = xc - k * y4;
      const double t0 = ladderTanh(y0), t1 = ladderTanh(y1), t2 = ladderTanh(y2), t3 = ladderTanh(y3),
                   t4 = ladderTanh(y4);
      // Residuals F_i = y_i - s_i - g (tanh(y_{i-1}) - tanh(y_i)).
      const double F1 = y1 - s1 - g * (t0 - t1);
      const double F2 = y2 - s2 - g * (t1 - t2);
      const double F3 = y3 - s3 - g * (t2 - t3);
      const double F4 = y4 - s4 - g * (t3 - t4);
      // Jacobian: diagonal a_i, subdiagonal -b_i, corner c = dF1/dy4.
      const double d0 = 1 - t0 * t0, d1 = 1 - t1 * t1, d2 = 1 - t2 * t2, d3 = 1 - t3 * t3, d4 = 1 - t4 * t4;
      const double a1 = 1 + g * d1, a2 = 1 + g * d2, a3 = 1 + g * d3, a4 = 1 + g * d4;
      const double b2 = g * d1, b3 = g * d2, b4 = g * d3;
      const double c = g * k * d0;
      // Forward substitution with dy4 as the unknown: dy_i = p_i + q_i dy4.
      const double p1 = -F1 / a1, q1 = -c / a1;
      const double p2 = (-F2 + b2 * p1) / a2, q2 = b2 * q1 / a2;
      const double p3 = (-F3 + b3 * p2) / a3, q3 = b3 * q2 / a3;
      const double p4 = (-F4 + b4 * p3) / a4, q4 = b4 * q3 / a4;
      // q4 <= 0 always (c >= 0), so 1 - q4 >= 1: the solve never divides by 0.
      const double dy4 = std::clamp(p4 / (1.0 - q4), -kMaxStep, kMaxStep);
      const double dy1 = std::clamp(p1 + q1 * dy4, -kMaxStep, kMaxStep);
      const double dy2 = std::clamp(p2 + q2 * dy4, -kMaxStep, kMaxStep);
      const double dy3 = std::clamp(p3 + q3 * dy4, -kMaxStep, kMaxStep);
      y1 += dy1;
      y2 += dy2;
      y3 += dy3;
      y4 += dy4;
      const double err = std::max(std::max(std::fabs(dy1), std::fabs(dy2)), std::max(std::fabs(dy3), std::fabs(dy4)));
      if (err < kTolerance * (1.0 + std::fabs(y4))) {
        ++it;
        break;
      }
    }
    iterations_ = it;
    y_[0] = xc - k * y4;
    y_[1] = y1;
    y_[2] = y2;
    y_[3] = y3;
    y_[4] = y4;
    // Trapezoidal state update: s' = 2 y - s.
    s_[0] = zap(2 * y1 - s1);
    s_[1] = zap(2 * y2 - s2);
    s_[2] = zap(2 * y3 - s3);
    s_[3] = zap(2 * y4 - s4);
  }

  double y(int i) const { return y_[size_t(i)]; }
  int lastIterations() const { return iterations_; }

 private:
  static constexpr double kTolerance = 1e-9;
  static constexpr double kMaxStep = 4.0;  // damps Newton on huge input jumps
  static double zap(double v) { return std::fabs(v) < 1e-30 ? 0.0 : v; }
  std::array<double, 4> s_{};
  std::array<double, 5> y_{};
  int iterations_ = 0;
};

class DesktopMoogLadder {
 public:
  enum class Mode { LP24, LP12, BP24, BP12, HP24, HP12 };
  static constexpr int kMaxOversampling = 8;
  static constexpr int kMaxStages = kHalfbandStages;
  static constexpr float kMaxResonance = 1.2f;  // k = 4 * res; 1.0 self-oscillates

  DesktopMoogLadder() {
    for (int s = 0; s < kMaxStages; ++s) {
      up_[size_t(s)].setup(&stageFir(s));
      down_[size_t(s)].setup(&stageFir(s));
    }
    prepare(48000.0, 4);
  }

  void prepare(double sampleRate, int oversampling) {
    sampleRate_ = sampleRate > 1000.0 ? sampleRate : 48000.0;
    setOversampling(oversampling);
  }

  // 2, 4 or 8 (anything else rounds to the nearest of those). Resets state.
  void setOversampling(int factor) {
    stages_ = factor <= 2 ? 1 : factor <= 5 ? 2 : 3;
    factor_ = 1 << stages_;
    // Upsampler group delay in base samples: sum of L_s / 2^(s+1).
    double upDelay = 0;
    for (int s = 0; s < stages_; ++s) upDelay += stageFir(s).L() / double(2 << s);
    latency_ = 2.0 * upDelay;
    controlDelay_ = std::clamp(int(std::lround(upDelay)), 0, kControlRing - 1);
    reset();
  }

  void reset() {
    for (auto& u : up_) u.reset();
    for (auto& d : down_) d.reset();
    core_.reset();
    ctrlG_.fill(0.0);
    ctrlK_.fill(0.0);
    ctrlPos_ = 0;
    primed_ = false;
    gPrev_ = kPrev_ = 0;
  }

  void setMode(Mode m) { mode_ = m; }
  // Gain into the nonlinearity. Above 1 the output is divided by it again, so
  // drive adds saturation without a level jump; below 1 it is a plain input
  // attenuator (cleaner, quieter, self-oscillation keeps its own level).
  void setDrive(float d) { drive_ = std::clamp(d, 0.01f, 16.f); }
  // Passband (bass) compensation 0..1 for the low-pass modes: 1 restores the
  // DC gain that resonance takes away. Ignored by BP/HP, whose passbands
  // resonance doesn't reduce.
  void setCompensation(float c) { comp_ = std::clamp(c, 0.f, 1.f); }

  int oversampling() const { return factor_; }
  double latencySamples() const { return latency_; }
  double sampleRate() const { return sampleRate_; }
  const NonlinearLadderCore& core() const { return core_; }
  const HalfbandFir& stageFir(int s) const { return halfbandStageFirs()[size_t(s)]; }

  // One base-rate sample with its own cutoff (Hz) and resonance (0..1.2).
  float process(float in, float cutoffHz, float resonance) {
    // Controls for this sample, delayed to meet the upsampled audio.
    const double fc = std::clamp(double(cutoffHz), 5.0, 0.49 * sampleRate_);
    const double g = std::tan(kPi * fc / (sampleRate_ * factor_));
    const double k = 4.0 * std::clamp(double(resonance), 0.0, double(kMaxResonance));
    if (!primed_) {
      ctrlG_.fill(g);
      ctrlK_.fill(k);
      gPrev_ = g;
      kPrev_ = k;
      primed_ = true;
    }
    ctrlG_[size_t(ctrlPos_)] = g;
    ctrlK_[size_t(ctrlPos_)] = k;
    int rd = ctrlPos_ - controlDelay_;
    if (rd < 0) rd += kControlRing;
    const double gCur = ctrlG_[size_t(rd)], kCur = ctrlK_[size_t(rd)];
    ctrlPos_ = (ctrlPos_ + 1) % kControlRing;

    // Upsample.
    float buf[kMaxOversampling];
    float tmp[kMaxOversampling];
    buf[0] = in * drive_;
    int n = 1;
    for (int s = 0; s < stages_; ++s) {
      for (int i = 0; i < n; ++i) up_[size_t(s)].process(buf[i], tmp[2 * i], tmp[2 * i + 1]);
      n *= 2;
      std::copy(tmp, tmp + n, buf);
    }

    // Ladder at the oversampled rate, controls ramped across the substeps.
    const double invN = 1.0 / n;
    const double comp = (mode_ == Mode::LP24 || mode_ == Mode::LP12) ? comp_ : 0.0;
    for (int i = 0; i < n; ++i) {
      const double frac = (i + 1) * invN;
      const double gi = gPrev_ + (gCur - gPrev_) * frac;
      const double ki = kPrev_ + (kCur - kPrev_) * frac;
      core_.tick(buf[i], gi, ki, comp);
      buf[i] = float(mix());
    }
    gPrev_ = gCur;
    kPrev_ = kCur;

    // Decimate.
    for (int s = stages_ - 1; s >= 0; --s) {
      n /= 2;
      for (int i = 0; i < n; ++i) buf[i] = down_[size_t(s)].process(buf[2 * i], buf[2 * i + 1]);
    }
    return buf[0] / std::max(drive_, 1.f);
  }

 private:
  static constexpr double kPi = 3.14159265358979323846;
  static constexpr int kControlRing = 64;

  // Weighted stage mixing (Valimaki & Huovilainen 2006) on the feedback node
  // y0 and stage outputs y1..y4; with linear stages G each response is exact:
  // HP24 = (1-G)^4, BP24 = 4 G^2 (1-G)^2, HP12 = (1-G)^2, BP12 = 2 G (1-G).
  double mix() const {
    const NonlinearLadderCore& c = core_;
    switch (mode_) {
      case Mode::LP24: return c.y(4);
      case Mode::LP12: return c.y(2);
      case Mode::BP24: return 4.0 * (c.y(2) + c.y(4)) - 8.0 * c.y(3);
      case Mode::BP12: return 2.0 * (c.y(1) - c.y(2));
      case Mode::HP24: return c.y(0) - 4.0 * (c.y(1) + c.y(3)) + 6.0 * c.y(2) + c.y(4);
      case Mode::HP12: return c.y(0) - 2.0 * c.y(1) + c.y(2);
    }
    return 0.0;
  }

  std::array<HalfbandUp, kMaxStages> up_{};
  std::array<HalfbandDown, kMaxStages> down_{};
  NonlinearLadderCore core_;
  std::array<double, kControlRing> ctrlG_{}, ctrlK_{};
  int ctrlPos_ = 0;
  int controlDelay_ = 0;
  bool primed_ = false;
  double gPrev_ = 0, kPrev_ = 0;
  double sampleRate_ = 48000.0;
  int stages_ = 2;
  int factor_ = 4;
  double latency_ = 0;
  Mode mode_ = Mode::LP24;
  float drive_ = 1.f;
  float comp_ = 0.5f;
};

}  // namespace alembic::dsp
