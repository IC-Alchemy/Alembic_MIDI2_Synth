#pragma once
// Arpeggiator: turns the keys a part holds into a stepped note pattern.
// Ported from Pico2Seq's arpeggiator (src/pico2seq-core/arpeggiator), moved
// from touch pads and scale degrees to MIDI notes. The pattern families,
// octave range, Euclidean rhythm, chance and ratchets come from there.
//
// Timing lives in the caller (seq::Generator): it calls next() once per grid
// step and schedules note-offs from the gate length. This class only decides
// which notes a step plays. Audio-thread safe: no allocation, no locks.

#include <array>
#include <cstddef>
#include <cstdint>

namespace alembic::arp {

inline constexpr int kMaxKeys = 16;     // keys held (or latched) at once
inline constexpr int kMaxOctaves = 4;
inline constexpr int kMaxChord = 8;     // notes one step can start (Chord pattern)
inline constexpr int kMaxRatchet = 4;
inline constexpr int kMaxRhythm = 16;   // Euclidean rhythm length

enum class Pattern : uint8_t {
  Up = 0,     // low to high, climbing the octave range each pass
  Down,       // high to low
  UpDown,     // up then down without repeating the turning points
  DownUp,     // down then up without repeating the turning points
  Random,     // uniform over the chord-and-octave list
  Order,      // as played (press order), also through the octave range
  Chord,      // every held note at once, one octave per pass
  Converge,   // outside in: lowest, highest, second lowest, ...
  Diverge,    // inside out: Converge backwards
  ThumbUp,    // the lowest note between each rising note: 1 2 1 3 1 4
  PinkyUp,    // the highest note after each rising note: 1 4 2 4 3 4
  ThumbDown,  // the lowest note between each falling note: 1 4 1 3 1 2
  PinkyDown,  // the highest note after each falling note: 3 4 2 4 1 4
  Shuffle,    // one random order, repeated like a riff until the chord changes
  Drunk,      // one step up or down at random, bouncing off the ends
  Count
};
inline constexpr int kPatternCount = int(Pattern::Count);
const char* patternName(Pattern p);  // "Up", "Down", "Up-Down", ...

struct Settings {
  Pattern pattern = Pattern::Up;
  uint8_t octaves = 1;        // 1..kMaxOctaves
  bool latch = false;         // keys stay in the chord after release until a new chord starts
  uint8_t hits = 8;           // Euclidean rhythm: hits spread over length steps (hits >= length = every step)
  uint8_t length = 8;         // 1..kMaxRhythm
  uint8_t rotation = 0;       // 0..length-1
  float accent = 0.f;         // 0..1: softens every hit but the rotated first one
  float chance = 1.f;         // 0..1 odds a hit plays (the rotated first hit always does)
  uint8_t ratchet = 1;        // 1..kMaxRatchet repeats inside a step
  float ratchetChance = 1.f;  // 0..1 odds a played step ratchets
};

// Clamps every field into range.
Settings sanitized(const Settings& s);

// Euclidean (Bjorklund-style) rhythm: true when `step` (any value, wrapped
// into length) is a hit. Rotation moves the pattern later by that many steps.
bool rhythmHit(uint32_t step, uint8_t hits, uint8_t length, uint8_t rotation);

// What one grid step plays.
struct Step {
  int count = 0;                              // notes to start, 0 = rest
  std::array<uint8_t, kMaxChord> notes{};     // MIDI notes, 0..127
  std::array<float, kMaxChord> velocity{};    // 0..1, accent already applied
  int ratchet = 1;                            // repeats inside the step (1 = none)
};

class Arp {
 public:
  void setSettings(const Settings& s);  // keeps held keys; restarts the pattern if it changed shape
  const Settings& settings() const { return s_; }

  // Keys. Notes 0..127; velocity 0..1. A key already held only updates its velocity.
  void keyDown(uint8_t note, float velocity);
  void keyUp(uint8_t note);
  void releaseAll();  // fingers up (latched keys stay while latch is on)
  void clear();       // forget every key, latched or not

  int keyCount() const;  // keys in the chord (held or latched)
  bool empty() const { return keyCount() == 0; }
  bool held(uint8_t note) const;  // in the chord now

  // Next step starts from the first note of the pattern and the first rhythm step.
  void restart();
  // One grid step. Advances the rhythm and, on a hit that plays, the pattern.
  Step next();

  void seed(uint32_t s) { rng_ = s ? s : 1u; }
  // Note numbers per octave (the tuning's period): 12 unless the intonation says otherwise.
  void setPeriod(int notes) { period_ = notes < 1 ? 1 : (notes > 64 ? 64 : notes); }

 private:
  // Implementation state (keys sorted by pitch and in press order, pattern
  // index, rhythm step, drunk position, shuffle permutation, rng).
  Settings s_{};
  std::array<uint8_t, kMaxKeys> sorted_{};
  std::array<uint8_t, kMaxKeys> order_{};
  std::array<float, 128> vel_{};
  std::array<bool, 128> physical_{};
  int count_ = 0;
  bool fresh_ = true;  // the next keyDown starts a new latched chord
  uint32_t index_ = 0;
  uint32_t rhythmStep_ = 0;
  int drunk_ = 0;
  std::array<uint8_t, kMaxKeys * kMaxOctaves> perm_{};
  int permSize_ = 0;
  uint32_t rng_ = 0x1234567u;
  int period_ = 12;
};

}  // namespace alembic::arp
