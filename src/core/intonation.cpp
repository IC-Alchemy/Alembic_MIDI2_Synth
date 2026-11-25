#include "core/intonation.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "third_party/pico2seq/tuning/Tuning.h"
#include "third_party/pico2seq/tuning/TuningScales.h"

namespace alembic::intonation {

namespace {

// The Launchpad firmware's scale table (src/scales/scales.c), in its order.
// 25..29 and 32..60 come from Pico2Seq; test_intonation checks them against
// the vendored rows.
const ScaleDef kScales[kScaleCount] = {
    {"Major", 7, 0, {0, 2, 4, 5, 7, 9, 11}},
    {"Minor", 7, 0, {0, 2, 3, 5, 7, 8, 10}},
    {"Dorian", 7, 0, {0, 2, 3, 5, 7, 9, 10}},
    {"Mixolydian", 7, 0, {0, 2, 4, 5, 7, 9, 10}},
    {"Lydian", 7, 0, {0, 2, 4, 6, 7, 9, 11}},
    {"Phrygian", 7, 0, {0, 1, 3, 5, 7, 8, 10}},
    {"Locrian", 7, 0, {0, 1, 3, 5, 6, 8, 10}},
    {"Diminished", 8, 0, {0, 1, 3, 4, 6, 7, 9, 10}},
    {"Whole-half", 8, 0, {0, 2, 3, 5, 6, 8, 9, 11}},
    {"Whole Tone", 6, 0, {0, 2, 4, 6, 8, 10}},
    {"Minor Blues", 6, 0, {0, 3, 5, 6, 7, 10}},
    {"Minor Pentatonic", 5, 0, {0, 3, 5, 7, 10}},
    {"Major Pentatonic", 5, 0, {0, 2, 4, 7, 9}},
    {"Harmonic Minor", 7, 0, {0, 2, 3, 5, 7, 8, 11}},
    {"Melodic Minor", 7, 0, {0, 2, 3, 5, 7, 9, 11}},
    {"Super Locrian", 7, 0, {0, 1, 3, 4, 6, 8, 10}},
    {"Bhairav", 7, 0, {0, 1, 4, 5, 7, 8, 11}},
    {"Hungarian Minor", 7, 0, {0, 2, 3, 6, 7, 8, 11}},
    {"Minor Gypsy", 7, 0, {0, 1, 4, 5, 7, 8, 10}},
    {"Hirojoshi", 5, 0, {0, 2, 3, 7, 8}},
    {"In-Sen", 5, 0, {0, 1, 5, 7, 10}},
    {"Iwato", 5, 0, {0, 1, 5, 6, 10}},
    {"Kumoi", 5, 0, {0, 2, 3, 7, 9}},
    {"Pelog", 5, 0, {0, 1, 3, 7, 8}},
    {"Spanish", 8, 0, {0, 1, 3, 4, 5, 6, 8, 10}},
    {"Phrygian Dominant", 7, 0, {0, 1, 4, 5, 7, 8, 10}},
    {"Lydian Dominant", 7, 0, {0, 2, 4, 6, 7, 9, 10}},
    {"Marwa Thaat", 7, 0, {0, 1, 4, 6, 7, 9, 11}},
    {"Poorvi Thaat", 7, 0, {0, 1, 4, 6, 7, 8, 11}},
    {"Todi Thaat", 7, 0, {0, 1, 3, 6, 7, 8, 11}},
    {"Chromatic", 12, 0, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}},
    {"All Degrees", 0, 0, {0}},
    {"Maqam Rast", 7, 24, {0, 4, 7, 10, 14, 18, 21}},
    {"Maqam Bayati", 7, 24, {0, 3, 6, 10, 14, 16, 20}},
    {"Maqam Hijaz", 7, 24, {0, 2, 8, 10, 14, 16, 20}},
    {"Maqam Saba", 7, 24, {0, 3, 6, 8, 14, 16, 20}},
    {"19-EDO Major", 7, 19, {0, 3, 6, 8, 11, 14, 17}},
    {"19-EDO Minor", 7, 19, {0, 3, 5, 8, 11, 13, 16}},
    {"19-EDO Pentatonic", 5, 19, {0, 3, 6, 11, 14}},
    {"31-EDO Major", 7, 31, {0, 5, 10, 13, 18, 23, 28}},
    {"31-EDO Minor", 7, 31, {0, 5, 8, 13, 18, 21, 26}},
    {"31-EDO Pentatonic", 5, 31, {0, 5, 10, 18, 23}},
    {"22-EDO Major", 7, 22, {0, 4, 8, 9, 13, 17, 21}},
    {"22-EDO Minor", 7, 22, {0, 4, 5, 9, 13, 14, 18}},
    {"22-EDO Pentatonic", 5, 22, {0, 4, 8, 13, 17}},
    {"17-EDO Major", 7, 17, {0, 3, 6, 7, 10, 13, 16}},
    {"17-EDO Minor", 7, 17, {0, 3, 4, 7, 10, 11, 14}},
    {"15-EDO Heptatonic", 7, 15, {0, 2, 4, 6, 8, 11, 13}},
    {"15-EDO Pentatonic", 5, 15, {0, 3, 6, 9, 12}},
    {"10-EDO Pentatonic", 5, 10, {0, 2, 4, 6, 8}},
    {"41-EDO Major", 7, 41, {0, 7, 14, 17, 24, 31, 38}},
    {"41-EDO Minor", 7, 41, {0, 7, 10, 17, 24, 27, 34}},
    {"41-EDO Pentatonic", 5, 41, {0, 7, 14, 24, 31}},
    {"53-EDO Major", 7, 53, {0, 9, 18, 22, 31, 40, 49}},
    {"53-EDO Minor", 7, 53, {0, 9, 13, 22, 31, 35, 44}},
    {"53-EDO Pentatonic", 5, 53, {0, 9, 18, 31, 40}},
    {"Overtone Heptatonic", 7, 16, {0, 2, 4, 6, 8, 11, 14}},
    {"Overtone Pentatonic", 5, 16, {0, 2, 4, 8, 11}},
    {"Partch Major", 7, 43, {0, 8, 14, 18, 25, 31, 39}},
    {"Partch Minor", 7, 43, {0, 8, 12, 18, 25, 29, 36}},
    {"Bohlen-Pierce Lambda", 9, 13, {0, 2, 3, 4, 6, 7, 9, 10, 12}},
};

// Pico2Seq's scale rows -> the shared numbering: its 18 classic rows map onto
// existing entries, its tuned rows (18 on) onto 32 on.
int fromPico(int row) {
  static const int kClassic[18] = {0, 2, 5, 4, 3, 1, 6, 11, 25, 26, 13, 9, 30, 31, 16, 27, 28, 29};
  return row < 18 ? kClassic[row] : 32 + (row - 18);
}

const tuning::Tuning& tun(int id) { return tuning::resolve(uint8_t(std::clamp(id, 0, 255))); }

bool twelveOf(const tuning::Tuning& t) { return t.degrees == 12 && t.periodCents == 1200.0f; }

double a4Semitones(int a4Tenths) { return 12.0 * std::log2(double(a4Tenths) / 4400.0); }

}  // namespace

const ScaleDef& scale(int i) { return kScales[std::clamp(i, 0, kScaleCount - 1)]; }

int tuningCount() { return int(tuning::libraryCount()); }

static TuningInfo infoOf(const tuning::Tuning& t) {
  TuningInfo i;
  i.id = t.id;
  i.family = Family(int(t.family));
  i.degrees = t.degrees;
  i.periodCents = t.periodCents;
  i.name = t.name ? t.name : "";
  i.shortName = t.shortName ? t.shortName : i.name;
  i.detail = t.detail ? t.detail : "";
  i.twelve = twelveOf(t);
  return i;
}

TuningInfo tuningAt(int index) { return infoOf(tuning::libraryAt(size_t(std::max(index, 0)))); }
bool knownTuning(int id) { return id >= 0 && id < 256 && tuning::find(uint8_t(id)) != nullptr; }
TuningInfo tuningInfo(int id) { return infoOf(tun(knownTuning(id) ? id : 0)); }
int libraryIndexOf(int id) { return knownTuning(id) ? tuning::libraryIndexOf(uint8_t(id)) : -1; }

const char* familyName(Family f) { return tuning::familyName(tuning::Family(int(f))); }

std::vector<int> scalesFor(int id) {
  std::vector<int> out;
  const tuning::Tuning& t = tun(knownTuning(id) ? id : 0);
  if (twelveOf(t)) {
    for (int i = 0; i < kTwelveScales; ++i) out.push_back(i);
    return out;
  }
  const tuning::ScaleSet set = tuning::scaleSet(t.id);
  for (int i = 0; i < set.count; ++i) out.push_back(fromPico(set.scales[i]));
  return out;
}

bool offers(int id, int s) {
  const auto set = scalesFor(id);
  return std::find(set.begin(), set.end(), s) != set.end();
}

int defaultScale(int id) {
  const tuning::Tuning& t = tun(knownTuning(id) ? id : 0);
  if (twelveOf(t)) return t.family == tuning::Family::Indian ? 16 : 0;
  return scalesFor(id).front();
}

int scaleFor(int id, int s) { return offers(id, s) ? s : defaultScale(id); }

bool valid(const Setting& s) {
  return knownTuning(s.tuningId) && s.tonic >= 0 && s.tonic < 12 && s.a4Tenths >= kA4Min && s.a4Tenths <= kA4Max &&
         offers(s.tuningId, s.scale);
}

Setting sanitize(Setting s) {
  if (!knownTuning(s.tuningId)) s.tuningId = 0;
  s.tonic = ((s.tonic % 12) + 12) % 12;
  s.a4Tenths = std::clamp(s.a4Tenths, kA4Min, kA4Max);
  s.scale = scaleFor(s.tuningId, s.scale);
  return s;
}

bool isStandard(const Setting& s) { return s.tuningId == 0 && s.a4Tenths == kA4Default; }

int tonicNote(const Setting& s) { return 60 + tuning::slotToDegree(tun(s.tuningId), std::clamp(s.tonic, 0, 11)); }

double degreeCents(int id, int degree) { return tuning::degreeCents(tun(id), degree); }

double noteSemitones(const Setting& s, int note) {
  if (isStandard(s)) return note;
  const int d = note - tonicNote(s);
  return 60.0 + std::clamp(s.tonic, 0, 11) + degreeCents(s.tuningId, d) / 100.0 + a4Semitones(s.a4Tenths);
}

void fillTable(const Setting& s, std::array<float, 128>& out) {
  for (int n = 0; n < 128; ++n) out[size_t(n)] = float(noteSemitones(s, n));
}

std::vector<int> scaleDegrees(const Setting& s) {
  const tuning::Tuning& t = tun(s.tuningId);
  const ScaleDef& d = scale(s.scale);
  std::vector<int> out;
  const int n = t.degrees;
  if (d.count == 0) {
    for (int i = 0; i < n; ++i) out.push_back(i);
    return out;
  }
  for (int i = 0; i < d.count; ++i) {
    const int deg = d.degrees ? d.steps[size_t(i)] : tuning::slotToDegree(t, d.steps[size_t(i)]);
    out.push_back(((deg % n) + n) % n);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

std::string noteName(const Setting& s, int note) {
  static const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  // Names sit on the A4 grid, so the reference pitch doesn't rename notes.
  const double semis = noteSemitones(s, note) - a4Semitones(s.a4Tenths);
  const int n = int(std::floor(semis + 0.5 - 1e-6));  // a quarter tone names the note below: C +50c
  const int cents = int(std::lround((semis - n) * 100.0));
  char b[32];
  if (cents == 0)
    std::snprintf(b, sizeof b, "%s%d", kNames[((n % 12) + 12) % 12], n / 12 - 1);
  else
    std::snprintf(b, sizeof b, "%s%d %+dc", kNames[((n % 12) + 12) % 12], n / 12 - 1, cents);
  return b;
}

std::string a4Text(int a4Tenths) {
  char b[24];
  std::snprintf(b, sizeof b, "%d.%d Hz", a4Tenths / 10, a4Tenths % 10);
  return b;
}

}  // namespace alembic::intonation
