#pragma once
// Intonation: which tuning Alembic plays in, and which scale goes with it.
//
// The tunings are Pico2Seq's library (third_party/pico2seq): 29 tunings in
// five families, each with its own short list of scales. A setting is a
// tuning, a tonic (where 1/1 sits, as a semitone above C), an A4 reference
// and a scale.
//
// Scales are numbered as the Launchpad Pro MIDI 2.0 firmware numbers them, so
// a setting means the same on both ends of MIDI-CI:
//   0..30   twelve-note scales (semitone steps), offered by every
//           twelve-note tuning
//   31      All Degrees (every degree of any tuning)
//   32..60  Pico2Seq's tuned scales, whose steps are degrees of one tuning
//
// Note numbers follow the firmware too. In a twelve-note tuning a note keeps
// its 12-EDO number and only its pitch moves. In any other tuning,
// consecutive note numbers are consecutive degrees, counted from note
// 60 + tonic. So a plain MIDI note from the Launchpad (DIN, or the MIDI 1.0
// Protocol) lands on the same pitch the firmware's MIDI 2.0 pitch attribute
// would have given it.
//
// Pure functions, any thread.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace tuning {
struct Tuning;
}

namespace alembic::intonation {

constexpr int kScaleCount = 61;
constexpr int kTwelveScales = 31;  // 0..30
constexpr int kChromatic = 30;
constexpr int kAllDegrees = 31;
constexpr int kA4Min = 4150, kA4Max = 4660, kA4Default = 4400;  // tenths of a hertz

enum class Family { Equal, Just, Temperament, Indian, Xeno };

struct ScaleDef {
  const char* name;
  int count;    // steps per period; 0 = All Degrees
  int degrees;  // 0: steps are semitone slots; else degrees of a tuning with this many per period
  std::array<uint8_t, 12> steps;
};
const ScaleDef& scale(int index);  // index clamped

struct TuningInfo {
  int id = 0;
  Family family = Family::Equal;
  int degrees = 12;
  double periodCents = 1200;
  std::string name, shortName, detail;
  bool twelve = true;  // 12 degrees to the octave: keeps 12-EDO note numbers
};
int tuningCount();
TuningInfo tuningAt(int libraryIndex);  // library (menu) order
bool knownTuning(int id);
TuningInfo tuningInfo(int id);  // unknown id: 12-EDO
int libraryIndexOf(int id);     // -1 if unknown
const char* familyName(Family f);

struct Setting {
  int tuningId = 0;
  int tonic = 0;  // 0..11, semitones above C
  int a4Tenths = kA4Default;
  int scale = 0;
  bool operator==(const Setting& o) const {
    return tuningId == o.tuningId && tonic == o.tonic && a4Tenths == o.a4Tenths && scale == o.scale;
  }
  bool operator!=(const Setting& o) const { return !(*this == o); }
};

// The scales a tuning offers, in menu order; the first is its default.
std::vector<int> scalesFor(int tuningId);
bool offers(int tuningId, int scaleIndex);
int defaultScale(int tuningId);
// `scaleIndex` if the tuning offers it, else the tuning's default.
int scaleFor(int tuningId, int scaleIndex);

// Every field known and in range, and the scale offered by the tuning.
bool valid(const Setting& s);
// The nearest valid setting: unknown tuning -> 12-EDO, values clamped, scale coerced.
Setting sanitize(Setting s);

// 12-EDO at tonic C... any tonic, A4 = 440.0: notes play their own numbers.
bool isStandard(const Setting& s);
// The note number of the tonic (degree 0 in octave 4).
int tonicNote(const Setting& s);
// Pitch of a note number, in 12-EDO semitones (60 = middle C at A4 = 440).
double noteSemitones(const Setting& s, int note);
void fillTable(const Setting& s, std::array<float, 128>& out);
// Cents of degree `degree` above the tonic (negative degrees allowed).
double degreeCents(int tuningId, int degree);
// The degrees of one period the scale uses (0..degrees-1), ascending.
std::vector<int> scaleDegrees(const Setting& s);
// "E3 -14c" style name of a note in this setting.
std::string noteName(const Setting& s, int note);
// "440.0 Hz"
std::string a4Text(int a4Tenths);

}  // namespace alembic::intonation
