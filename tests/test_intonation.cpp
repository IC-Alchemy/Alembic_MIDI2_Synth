// Intonation: the tuning library, the shared scale numbering, note pitches,
// and the instrument's setting (without a Launchpad; the link itself is in
// tests/interop/launchpad_interop.cpp).
#include <cmath>
#include <set>

#include "core/intonation.h"
#include "host/instrument.h"
#include "test_main.h"
#include "third_party/pico2seq/scales/scales.h"
#include "third_party/pico2seq/tuning/Tuning.h"
#include "third_party/pico2seq/tuning/TuningScales.h"

using namespace alembic;
namespace ito = alembic::intonation;

namespace {
// Pico2Seq's row -> the shared numbering (as intonation.cpp maps it).
int fromPico(int row) {
  static const int kClassic[18] = {0, 2, 5, 4, 3, 1, 6, 11, 25, 26, 13, 9, 30, 31, 16, 27, 28, 29};
  return row < 18 ? kClassic[row] : 32 + (row - 18);
}
double near(double a, double b) { return std::fabs(a - b); }
}  // namespace

TEST(intonation_scale_table_matches_pico2seq) {
  CHECK(int(SCALES_COUNT) == 47);
  std::set<int> seen;
  for (int row = 0; row < int(SCALES_COUNT); ++row) {
    const int i = fromPico(row);
    CHECK(seen.insert(i).second);
    const ito::ScaleDef& d = ito::scale(i);
    if (i == ito::kAllDegrees) {
      CHECK(d.count == 0);
      continue;
    }
    // Pico2Seq's row: its distinct notes in the first period.
    const int period = d.degrees ? d.degrees : 12;
    std::vector<int> notes;
    for (size_t k = 0; k < SCALE_STEPS && scale[row][k] < period; ++k)
      if (k == 0 || scale[row][k] != scale[row][k - 1]) notes.push_back(scale[row][k]);
    CHECK_MSG(int(notes.size()) == d.count, "%s: %d vs %d", d.name, int(notes.size()), d.count);
    for (size_t k = 0; k < notes.size() && k < 12; ++k) CHECK_MSG(notes[k] == d.steps[k], "%s step %d", d.name, int(k));
    if (row >= 18) CHECK_MSG(std::string(scaleNames[row]) == d.name, "%s vs %s", scaleNames[row], d.name);
  }
}

TEST(intonation_library_and_scale_sets) {
  CHECK(ito::tuningCount() == 29);
  CHECK(ito::tuningAt(0).name == "12-EDO (Standard)");
  CHECK(ito::tuningInfo(1).degrees == 24 && !ito::tuningInfo(1).twelve);
  CHECK(ito::tuningInfo(32).twelve && ito::tuningInfo(32).family == ito::Family::Just);
  CHECK(!ito::knownTuning(12) && ito::libraryIndexOf(12) == -1);
  // Twelve-note tunings offer scales 0..30, the Indian ones start on Bhairav.
  CHECK(ito::scalesFor(0).size() == 31 && ito::defaultScale(0) == 0);
  CHECK(ito::defaultScale(97) == 16 && ito::offers(97, 24));
  // 24-EDO: the four maqams and All Degrees.
  CHECK((ito::scalesFor(1) == std::vector<int>{32, 33, 34, 35, 31}));
  CHECK(!ito::offers(1, 0) && ito::scaleFor(1, 0) == 32 && ito::scaleFor(1, 34) == 34);
  // 22 Shruti offers the thaats as twelve-slot scales.
  CHECK(ito::offers(96, 16) && ito::offers(96, 27) && !ito::offers(96, 7));
  // Every set is non-empty and every tuning's default is in it.
  for (int i = 0; i < ito::tuningCount(); ++i) {
    const int id = ito::tuningAt(i).id;
    CHECK(!ito::scalesFor(id).empty() && ito::offers(id, ito::defaultScale(id)));
    CHECK(ito::libraryIndexOf(id) == i);
  }
}

TEST(intonation_sanitize_and_valid) {
  ito::Setting s{1, 14, 9000, 0};
  CHECK(!ito::valid(s));
  s = ito::sanitize(s);
  CHECK(s.tuningId == 1 && s.tonic == 2 && s.a4Tenths == ito::kA4Max && s.scale == 32);
  CHECK(ito::valid(s));
  CHECK(ito::sanitize(ito::Setting{77, -1, 100, 99}) == (ito::Setting{0, 11, ito::kA4Min, 0}));
}

TEST(intonation_note_pitches) {
  // 12-EDO at 440: every note is its own number.
  ito::Setting std12;
  CHECK(ito::isStandard(std12));
  for (int n = 0; n < 128; ++n) CHECK(ito::noteSemitones(std12, n) == n);
  // A4 = 415.0 lowers everything by the same amount.
  ito::Setting low{0, 0, 4150, 0};
  CHECK(!ito::isStandard(low));
  CHECK(near(ito::noteSemitones(low, 69) - 69, 12 * std::log2(415.0 / 440.0)) < 1e-9);
  // Just Intonation on D: note 62 is 1/1, 66 a pure major third (386.3 cents) above.
  ito::Setting ji{32, 2, 4400, 0};
  CHECK(ito::tonicNote(ji) == 62);
  CHECK(near(ito::noteSemitones(ji, 62), 62) < 1e-6);
  CHECK(near(ito::noteSemitones(ji, 66) - 62, 12 * std::log2(5.0 / 4.0)) < 1e-4);
  // 24-EDO on C: consecutive notes are quarter tones from 60.
  ito::Setting q{1, 0, 4400, 32};
  CHECK(near(ito::noteSemitones(q, 61), 60.5) < 1e-6 && near(ito::noteSemitones(q, 84), 72) < 1e-6);
  // Bohlen-Pierce repeats at the tritave (3/1) after 13 notes.
  ito::Setting bp{128, 0, 4400, 60};
  CHECK(near(ito::noteSemitones(bp, 73) - 60, 12 * std::log2(3.0)) < 1e-3);
  std::array<float, 128> t{};
  ito::fillTable(q, t);
  CHECK(near(t[61], 60.5) < 1e-4);
}

TEST(intonation_scale_degrees_and_names) {
  CHECK((ito::scaleDegrees(ito::Setting{0, 0, 4400, 0}) == std::vector<int>{0, 2, 4, 5, 7, 9, 11}));
  CHECK((ito::scaleDegrees(ito::Setting{1, 0, 4400, 32}) == std::vector<int>{0, 4, 7, 10, 14, 18, 21}));
  CHECK(ito::scaleDegrees(ito::Setting{3, 0, 4400, 31}).size() == 31);
  // Bhairav in 22 Shruti: komal Re (slot 1) is shruti 1 (16/15), shuddha Ga (slot 4) shruti 7.
  const auto bh = ito::scaleDegrees(ito::Setting{96, 0, 4400, 16});
  CHECK(bh.size() == 7 && bh[0] == 0 && bh[1] == tuning::slotToDegree(tuning::resolve(96), 1));
  CHECK(ito::noteName(ito::Setting{}, 60) == "C4");
  CHECK(ito::noteName(ito::Setting{32, 0, 4400, 0}, 64) == "E4 -14c");
  CHECK(ito::noteName(ito::Setting{1, 0, 4170, 32}, 61) == "C4 +50c");  // names ignore A4
  CHECK(ito::a4Text(4423) == "442.3 Hz");
}

TEST(instrument_intonation_without_a_launchpad) {
  Instrument inst;
  inst.prepare(48000, 256);
  inst.tick();
  CHECK(inst.intonationLinked() && inst.linkState() == Instrument::Link::NoDevice);
  const uint64_t r0 = inst.intonationRevision();
  inst.setIntonation(ito::Setting{1, 0, 4400, 0});  // 24-EDO with a scale it doesn't offer
  CHECK(inst.intonation().scale == 32);
  CHECK(inst.intonationRevision() != r0);
  CHECK(near(inst.engine().noteTable()[61], 60.5) < 1e-4);
  const uint64_t r1 = inst.intonationRevision();
  inst.setIntonation(inst.intonation());  // no change, no revision
  CHECK(inst.intonationRevision() == r1);
  inst.setIntonationLink(false);
  CHECK(inst.linkState() == Instrument::Link::Off);
}

TEST(instrument_preset_key_sets_the_intonation) {
  Instrument inst;
  inst.prepare(48000, 256);
  // A tuning that doesn't offer the preset's scale gives way to 12-EDO.
  inst.setIntonation(ito::Setting{1, 0, 4420, 32});
  const Patch& p = inst.presets().at(2).patch;
  CHECK(p.keyScale >= 0);
  inst.loadProgram(2);
  CHECK(inst.intonation().tuningId == 0);
  CHECK(inst.intonation().scale == p.keyScale && inst.intonation().tonic == p.keyTonic);
  CHECK(inst.intonation().a4Tenths == 4420);  // the reference pitch stays the player's
  // A patch with no key leaves the setting alone.
  Patch plain = p;
  plain.keyScale = -1;
  inst.setIntonation(ito::Setting{0, 5, 4400, 1});
  inst.loadPatch(plain);
  CHECK(inst.intonation().tonic == 5 && inst.intonation().scale == 1);
}
