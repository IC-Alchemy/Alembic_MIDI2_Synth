#pragma once
// Step sequencer and arpeggiator for one part, after Pico2Seq's polymetric
// sequencer: every lane loops on its own (its own length, loop start and clock
// divide), so a 16-step melody against a 7-step filter lane drifts in and out
// of phase over many bars.
//
// Lanes: Gate (which steps play), Note (scale degree), Velocity, Octave,
// Filter (a per-note filter offset, 0.5 = none) and four free modulation
// lanes. Filter and the modulation lanes reach the sound through the Step
// Lanes module (seq.lanes): per voice it holds the values of the step that
// started the note, as a global module it follows the lanes live.
//
// In Arpeggiator mode the keys a part holds feed arp::Arp; the Velocity,
// Octave, Filter and modulation lanes keep stepping and shape each arp note.
//
// Settings are plain data, stored per Note In in the patch. Generator runs on
// the audio thread: no allocation, no locks.

#include <array>
#include <cstdint>

#include "core/arpeggiator.h"
#include "core/json.h"

namespace alembic::intonation {
struct Setting;
}

namespace alembic::seq {

enum class Lane : uint8_t { Gate, Note, Velocity, Octave, Filter, ModA, ModB, ModC, ModD, Count };
inline constexpr int kLanes = int(Lane::Count);
inline constexpr int kMaxSteps = 64;
inline constexpr int kDefaultSteps = 16;
inline constexpr int kMaxDivide = 8;
inline constexpr int kNoteDegrees = 36;  // the Note lane holds scale degrees 0..36
inline constexpr int kOctaveRange = 2;   // the Octave lane holds -2..+2
inline constexpr int kValues = 5;        // per-note values: Filter, Mod A..D
inline constexpr int kFirstValueLane = int(Lane::Filter);

enum class LaneKind : uint8_t { Toggle, Stepped, Continuous };
struct LaneSpec {
  const char* key;    // JSON key, "gate"
  const char* name;   // UI, "Gate"
  float min, max, def;
  LaneKind kind;
};
const LaneSpec& laneSpec(Lane lane);
const LaneSpec& laneSpec(int lane);

enum class Mode : uint8_t { Off, Sequencer, Arpeggiator, Count };
const char* modeName(Mode m);

enum class Rate : uint8_t { Quarter, DottedEighth, Eighth, EighthTriplet, Sixteenth, SixteenthTriplet, ThirtySecond, Count };
inline constexpr int kRateCount = int(Rate::Count);
const char* rateName(Rate r);   // "1/16", "1/8T", ...
double stepsPerBeat(Rate r);    // grid steps per quarter note

// What a part's keys do while its sequencer runs (the arpeggiator always takes them).
enum class Keys : uint8_t {
  Play,       // keys play voices as usual; the sequence runs on its own
  Transpose,  // the newest held key becomes the root; the sequence runs on its own
  Trigger,    // the sequence plays only while a key is held, from its first step, rooted on the key
  Count
};
const char* keysName(Keys k);

struct LaneData {
  std::array<float, kMaxSteps> v{};
  uint8_t length = kDefaultSteps;  // the loop ends after step length-1 (1..64)
  uint8_t start = 0;               // the loop starts here (0..length-1)
  uint8_t divide = 1;              // the lane moves every `divide` grid steps (1..8)
};

struct Settings {
  Mode mode = Mode::Off;
  Rate rate = Rate::Sixteenth;
  float swing = 0.f;          // 0..0.75 of a step, delays every second step
  float gate = 0.5f;          // note length, 0.05..1 of a step
  int octave = 3;             // the octave degree 0 plays in (the intonation's tonic)
  int transpose = 0;          // tuning steps, -24..24
  Keys keys = Keys::Transpose;
  std::array<LaneData, kLanes> lanes{};
  arp::Settings arp{};

  LaneData& lane(Lane l) { return lanes[size_t(l)]; }
  const LaneData& lane(Lane l) const { return lanes[size_t(l)]; }
};

// Every lane at its neutral value, 16 steps, no gates.
Settings neutral();
// A short phrase to start from: what a part gets the first time its sequencer is used.
Settings starter();
// Every field clamped into range; stepped lanes rounded.
Settings sanitized(const Settings& s);
Json toJson(const Settings& s);
Settings fromJson(const Json& j);

// Editing helpers (control thread).
void clearLane(Settings& s, Lane lane);
// Pico2Seq's humanize: each step of the lane moves toward a random value by `depth` (0..1).
void randomizeLane(Settings& s, Lane lane, float depth, uint32_t seed);
// The step `lane` plays at grid step `k` (k may be any value; negative wraps).
int cursorAt(const LaneData& lane, int64_t k);

// How scale degrees become note numbers: the intonation's scale, tonic and period.
struct ScaleMap {
  int period = 12;  // note numbers per period (octave)
  int tonic = 60;   // note number of degree 0 in octave 4
  int count = 12;   // degrees of the period the scale uses
  std::array<int16_t, 64> steps{};  // ascending offsets within the period
  int offset(int degree) const;     // note numbers above the root (degree may be negative)
};
ScaleMap chromaticScale();
ScaleMap majorScale();
ScaleMap scaleMap(const intonation::Setting& s);

struct NoteEvent {
  bool on = false;
  uint8_t note = 0;
  float velocity = 0;                    // 0..1
  std::array<float, kValues> values{};   // Filter, Mod A..D of the step that played it
};

// One part's transport-locked note generator. Audio thread.
class Generator {
 public:
  static constexpr int kMaxPending = 256;

  Generator();
  void setSettings(const Settings& s);
  const Settings& settings() const { return s_; }
  void setScale(const ScaleMap& m) {
    scale_ = m;
    arp_.setPeriod(m.period);
  }
  const ScaleMap& scale() const { return scale_; }

  // Arpeggiator mode, or Sequencer with keys other than Play: the part's keys go here instead of to voices.
  bool capturesKeys() const;
  void keyDown(uint8_t note, float velocity);
  void keyUp(uint8_t note);
  void releaseKeys();  // every finger up (latched arp keys stay)
  void clearKeys();    // every key forgotten, latched ones too (All Notes Off)

  // Plays grid steps whose time falls in [from, to), in quarter notes, and writes
  // note events in time order to `out`. Not running (or Off) silences what sounds.
  // A jump in position (from differs from the last call's to) silences too, then plays.
  int advance(double from, double to, bool running, NoteEvent* out, int max);
  // Ends every sounding note and drops scheduled ones.
  int flush(NoteEvent* out, int max);
  // Forgets position, keys and sounding notes without events (a new part).
  void reset();

  int cursor(Lane lane) const { return cursors_[size_t(lane)]; }
  int64_t gridStep() const { return lastStep_; }
  const std::array<float, kValues>& live() const { return live_; }
  int keyCount() const { return keyCount_; }

 private:
  struct Pending {
    double time = 0;
    bool on = false;
    uint8_t note = 0;
    uint32_t serial = 0;
    float velocity = 0;
    std::array<float, kValues> values{};
  };
  void schedule(const Pending& p);
  void playStep(int64_t k, double t, double len);
  void scheduleNote(int note, float velocity, double t, double len, int ratchet,
                    const std::array<float, kValues>& values);
  int emitDue(double limit, NoteEvent* out, int n, int max);
  int rootNote() const;

  Settings s_{};
  ScaleMap scale_ = chromaticScale();
  arp::Arp arp_;
  std::array<Pending, kMaxPending> q_{};
  int qCount_ = 0;
  std::array<uint32_t, 128> sounding_{};  // serial of the note sounding on each key, 0 = none
  uint32_t serial_ = 0;
  std::array<uint8_t, arp::kMaxKeys> keys_{};  // held keys, oldest first (transpose uses the newest)
  int keyCount_ = 0;
  std::array<int, kLanes> cursors_{};
  std::array<float, kValues> live_{};
  int64_t lastStep_ = -1;
  int64_t origin_ = 0;          // grid step the lanes count from (a fresh key press restarts them)
  bool restartPending_ = false;
  double lastTo_ = 0;
  bool haveLast_ = false;
  bool flushPending_ = false;
};

}  // namespace alembic::seq
