// DSP verification for the desktop Moog ladder (src/core/moog_ladder_desktop.h):
// tanh approximation, half-band resampler specs and delay, small-signal response
// against the analog prototype, HP/BP mode mixing, self-oscillation, aliasing
// against the rpDSPx86 Legacy ladder, robustness, Newton cost and (opt-in) speed.
//
// Gains are measured on steady-state sines by correlating with sin/cos over a
// whole number of cycles, so they are immune to the filter's latency.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <numeric>
#include <set>
#include <string>
#include <vector>

#include "core/moog_ladder_desktop.h"
#include "rpdspx86/ladder.h"
#include "test_main.h"

namespace {

using alembic::dsp::DesktopMoogLadder;
using alembic::dsp::HalfbandDown;
using alembic::dsp::HalfbandFir;
using alembic::dsp::HalfbandUp;
using alembic::dsp::ladderTanh;
using alembic::dsp::NonlinearLadderCore;
using Mode = DesktopMoogLadder::Mode;
using Cx = std::complex<double>;

constexpr double kPi = 3.14159265358979323846;

struct MoogRng {
  uint64_t s = 0x9E3779B97F4A7C15ull;
  double uni() {  // [0, 1)
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return double((s * 0x2545F4914F6CDD1Dull) >> 11) * (1.0 / 9007199254740992.0);
  }
  double bi() { return 2.0 * uni() - 1.0; }  // [-1, 1)
};

// One printed line per test, assembled piecewise.
struct Line {
  std::string s;
  void add(const char* fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    s += b;
  }
  void flush() const { std::printf("%s\n", s.c_str()); }
};

double dB(double lin) { return 20.0 * std::log10(std::max(lin, 1e-30)); }

// Steady-state gain of `f` for a sine of `freqHz` (integer Hz) and amplitude
// `amp`: 0.6 s of warm-up, then >= 0.1 s correlated over whole cycles.
double sineGain(DesktopMoogLadder& f, double sr, int freqHz, double amp, float cutoffHz, float res) {
  const long long srI = std::llround(sr);
  const long long fI = freqHz;
  const long long g = std::gcd(fI, srI);
  const long long period = srI / g;  // samples in the smallest whole number of cycles
  const long long cycles = fI / g;
  const long long warm = srI * 6 / 10;
  const long long win = period * (srI / 10 / period + 1);
  double sc = 0, cc = 0;
  for (long long n = 0; n < warm + win; ++n) {
    const double ph = 2.0 * kPi * double(cycles * (n % period)) / double(period);
    const double s = std::sin(ph);
    const float y = f.process(float(amp * s), cutoffHz, res);
    if (n >= warm) {
      sc += y * s;
      cc += y * std::cos(ph);
    }
  }
  return 2.0 * std::hypot(sc, cc) / double(win) / amp;
}

// Fresh filter configured for a measurement.
void configure(DesktopMoogLadder& f, double sr, int os, Mode mode, float drive, float comp) {
  f.prepare(sr, os);
  f.setMode(mode);
  f.setDrive(drive);
  f.setCompensation(comp);
}

// Analog prototypes with x = f / fc. G is one 1-pole section.
Cx stage(double x) { return 1.0 / Cx(1.0, x); }
double refLp24(double x) { return std::abs(std::pow(stage(x), 4)); }
double refLp24Res(double x, double k) {
  const Cx g4 = std::pow(stage(x), 4);
  return std::abs(g4 / (1.0 + k * g4));
}
double refHp24(double x) { return std::abs(std::pow(1.0 - stage(x), 4)); }
double refHp12(double x) { return std::abs(std::pow(1.0 - stage(x), 2)); }
double refBp12(double x) { return std::abs(2.0 * stage(x) * (1.0 - stage(x))); }

}  // namespace

// 1. The rational tanh matches std::tanh and never steps backwards.
TEST(moog_tanh_accuracy) {
  double maxErr = 0, errX = 0, worstDrop = 0;
  int drops = 0;
  double prev = ladderTanh(-12.0);
  for (int i = 0; i <= 24000; ++i) {
    const double x = -12.0 + i * 1e-3;
    const double v = ladderTanh(x);
    const double e = std::fabs(v - std::tanh(x));
    if (e > maxErr) {
      maxErr = e;
      errX = x;
    }
    if (i > 0 && v < prev) {
      ++drops;
      worstDrop = std::max(worstDrop, prev - v);
    }
    prev = v;
  }
  std::printf("moog_tanh_accuracy: max|err|=%.3e at x=%.3f (<2e-6), non-monotone steps=%d (worst drop %.3e)\n", maxErr,
              errX, drops, worstDrop);
  CHECK_MSG(maxErr < 2e-6, "max err %.3e at x=%.3f", maxErr, errX);
  CHECK_MSG(drops == 0, "%d decreasing steps, worst %.3e", drops, worstDrop);
}

// 2. Half-band stages meet passband ripple and stopband attenuation.
TEST(moog_halfband_specs) {
  DesktopMoogLadder f;
  const double passHi[3] = {0.21, 0.105, 0.0725};
  const double stopLo[3] = {0.29, 0.395, 0.4275};
  const double stopLin = std::pow(10.0, -90.0 / 20.0);
  double dev[3], stop[3];
  Line line;
  line.add("moog_halfband_specs:");
  for (int s = 0; s < 3; ++s) {
    const HalfbandFir& fir = f.stageFir(s);
    dev[s] = 0;
    stop[s] = 0;
    for (int i = 0; i < 2000; ++i) {
      dev[s] = std::max(dev[s], std::fabs(fir.magnitudeAt(passHi[s] * i / 1999.0) - 1.0));
      stop[s] = std::max(stop[s], fir.magnitudeAt(stopLo[s] + (0.5 - stopLo[s]) * i / 1999.0));
    }
    line.add(" s%d(L=%d,taps=%d) pass|dev|=%.2e stop=%.1fdB;", s, fir.L(), fir.taps(), dev[s], dB(stop[s]));
  }
  line.add(" (req <1e-4, <-90dB)");
  line.flush();
  for (int s = 0; s < 3; ++s) {
    CHECK_MSG(dev[s] < 1e-4, "stage %d passband deviation %.3e", s, dev[s]);
    CHECK_MSG(stop[s] < stopLin, "stage %d stopband %.2f dB", s, dB(stop[s]));
  }
}

namespace {
struct RoundTrip {
  double maxErr;
  double delay;
};

// Up chain then down chain built directly from the filter's own stage FIRs.
RoundTrip roundTrip(const DesktopMoogLadder& ref, int stages, double freqHz) {
  HalfbandUp up[3];
  HalfbandDown down[3];
  double D = 0;  // base samples: each stage costs L_s / 2^s
  for (int s = 0; s < stages; ++s) {
    up[s].setup(&ref.stageFir(s));
    down[s].setup(&ref.stageFir(s));
    D += ref.stageFir(s).L() / double(1 << s);
  }
  const double w = 2.0 * kPi * freqHz / 48000.0;
  double maxErr = 0;
  for (int n = 0; n < 8000; ++n) {
    float buf[8], tmp[8];
    buf[0] = float(std::sin(w * n));
    int cnt = 1;
    for (int s = 0; s < stages; ++s) {
      for (int i = 0; i < cnt; ++i) up[s].process(buf[i], tmp[2 * i], tmp[2 * i + 1]);
      cnt *= 2;
      std::copy(tmp, tmp + cnt, buf);
    }
    for (int s = stages - 1; s >= 0; --s) {
      cnt /= 2;
      for (int i = 0; i < cnt; ++i) buf[i] = down[s].process(buf[2 * i], buf[2 * i + 1]);
    }
    if (n >= 2000) maxErr = std::max(maxErr, std::fabs(double(buf[0]) - std::sin(w * (n - D))));
  }
  return {maxErr, D};
}
}  // namespace

// 3. Up -> down is a pure delay of sum(L_s / 2^s) base samples with a flat passband.
TEST(moog_resampler_round_trip) {
  DesktopMoogLadder f;
  const double freqs[2] = {3000.0, 15000.0};
  RoundTrip r2[2], r4[2], r8[2];
  Line line;
  line.add("moog_resampler_round_trip:");
  for (int i = 0; i < 2; ++i) {
    r2[i] = roundTrip(f, 1, freqs[i]);
    r4[i] = roundTrip(f, 2, freqs[i]);
    r8[i] = roundTrip(f, 3, freqs[i]);
  }
  line.add(" 2x(D=%.2f) 3k=%.2e 15k=%.2e;", r2[0].delay, r2[0].maxErr, r2[1].maxErr);
  line.add(" 4x(D=%.2f) 3k=%.2e 15k=%.2e;", r4[0].delay, r4[0].maxErr, r4[1].maxErr);
  line.add(" 8x(D=%.2f, info) 3k=%.2e 15k=%.2e (req <1e-3)", r8[0].delay, r8[0].maxErr, r8[1].maxErr);
  line.flush();
  for (int i = 0; i < 2; ++i) {
    CHECK_MSG(r2[i].maxErr < 1e-3, "2x %.0f Hz max err %.3e (D=%.2f)", freqs[i], r2[i].maxErr, r2[i].delay);
    CHECK_MSG(r4[i].maxErr < 1e-3, "4x %.0f Hz max err %.3e (D=%.2f)", freqs[i], r4[i].maxErr, r4[i].delay);
  }
}

// 4. With resonance 0 / 0.5 the small-signal response is the analog 4-pole.
TEST(moog_small_signal_matches_analog) {
  const double fc = 1000.0, amp = 1e-3;
  const int fs[5] = {100, 500, 1000, 2000, 5000};
  double e0[5], e5[5], eOs2 = 0, eOs8 = 0;
  for (int i = 0; i < 5; ++i) {
    {
      DesktopMoogLadder f;
      configure(f, 48000.0, 4, Mode::LP24, 1.f, 0.f);
      e0[i] = dB(sineGain(f, 48000.0, fs[i], amp, float(fc), 0.f)) - dB(refLp24(fs[i] / fc));
    }
    {
      DesktopMoogLadder f;
      configure(f, 48000.0, 4, Mode::LP24, 1.f, 0.f);
      e5[i] = dB(sineGain(f, 48000.0, fs[i], amp, float(fc), 0.5f)) - dB(refLp24Res(fs[i] / fc, 2.0));
    }
  }
  {
    DesktopMoogLadder f;
    configure(f, 48000.0, 2, Mode::LP24, 1.f, 0.f);
    eOs2 = dB(sineGain(f, 48000.0, 1000, amp, float(fc), 0.f)) - dB(refLp24(1.0));
  }
  {
    DesktopMoogLadder f;
    configure(f, 48000.0, 8, Mode::LP24, 1.f, 0.f);
    eOs8 = dB(sineGain(f, 48000.0, 1000, amp, float(fc), 0.f)) - dB(refLp24(1.0));
  }
  Line line;
  line.add("moog_small_signal (err dB vs analog) res0:");
  for (int i = 0; i < 5; ++i) line.add(" %d:%+.3f", fs[i], e0[i]);
  line.add(" | res0.5:");
  for (int i = 0; i < 5; ++i) line.add(" %d:%+.3f", fs[i], e5[i]);
  line.add(" | 1k os2:%+.3f os8:%+.3f (req 0.2/0.3/0.2)", eOs2, eOs8);
  line.flush();
  for (int i = 0; i < 5; ++i) {
    CHECK_MSG(std::fabs(e0[i]) < 0.2, "res0 f=%d err %+.3f dB", fs[i], e0[i]);
    CHECK_MSG(std::fabs(e5[i]) < 0.3, "res0.5 f=%d err %+.3f dB", fs[i], e5[i]);
  }
  CHECK_MSG(std::fabs(eOs2) < 0.2, "os2 f=1000 err %+.3f dB", eOs2);
  CHECK_MSG(std::fabs(eOs8) < 0.2, "os8 f=1000 err %+.3f dB", eOs8);
}

// 5. HP and BP modes: the stage mix cancels where the analog response says it should.
TEST(moog_hp_bp_modes) {
  const double fc = 1000.0, amp = 1e-3;
  double hp24Lo, hp24Err, hp12Lo, hp12Err, bp12Err;
  {
    DesktopMoogLadder f;
    configure(f, 48000.0, 4, Mode::HP24, 1.f, 0.f);
    hp24Lo = dB(sineGain(f, 48000.0, 50, amp, float(fc), 0.f));
    DesktopMoogLadder g;
    configure(g, 48000.0, 4, Mode::HP24, 1.f, 0.f);
    hp24Err = dB(sineGain(g, 48000.0, 10000, amp, float(fc), 0.f)) - dB(refHp24(10.0));
  }
  {
    DesktopMoogLadder f;
    configure(f, 48000.0, 4, Mode::HP12, 1.f, 0.f);
    hp12Lo = dB(sineGain(f, 48000.0, 50, amp, float(fc), 0.f));
    DesktopMoogLadder g;
    configure(g, 48000.0, 4, Mode::HP12, 1.f, 0.f);
    hp12Err = dB(sineGain(g, 48000.0, 10000, amp, float(fc), 0.f)) - dB(refHp12(10.0));
  }
  {
    DesktopMoogLadder f;
    configure(f, 48000.0, 4, Mode::BP12, 1.f, 0.f);
    bp12Err = dB(sineGain(f, 48000.0, 1000, amp, float(fc), 0.f)) - dB(refBp12(1.0));
  }
  std::printf(
      "moog_hp_bp_modes: HP24 50Hz=%.1fdB (<-80) 10k err=%+.3fdB (<0.5); HP12 50Hz=%.1fdB (<-40) 10k err=%+.3fdB "
      "(<0.5); BP12 1k err=%+.3fdB (<0.3)\n",
      hp24Lo, hp24Err, hp12Lo, hp12Err, bp12Err);
  CHECK_MSG(hp24Lo < -80.0, "HP24 @50Hz %.2f dB", hp24Lo);
  CHECK_MSG(std::fabs(hp24Err) < 0.5, "HP24 @10k err %+.3f dB", hp24Err);
  CHECK_MSG(hp12Lo < -40.0, "HP12 @50Hz %.2f dB", hp12Lo);
  CHECK_MSG(std::fabs(hp12Err) < 0.5, "HP12 @10k err %+.3f dB", hp12Err);
  CHECK_MSG(std::fabs(bp12Err) < 0.3, "BP12 @1k err %+.3f dB", bp12Err);
}

namespace {
struct OscStats {
  double rms, peak, freq;
  int crossings;
};

// Kick with a 1-sample impulse, run 1 s of silence, then analyse 0.25 s.
OscStats runSelfOsc(double fcHz, float res) {
  DesktopMoogLadder f;
  configure(f, 48000.0, 4, Mode::LP24, 1.f, 0.f);
  const int settle = 48000, win = 12000;
  for (int n = 0; n < settle; ++n) f.process(n == 0 ? 0.1f : 0.f, float(fcHz), res);
  std::vector<float> y(static_cast<size_t>(win));
  for (int n = 0; n < win; ++n) y[size_t(n)] = f.process(0.f, float(fcHz), res);
  OscStats st{0, 0, 0, 0};
  double sum2 = 0, tFirst = 0, tLast = 0;
  for (int n = 0; n < win; ++n) {
    sum2 += double(y[size_t(n)]) * y[size_t(n)];
    st.peak = std::max(st.peak, double(std::fabs(y[size_t(n)])));
    if (n > 0 && y[size_t(n) - 1] < 0.f && y[size_t(n)] >= 0.f) {  // rising zero crossing, interpolated
      const double t = (n - 1) + double(-y[size_t(n) - 1]) / (double(y[size_t(n)]) - double(y[size_t(n) - 1]));
      if (st.crossings == 0) tFirst = t;
      tLast = t;
      ++st.crossings;
    }
  }
  st.rms = std::sqrt(sum2 / win);
  st.freq = st.crossings > 1 ? (st.crossings - 1) * 48000.0 / (tLast - tFirst) : 0.0;
  return st;
}
}  // namespace

// 6. Above res 1 it rings at the cutoff with a bounded amplitude; below it, it dies.
// Pitch is judged near threshold (res 1.01): a large tanh-per-stage oscillation
// legitimately sags in pitch, so res 1.05 gets a looser band.
TEST(moog_self_oscillation) {
  const double fcs[3] = {1000.0, 4000.0, 10000.0};
  const double tolNear[3] = {0.005, 0.005, 0.01};
  OscStats near[3], hot[3];
  Line line;
  line.add("moog_self_oscillation res1.01:");
  for (int i = 0; i < 3; ++i) {
    near[i] = runSelfOsc(fcs[i], 1.01f);
    line.add(" fc%.0f rms=%.3f pk=%.3f f=%.1f(%+.2f%%);", fcs[i], near[i].rms, near[i].peak, near[i].freq,
             100.0 * (near[i].freq - fcs[i]) / fcs[i]);
  }
  line.add(" | res1.05:");
  for (int i = 0; i < 3; ++i) {
    hot[i] = runSelfOsc(fcs[i], 1.05f);
    line.add(" fc%.0f rms=%.3f pk=%.3f f=%.1f(%+.2f%%);", fcs[i], hot[i].rms, hot[i].peak, hot[i].freq,
             100.0 * (hot[i].freq - fcs[i]) / fcs[i]);
  }
  const OscStats dec = runSelfOsc(1000.0, 0.95f);
  line.add(" | res0.95 fc1000 rms=%.3e (<1e-4)", dec.rms);
  line.flush();
  for (int i = 0; i < 3; ++i) {
    CHECK_MSG(near[i].rms > 0.01, "res1.01 fc %.0f rms %.4f", fcs[i], near[i].rms);
    CHECK_MSG(near[i].peak < 5.0, "res1.01 fc %.0f peak %.3f", fcs[i], near[i].peak);
    CHECK_MSG(near[i].crossings > 1 && std::fabs(near[i].freq - fcs[i]) < tolNear[i] * fcs[i],
              "res1.01 fc %.0f measured %.2f Hz (%d crossings)", fcs[i], near[i].freq, near[i].crossings);
    CHECK_MSG(hot[i].rms > 0.05, "res1.05 fc %.0f rms %.4f", fcs[i], hot[i].rms);
    CHECK_MSG(hot[i].peak < 5.0, "res1.05 fc %.0f peak %.3f", fcs[i], hot[i].peak);
    CHECK_MSG(hot[i].crossings > 1 && std::fabs(hot[i].freq - fcs[i]) < 0.025 * fcs[i],
              "res1.05 fc %.0f measured %.2f Hz (%d crossings)", fcs[i], hot[i].freq, hot[i].crossings);
  }
  CHECK_MSG(dec.rms < 1e-4, "res 0.95 still rings: rms %.3e", dec.rms);
}

namespace {
// |X(bin)|^2 of a 48000-sample block at an integer-Hz bin (sr = N, so exact).
double goertzelPower(const std::vector<float>& x, int bin) {
  const double w = 2.0 * kPi * bin / double(x.size());
  const double coeff = 2.0 * std::cos(w);
  double s1 = 0, s2 = 0;
  for (float v : x) {
    const double s0 = v + coeff * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  return s1 * s1 + s2 * s2 - coeff * s1 * s2;
}

constexpr int kAliasF0 = 4999;
constexpr int kAliasBandHz = 20160;  // 0.42 * 48000: stage 0 passband edge

std::vector<float> aliasInput() {
  std::vector<float> x(96000);
  for (size_t n = 0; n < x.size(); ++n)
    x[n] = float(0.5 * std::sin(2.0 * kPi * double((static_cast<long long>(kAliasF0) * static_cast<long long>(n)) % 48000) / 48000.0));
  return x;
}

// Alias power relative to the fundamental over the last 48000 samples (dBc).
// With ALEMBIC_MOOG_VERBOSE set, also lists the strongest alias bins.
double aliasDbc(const std::vector<float>& y, const char* tag, double* belowDbc = nullptr) {
  const double pf = goertzelPower(y, kAliasF0);
  std::vector<int> trueHarm;
  for (int k = 1; k * kAliasF0 <= 24000; ++k) trueHarm.push_back(k * kAliasF0);
  std::map<int, int> bins;  // folded bin -> first harmonic number that lands there
  for (int k = 1; k <= 40; ++k) {
    const long long f = (long long)k * kAliasF0;
    if (f <= 24000) continue;
    long long m = f % 48000;
    if (m > 24000) m = 48000 - m;
    bool skip = m <= 2;
    for (int h : trueHarm)
      if (std::llabs(m - h) <= 2) skip = true;
    if (!skip) bins.emplace(int(m), k);
  }
  double sum = 0, sumBelow = 0;  // sumBelow: folds under 0.42 fs, the band the half-bands protect
  std::vector<std::pair<double, std::pair<int, int>>> parts;
  for (const auto& b : bins) {
    const double p = goertzelPower(y, b.first);
    sum += p;
    if (b.first < kAliasBandHz) sumBelow += p;
    parts.push_back({p, {b.first, b.second}});
  }
  if (std::getenv("ALEMBIC_MOOG_VERBOSE")) {
    std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::printf("  alias[%s] strongest bins:", tag);
    for (size_t i = 0; i < parts.size() && i < 6; ++i)
      std::printf(" %dHz(k=%d)=%.1f", parts[i].second.first, parts[i].second.second, 10.0 * std::log10(parts[i].first / pf));
    std::putchar('\n');
  }
  if (belowDbc) *belowDbc = 10.0 * std::log10(std::max(sumBelow, 1e-300) / pf);
  return 10.0 * std::log10(std::max(sum, 1e-300) / pf);
}

double desktopAlias(int os, double* belowDbc = nullptr) {
  const std::vector<float> x = aliasInput();
  DesktopMoogLadder f;
  configure(f, 48000.0, os, Mode::LP24, 4.f, 0.5f);
  std::vector<float> y(48000);
  for (size_t n = 0; n < x.size(); ++n) {
    const float o = f.process(x[n], 12000.f, 0.5f);
    if (n >= 48000) y[n - 48000] = o;
  }
  char tag[16];
  std::snprintf(tag, sizeof tag, "os%d", os);
  return aliasDbc(y, tag, belowDbc);
}

double legacyAlias(double* belowDbc = nullptr) {
  const std::vector<float> x = aliasInput();
  rpdspx86::LadderFilter f;
  f.prepare(48000.f);
  f.reset();
  f.setMode(rpdspx86::LadderFilter::Mode::LP24);
  f.setFreq(12000.f);
  f.setRes(0.5f);
  f.setInputDrive(4.f);
  f.setPassbandGain(0.25f);
  std::vector<float> y(48000);
  for (size_t n = 0; n < x.size(); ++n) {
    const float o = f.process(x[n]);
    if (n >= 48000) y[n - 48000] = o;
  }
  return aliasDbc(y, "legacy", belowDbc);
}
}  // namespace

// 7. A hard-driven filter aliases much less than the Legacy ladder. The half-band
// resamplers deliberately let the 0.42-0.5 fs transition band alias, so the
// CHECKed metric is the alias power of folds landing below 0.42 fs (20160 Hz).
TEST(moog_aliasing_vs_legacy) {
  double legacy, os4, os2, os8;  // folds below 20160 Hz
  const double legacyAll = legacyAlias(&legacy);
  const double os4All = desktopAlias(4, &os4);
  const double os2All = desktopAlias(2, &os2);
  const double os8All = desktopAlias(8, &os8);
  std::printf(
      "moog_aliasing_vs_legacy: folds<20160Hz dBc: desktop os4=%.1f (<-60) legacy=%.1f margin=%.1f dB (>=15); info "
      "os2=%.1f os8=%.1f; info all folds: os4=%.1f legacy=%.1f os2=%.1f os8=%.1f\n",
      os4, legacy, legacy - os4, os2, os8, os4All, legacyAll, os2All, os8All);
  CHECK_MSG(os4 <= legacy - 15.0, "desktop %.1f dBc vs legacy %.1f dBc (margin %.1f dB)", os4, legacy, legacy - os4);
  CHECK_MSG(os4 < -60.0, "desktop alias %.1f dBc", os4);
}

namespace {
struct StressStats {
  double maxAbs = 0, modeMax[6] = {0, 0, 0, 0, 0, 0};
  double atDrive = 0, atRes = 0, atCut = 0;
  int maxIter = 0, combos = 0;
  long long nonFinite = 0, tooLoud = 0, tooManyIter = 0;
  char firstNaN[160] = "", firstLoud[160] = "", firstIter[160] = "";
};

// Noise in [-2, 2] through every mode / oversampling / rate. Drive changes every
// 64 samples; the cutoff and resonance change every sample, or (perSample ==
// false) only every 64 samples, to separate parameter-modulation effects.
StressStats stressPass(bool perSample) {
  const Mode modes[6] = {Mode::LP24, Mode::LP12, Mode::BP24, Mode::BP12, Mode::HP24, Mode::HP12};
  const int oss[3] = {2, 4, 8};
  const double srs[2] = {44100.0, 96000.0};
  StressStats st;
  MoogRng rng;
  DesktopMoogLadder f;
  auto describe = [](char (&dst)[160], int mode, int os, double sr, int n, float out, float cut, float res, float drive,
                     int it) {
    std::snprintf(dst, sizeof dst, "mode=%d os=%d sr=%.0f n=%d out=%g cut=%.1f res=%.3f drive=%.2f iters=%d", mode, os,
                  sr, n, double(out), double(cut), double(res), double(drive), it);
  };
  for (int mi = 0; mi < 6; ++mi)
    for (int os : oss)
      for (double sr : srs) {
        configure(f, sr, os, modes[mi], 1.f, 0.5f);
        const int N = int(0.5 * sr);
        float drive = 1.f, cut = 1000.f, res = 0.f;
        for (int n = 0; n < N; ++n) {
          if (n % 64 == 0) {
            drive = float(0.1 + 7.9 * rng.uni());
            f.setDrive(drive);
          }
          if (perSample || n % 64 == 0) {
            cut = float(rng.uni() < 0.5 ? 5.0 * std::pow(6000.0, rng.uni()) : 5.0 + 29995.0 * rng.uni());
            res = float(1.2 * rng.uni());
          }
          const float out = f.process(float(2.0 * rng.bi()), cut, res);
          const int it = f.core().lastIterations();
          st.maxIter = std::max(st.maxIter, it);
          if (!std::isfinite(out)) {
            if (!st.nonFinite++) describe(st.firstNaN, mi, os, sr, n, out, cut, res, drive, it);
          } else {
            const double a = std::fabs(double(out));
            st.modeMax[mi] = std::max(st.modeMax[mi], a);
            if (a > st.maxAbs) {
              st.maxAbs = a;
              st.atDrive = drive;
              st.atRes = res;
              st.atCut = cut;
            }
            if (a >= 50.0 && !st.tooLoud++) describe(st.firstLoud, mi, os, sr, n, out, cut, res, drive, it);
          }
          if (it > NonlinearLadderCore::kMaxIterations && !st.tooManyIter++)
            describe(st.firstIter, mi, os, sr, n, out, cut, res, drive, it);
        }
        ++st.combos;
      }
  return st;
}
}  // namespace

// 8. Every mode/oversampling/rate survives abusive random control and input.
TEST(moog_stress_finite) {
  const char* modeNames[6] = {"LP24", "LP12", "BP24", "BP12", "HP24", "HP12"};
  const StressStats st = stressPass(true);
  const StressStats blk = stressPass(false);  // info only: cutoff/res held for 64 samples
  Line line;
  line.add("moog_stress_finite: %d combos, non-finite=%lld, max iterations=%d (<=%d), max|out|=%.1f (<50) at",
           st.combos, st.nonFinite, st.maxIter, NonlinearLadderCore::kMaxIterations, st.maxAbs);
  line.add(" drive=%.2f res=%.2f cut=%.0f; per mode:", st.atDrive, st.atRes, st.atCut);
  for (int i = 0; i < 6; ++i) line.add(" %s=%.1f", modeNames[i], st.modeMax[i]);
  line.add("; samples>=50: %lld; info 64-sample-held cut/res: max|out|=%.1f (HP24=%.1f HP12=%.1f) samples>=50: %lld",
           st.tooLoud, blk.maxAbs, blk.modeMax[4], blk.modeMax[5], blk.tooLoud);
  line.flush();
  CHECK_MSG(st.nonFinite == 0, "%lld non-finite outputs, first: %s", st.nonFinite, st.firstNaN);
  CHECK_MSG(st.tooLoud == 0, "%lld outputs with |out|>=50, max %.3f, first: %s", st.tooLoud, st.maxAbs, st.firstLoud);
  CHECK_MSG(st.tooManyIter == 0, "%lld samples over the iteration cap, max %d, first: %s", st.tooManyIter, st.maxIter,
            st.firstIter);
}

// 9. The implicit solve converges in a few Newton steps on hard-driven audio.
TEST(moog_newton_converges_fast) {
  DesktopMoogLadder f;
  configure(f, 48000.0, 4, Mode::LP24, 2.f, 0.5f);
  double sum = 0;
  int maxIt = 0;
  const int N = 48000;
  for (int n = 0; n < N; ++n) {
    const double ph = double((110LL * n) % 48000) / 48000.0;
    f.process(float(0.8 * (2.0 * ph - 1.0)), 2000.f, 0.7f);
    const int it = f.core().lastIterations();
    sum += it;
    maxIt = std::max(maxIt, it);
  }
  const double mean = sum / N;
  std::printf("moog_newton_converges_fast: mean iterations=%.3f (<4.0) max=%d (cap %d)\n", mean, maxIt,
              NonlinearLadderCore::kMaxIterations);
  CHECK_MSG(mean < 4.0, "mean iterations %.3f", mean);
}

// 10. Speed, only with ALEMBIC_BENCH set; prints, never fails.
TEST(moog_bench) {
  if (!std::getenv("ALEMBIC_BENCH")) return;
  const int N = 96000;
  std::vector<float> in(static_cast<size_t>(N));
  for (int n = 0; n < N; ++n) in[size_t(n)] = float(0.8 * (2.0 * double((110LL * n) % 48000) / 48000.0 - 1.0));
  volatile float sink = 0;
  auto timeIt = [&](auto&& pass) {
    sink = pass();  // warm-up
    const auto t0 = std::chrono::steady_clock::now();
    sink = pass();
    const auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::nano>(t1 - t0).count() / N;
  };
  double ns[3];
  const int oss[3] = {2, 4, 8};
  for (int i = 0; i < 3; ++i) {
    DesktopMoogLadder f;
    configure(f, 48000.0, oss[i], Mode::LP24, 2.f, 0.5f);
    ns[i] = timeIt([&] {
      float acc = 0;
      for (int n = 0; n < N; ++n) acc += f.process(in[size_t(n)], 2000.f, 0.7f);
      return acc;
    });
  }
  rpdspx86::LadderFilter lf;
  lf.prepare(48000.f);
  lf.reset();
  lf.setFreq(2000.f);
  lf.setRes(0.7f);
  lf.setInputDrive(2.f);
  lf.setPassbandGain(0.25f);
  const double nsLegacy = timeIt([&] {
    float acc = 0;
    for (int n = 0; n < N; ++n) acc += lf.process(in[size_t(n)]);
    return acc;
  });
  const double toPct = 48000.0 / 1e9 * 100.0;  // ns per sample -> % of one core at 48 kHz
  std::printf("moog_bench ns/sample: desktop os2=%.1f os4=%.1f os8=%.1f legacy=%.1f (%% core @48k: %.2f %.2f %.2f %.2f)\n",
              ns[0], ns[1], ns[2], nsLegacy, ns[0] * toPct, ns[1] * toPct, ns[2] * toPct, nsLegacy * toPct);
}
