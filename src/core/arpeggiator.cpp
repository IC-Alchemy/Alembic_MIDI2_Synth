// Arpeggiator implementation: see arpeggiator.h.
#include "core/arpeggiator.h"

namespace alembic::arp {

namespace {

constexpr int kListMax = kMaxKeys * kMaxOctaves;
static_assert(kMaxKeys <= 16 && kMaxOctaves <= 16, "a list entry packs key and octave into one byte");

using KeyList = std::array<uint8_t, kMaxKeys>;
using NoteList = std::array<uint8_t, kListMax>;

const char* const kPatternNames[kPatternCount] = {
    "Up",      "Down",      "Up-Down",   "Down-Up",   "Random", "Order",     "Chord",   "Converge",
    "Diverge", "Thumb Up",  "Pinky Up",  "Thumb Down", "Pinky Down", "Shuffle", "Drunk"};

float unit(float v, float fallback) {
  if (v != v) return fallback;  // NaN
  return v < 0.f ? 0.f : (v > 1.f ? 1.f : v);
}

int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// xorshift32: allocation-free, and a non-zero seed never reaches zero.
uint32_t xorshift(uint32_t& s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}

// True with probability `odds`; draws from the generator only in between.
bool roll(uint32_t& rng, float odds) {
  if (odds >= 1.f) return true;
  if (!(odds > 0.f)) return false;
  return (xorshift(rng) >> 8) < uint32_t(odds * 16777216.f);
}

// --- Key lists ---------------------------------------------------------------

int indexOf(const KeyList& keys, int count, uint8_t note) {
  for (int i = 0; i < count; ++i)
    if (keys[size_t(i)] == note) return i;
  return -1;
}

void eraseAt(KeyList& keys, int count, int at) {
  for (int i = at; i + 1 < count; ++i) keys[size_t(i)] = keys[size_t(i + 1)];
}

// Adds a key the chord does not hold yet (count < kMaxKeys): sorted by pitch and in press order.
void insertKey(KeyList& sorted, KeyList& order, int& count, uint8_t note) {
  int at = count;
  while (at > 0 && sorted[size_t(at - 1)] > note) {
    sorted[size_t(at)] = sorted[size_t(at - 1)];
    --at;
  }
  sorted[size_t(at)] = note;
  order[size_t(count)] = note;
  ++count;
}

// Drops a key from both lists; false when the chord did not hold it.
bool eraseKey(KeyList& sorted, KeyList& order, int& count, std::array<bool, 128>& physical, uint8_t note) {
  const int a = indexOf(sorted, count, note);
  if (a < 0) return false;
  const int b = indexOf(order, count, note);
  eraseAt(sorted, count, a);
  if (b >= 0) eraseAt(order, count, b);
  --count;
  physical[note] = false;
  return true;
}

int physicalCount(const KeyList& sorted, int count, const std::array<bool, 128>& physical) {
  int n = 0;
  for (int i = 0; i < count; ++i)
    if (physical[sorted[size_t(i)]]) ++n;
  return n;
}

// --- Pattern maths -----------------------------------------------------------

// The chord repeated once per octave of range, as entries key | octave << 4.
// Notes that would pass 127 are left out, so the top of the range never repeats a clamped note.
int buildList(const KeyList& base, int count, int octaves, int period, NoteList& list) {
  int n = 0;
  for (int o = 0; o < octaves; ++o)
    for (int k = 0; k < count; ++k)
      if (base[size_t(k)] + period * o <= 127) list[size_t(n++)] = uint8_t(k | (o << 4));
  return n;
}

// Steps before a pattern over `n` list entries comes back round.
int cycleLength(Pattern p, int n) {
  switch (p) {
    case Pattern::UpDown:
    case Pattern::DownUp:
      return n < 2 ? 1 : 2 * n - 2;
    case Pattern::ThumbUp:
    case Pattern::PinkyUp:
    case Pattern::ThumbDown:
    case Pattern::PinkyDown:
      return n < 2 ? 1 : 2 * (n - 1);
    default:
      return n;
  }
}

// List position a deterministic pattern plays at cycle position k (0 <= k < cycleLength).
int listPosition(Pattern p, int k, int n) {
  if (n < 2) return 0;
  switch (p) {
    case Pattern::Down:
      return n - 1 - k;
    case Pattern::UpDown:
      return k < n ? k : 2 * n - 2 - k;
    case Pattern::DownUp:
      return k < n ? n - 1 - k : k - n + 1;
    case Pattern::Converge:
      return k % 2 == 0 ? k / 2 : n - 1 - k / 2;
    case Pattern::Diverge:
      return listPosition(Pattern::Converge, n - 1 - k, n);
    case Pattern::ThumbUp:
      return k % 2 == 0 ? 0 : (k + 1) / 2;
    case Pattern::ThumbDown:
      return k % 2 == 0 ? 0 : n - 1 - (k - 1) / 2;
    case Pattern::PinkyUp:
      return k % 2 == 0 ? k / 2 : n - 1;
    case Pattern::PinkyDown:
      return k % 2 == 0 ? n - 2 - k / 2 : n - 1;
    default:
      return k;
  }
}

// One uniformly random order of 0..n-1 (Fisher-Yates).
void deal(NoteList& perm, int n, uint32_t& rng) {
  for (int i = 0; i < n; ++i) perm[size_t(i)] = uint8_t(i);
  for (int i = n; i > 1; --i) {
    const int j = int(xorshift(rng) % uint32_t(i));
    const uint8_t t = perm[size_t(i - 1)];
    perm[size_t(i - 1)] = perm[size_t(j)];
    perm[size_t(j)] = t;
  }
}

// One step up or down at random; the ends (and a chord that shrank) bounce back inside.
int drunkStep(int pos, int n, uint32_t& rng) {
  if (pos < 0 || n < 2) return 0;
  if (pos >= n - 1) return n - 2;
  if (pos == 0) return 1;
  return ((xorshift(rng) >> 16) & 1u) ? pos + 1 : pos - 1;
}

}  // namespace

const char* patternName(Pattern p) {
  const int i = int(p);
  return (i >= 0 && i < kPatternCount) ? kPatternNames[i] : "?";
}

Settings sanitized(const Settings& in) {
  Settings s = in;
  if (int(s.pattern) >= kPatternCount) s.pattern = Pattern::Up;
  s.octaves = uint8_t(clampInt(s.octaves, 1, kMaxOctaves));
  s.length = uint8_t(clampInt(s.length, 1, kMaxRhythm));
  s.hits = uint8_t(clampInt(s.hits, 0, kMaxRhythm));  // hits >= length plays every step
  s.rotation = uint8_t(s.rotation % s.length);
  s.accent = unit(s.accent, 0.f);
  s.chance = unit(s.chance, 1.f);
  s.ratchet = uint8_t(clampInt(s.ratchet, 1, kMaxRatchet));
  s.ratchetChance = unit(s.ratchetChance, 1.f);
  return s;
}

bool rhythmHit(uint32_t step, uint8_t hits, uint8_t length, uint8_t rotation) {
  if (length == 0 || hits == 0) return false;
  if (hits >= length) return true;
  // Phase 0 is the rotated first hit. (phase * hits) % length < hits spreads
  // the hits as evenly as the grid allows: 3 over 8 is x..x..x.
  const uint32_t phase = (step % length + length - rotation % length) % length;
  return (phase * hits) % length < hits;
}

// --- Settings ----------------------------------------------------------------

void Arp::setSettings(const Settings& in) {
  const Settings s = sanitized(in);
  const bool reshaped = s.pattern != s_.pattern || s.octaves != s_.octaves;
  const bool unlatched = s_.latch && !s.latch;
  s_ = s;
  if (unlatched) {
    // Latched keys let go; fingers still down stay in the chord.
    for (int i = count_ - 1; i >= 0; --i)
      if (!physical_[sorted_[size_t(i)]]) {
        eraseKey(sorted_, order_, count_, physical_, sorted_[size_t(i)]);
        permSize_ = 0;
      }
  }
  if (reshaped) {
    index_ = 0;
    drunk_ = -1;
    permSize_ = 0;
  }
}

// --- Keys --------------------------------------------------------------------

void Arp::keyDown(uint8_t note, float velocity) {
  if (note > 127) return;
  // Latch with no finger down: this press starts a new chord, so the old one goes.
  if (s_.latch && fresh_ && count_ > 0) {
    count_ = 0;
    permSize_ = 0;
  }
  vel_[note] = unit(velocity, 1.f);
  fresh_ = false;
  if (indexOf(sorted_, count_, note) >= 0) {  // already in the chord: velocity only
    physical_[note] = true;
    return;
  }
  // A full chord gives up its oldest key, so the newest press always sounds.
  if (count_ >= kMaxKeys) eraseKey(sorted_, order_, count_, physical_, order_[0]);
  const bool wasEmpty = count_ == 0;
  insertKey(sorted_, order_, count_, note);
  physical_[note] = true;
  permSize_ = 0;
  if (wasEmpty) restart();  // a new chord starts from its first note
}

void Arp::keyUp(uint8_t note) {
  if (note > 127 || !physical_[note]) return;
  physical_[note] = false;
  if (!s_.latch && eraseKey(sorted_, order_, count_, physical_, note)) permSize_ = 0;
  fresh_ = physicalCount(sorted_, count_, physical_) == 0;
}

void Arp::releaseAll() {
  physical_.fill(false);
  fresh_ = true;
  if (!s_.latch && count_ > 0) {
    count_ = 0;
    permSize_ = 0;
  }
}

void Arp::clear() {
  physical_.fill(false);
  count_ = 0;
  fresh_ = true;
  restart();
}

int Arp::keyCount() const { return count_; }

bool Arp::held(uint8_t note) const { return note <= 127 && indexOf(sorted_, count_, note) >= 0; }

// --- Playback ----------------------------------------------------------------

void Arp::restart() {
  index_ = 0;
  rhythmStep_ = 0;
  drunk_ = -1;
  permSize_ = 0;
}

Step Arp::next() {
  Step out;
  if (count_ == 0) return out;  // nothing held: a rest (the first key restarts the pattern)

  const Settings& s = s_;
  const uint32_t step = rhythmStep_ % s.length;
  rhythmStep_ = (step + 1) % s.length;
  if (!rhythmHit(step, s.hits, s.length, s.rotation)) return out;

  // The rotated first hit anchors the rhythm: chance never drops it and accent never softens it.
  const bool anchor = step == uint32_t(s.rotation % s.length);
  if (!anchor && !roll(rng_, s.chance)) return out;
  const float gain = anchor ? 1.f : 1.f - s.accent;

  if (s.pattern == Pattern::Chord) {
    // Every held note at once; the whole chord climbs one octave per pass.
    int octaves = 0;
    while (octaves < s.octaves && sorted_[0] + period_ * octaves <= 127) ++octaves;
    const int octave = int(index_ % uint32_t(octaves));
    index_ = uint32_t((octave + 1) % octaves);
    for (int k = 0; k < count_ && out.count < kMaxChord; ++k) {
      const uint8_t root = sorted_[size_t(k)];
      const int note = root + period_ * octave;
      if (note > 127) break;  // sorted ascending: the rest are higher still
      out.notes[size_t(out.count)] = uint8_t(note);
      out.velocity[size_t(out.count)] = vel_[root] * gain;
      ++out.count;
    }
  } else {
    const KeyList& base = s.pattern == Pattern::Order ? order_ : sorted_;
    NoteList list{};
    const int n = buildList(base, count_, s.octaves, period_, list);
    const int cycle = cycleLength(s.pattern, n);
    // index_ counts steps through the cycle; wrapping it here keeps it valid
    // when the chord grew or shrank since the last note.
    const int k = int(index_ % uint32_t(cycle));
    int at = 0;
    switch (s.pattern) {
      case Pattern::Random:
        at = int(xorshift(rng_) % uint32_t(n));
        break;
      case Pattern::Shuffle:
        if (permSize_ != n) {  // the chord or settings changed: deal a new riff
          deal(perm_, n, rng_);
          permSize_ = n;
        }
        at = perm_[size_t(k)];
        break;
      case Pattern::Drunk:
        drunk_ = drunkStep(drunk_, n, rng_);
        at = drunk_;
        break;
      default:
        at = listPosition(s.pattern, k, n);
        break;
    }
    index_ = uint32_t((k + 1) % cycle);

    const uint8_t entry = list[size_t(at)];
    const uint8_t root = base[size_t(entry & 15)];
    out.count = 1;
    out.notes[0] = uint8_t(root + period_ * (entry >> 4));
    out.velocity[0] = vel_[root] * gain;
  }

  if (s.ratchet > 1 && roll(rng_, s.ratchetChance)) out.ratchet = s.ratchet;
  return out;
}

}  // namespace alembic::arp
