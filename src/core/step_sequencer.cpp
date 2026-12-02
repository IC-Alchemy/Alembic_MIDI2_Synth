// Step sequencer and arpeggiator for one part: see step_sequencer.h.
#include "core/step_sequencer.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "core/intonation.h"

namespace alembic::seq {

namespace {

constexpr LaneSpec kSpecs[kLanes] = {
    {"gate", "Gate", 0, 1, 0, LaneKind::Toggle},
    {"note", "Note", 0, float(kNoteDegrees), 0, LaneKind::Stepped},
    {"velocity", "Velocity", 0, 1, 0.8f, LaneKind::Continuous},
    {"octave", "Octave", -float(kOctaveRange), float(kOctaveRange), 0, LaneKind::Stepped},
    {"filter", "Filter", 0, 1, 0.5f, LaneKind::Continuous},
    {"modA", "Mod A", 0, 1, 0, LaneKind::Continuous},
    {"modB", "Mod B", 0, 1, 0, LaneKind::Continuous},
    {"modC", "Mod C", 0, 1, 0, LaneKind::Continuous},
    {"modD", "Mod D", 0, 1, 0, LaneKind::Continuous},
};

constexpr const char* kModeKeys[] = {"off", "sequencer", "arpeggiator"};
constexpr const char* kModeNames[] = {"Off", "Sequencer", "Arpeggiator"};
constexpr const char* kKeysKeys[] = {"play", "transpose", "trigger"};
constexpr const char* kKeysNames[] = {"Play", "Transpose", "Trigger"};
constexpr const char* kRateNames[] = {"1/4", "1/8.", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
constexpr double kRateSteps[] = {1.0, 4.0 / 3.0, 2.0, 3.0, 4.0, 6.0, 8.0};

float clampLane(const LaneSpec& spec, float v) {
  if (!std::isfinite(v)) v = spec.def;
  v = std::clamp(v, spec.min, spec.max);
  if (spec.kind == LaneKind::Toggle) return v > 0.5f ? 1.f : 0.f;
  if (spec.kind == LaneKind::Stepped) return std::round(v);
  return v;
}

uint32_t xorshift(uint32_t& s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}

float unit(uint32_t& s) { return float(xorshift(s) >> 8) / float(1u << 24); }

// An integer member clamped into [lo, hi] before it is converted.
int intIn(const Json& j, int def, int lo, int hi) {
  const double v = j.asNumber(def);
  if (!std::isfinite(v)) return def;
  return int(std::clamp(v, double(lo), double(hi)));
}

std::array<float, kValues> neutralValues() {
  std::array<float, kValues> v{};
  for (int i = 0; i < kValues; ++i) v[size_t(i)] = kSpecs[kFirstValueLane + i].def;
  return v;
}

}  // namespace

const LaneSpec& laneSpec(Lane lane) { return laneSpec(int(lane)); }
const LaneSpec& laneSpec(int lane) { return kSpecs[std::clamp(lane, 0, kLanes - 1)]; }

const char* modeName(Mode m) { return kModeNames[std::clamp(int(m), 0, int(Mode::Count) - 1)]; }
const char* keysName(Keys k) { return kKeysNames[std::clamp(int(k), 0, int(Keys::Count) - 1)]; }
const char* rateName(Rate r) { return kRateNames[std::clamp(int(r), 0, kRateCount - 1)]; }
double stepsPerBeat(Rate r) { return kRateSteps[std::clamp(int(r), 0, kRateCount - 1)]; }

// --- Settings ------------------------------------------------------------------------

Settings neutral() {
  Settings s;
  for (int i = 0; i < kLanes; ++i) s.lanes[size_t(i)].v.fill(kSpecs[i].def);
  return s;
}

Settings starter() {
  Settings s = neutral();
  s.mode = Mode::Sequencer;
  // Gates and notes over 16 steps; filter over 7 and Mod A over 5, so the tone
  // drifts against the phrase; the octave lifts one step in every 12.
  const float gates[16] = {1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1};
  const float notes[16] = {0, 0, 4, 2, 0, 7, 0, 4, 2, 0, 9, 0, 7, 4, 0, 2};
  const float vels[16] = {1, .6f, .75f, .65f, .9f, .7f, .6f, .8f, 1, .6f, .75f, .6f, .9f, .7f, .65f, .8f};
  for (int i = 0; i < 16; ++i) {
    s.lane(Lane::Gate).v[size_t(i)] = gates[i];
    s.lane(Lane::Note).v[size_t(i)] = notes[i];
    s.lane(Lane::Velocity).v[size_t(i)] = vels[i];
  }
  const float filter[7] = {0.5f, 0.72f, 0.4f, 0.85f, 0.55f, 0.3f, 0.65f};
  for (int i = 0; i < 7; ++i) s.lane(Lane::Filter).v[size_t(i)] = filter[i];
  s.lane(Lane::Filter).length = 7;
  for (int i = 0; i < 5; ++i) s.lane(Lane::ModA).v[size_t(i)] = float(i) / 4.f;
  s.lane(Lane::ModA).length = 5;
  s.lane(Lane::Octave).length = 12;
  s.lane(Lane::Octave).v[6] = 1;
  return s;
}

Settings sanitized(const Settings& in) {
  Settings s = in;
  if (int(s.mode) >= int(Mode::Count)) s.mode = Mode::Off;
  if (int(s.rate) >= kRateCount) s.rate = Rate::Sixteenth;
  if (int(s.keys) >= int(Keys::Count)) s.keys = Keys::Transpose;
  s.swing = std::isfinite(s.swing) ? std::clamp(s.swing, 0.f, 0.75f) : 0.f;
  s.gate = std::isfinite(s.gate) ? std::clamp(s.gate, 0.05f, 1.f) : 0.5f;
  s.octave = std::clamp(s.octave, 0, 8);
  s.transpose = std::clamp(s.transpose, -24, 24);
  for (int i = 0; i < kLanes; ++i) {
    LaneData& l = s.lanes[size_t(i)];
    l.length = uint8_t(std::clamp(int(l.length), 1, kMaxSteps));
    l.start = uint8_t(std::clamp(int(l.start), 0, int(l.length) - 1));
    l.divide = uint8_t(std::clamp(int(l.divide), 1, kMaxDivide));
    for (float& v : l.v) v = clampLane(kSpecs[i], v);
  }
  s.arp = arp::sanitized(s.arp);
  return s;
}

Json toJson(const Settings& in) {
  const Settings s = sanitized(in);
  Json j = Json::object();
  j.set("mode", kModeKeys[int(s.mode)]);
  j.set("rate", rateName(s.rate));
  j.set("swing", s.swing);
  j.set("gate", s.gate);
  j.set("octave", s.octave);
  j.set("transpose", s.transpose);
  j.set("keys", kKeysKeys[int(s.keys)]);
  Json lanes = Json::object();
  for (int i = 0; i < kLanes; ++i) {
    const LaneData& l = s.lanes[size_t(i)];
    Json lane = Json::object();
    lane.set("length", int(l.length));
    if (l.start) lane.set("start", int(l.start));
    if (l.divide != 1) lane.set("divide", int(l.divide));
    // Steps up to the loop end, and past it only as far as anything non-default.
    int last = int(l.length);
    for (int k = int(l.length); k < kMaxSteps; ++k)
      if (l.v[size_t(k)] != kSpecs[i].def) last = k + 1;
    Json steps = Json::array();
    for (int k = 0; k < last; ++k) steps.push(Json(std::round(double(l.v[size_t(k)]) * 1e6) / 1e6));
    lane.set("steps", std::move(steps));
    lanes.set(kSpecs[i].key, std::move(lane));
  }
  j.set("lanes", std::move(lanes));
  Json a = Json::object();
  a.set("pattern", arp::patternName(s.arp.pattern));
  a.set("octaves", int(s.arp.octaves));
  a.set("latch", s.arp.latch);
  a.set("hits", int(s.arp.hits));
  a.set("length", int(s.arp.length));
  a.set("rotation", int(s.arp.rotation));
  a.set("accent", s.arp.accent);
  a.set("chance", s.arp.chance);
  a.set("ratchet", int(s.arp.ratchet));
  a.set("ratchetChance", s.arp.ratchetChance);
  j.set("arp", std::move(a));
  return j;
}

Settings fromJson(const Json& j) {
  Settings s = neutral();
  if (!j.isObject()) return s;
  const std::string mode = j["mode"].asString("off");
  for (int i = 0; i < int(Mode::Count); ++i)
    if (mode == kModeKeys[i]) s.mode = Mode(i);
  const std::string rate = j["rate"].asString("1/16");
  for (int i = 0; i < kRateCount; ++i)
    if (rate == kRateNames[i]) s.rate = Rate(i);
  s.swing = float(j["swing"].asNumber(0));
  s.gate = float(j["gate"].asNumber(0.5));
  s.octave = intIn(j["octave"], 3, 0, 8);
  s.transpose = intIn(j["transpose"], 0, -24, 24);
  const std::string keys = j["keys"].asString("transpose");
  for (int i = 0; i < int(Keys::Count); ++i)
    if (keys == kKeysKeys[i]) s.keys = Keys(i);
  const Json& lanes = j["lanes"];
  for (int i = 0; i < kLanes; ++i) {
    const Json& lane = lanes[kSpecs[i].key];
    if (!lane.isObject()) continue;
    LaneData& l = s.lanes[size_t(i)];
    l.length = uint8_t(intIn(lane["length"], kDefaultSteps, 1, kMaxSteps));
    l.start = uint8_t(intIn(lane["start"], 0, 0, kMaxSteps - 1));
    l.divide = uint8_t(intIn(lane["divide"], 1, 1, kMaxDivide));
    const auto& steps = lane["steps"].items();
    for (size_t k = 0; k < steps.size() && k < size_t(kMaxSteps); ++k)
      l.v[k] = float(steps[k].asNumber(kSpecs[i].def));
  }
  const Json& a = j["arp"];
  if (a.isObject()) {
    const std::string pattern = a["pattern"].asString("Up");
    for (int i = 0; i < arp::kPatternCount; ++i)
      if (pattern == arp::patternName(arp::Pattern(i))) s.arp.pattern = arp::Pattern(i);
    s.arp.octaves = uint8_t(intIn(a["octaves"], 1, 1, arp::kMaxOctaves));
    s.arp.latch = a["latch"].asBool(false);
    s.arp.hits = uint8_t(intIn(a["hits"], 8, 0, arp::kMaxRhythm));
    s.arp.length = uint8_t(intIn(a["length"], 8, 1, arp::kMaxRhythm));
    s.arp.rotation = uint8_t(intIn(a["rotation"], 0, 0, arp::kMaxRhythm - 1));
    s.arp.accent = float(a["accent"].asNumber(0));
    s.arp.chance = float(a["chance"].asNumber(1));
    s.arp.ratchet = uint8_t(intIn(a["ratchet"], 1, 1, arp::kMaxRatchet));
    s.arp.ratchetChance = float(a["ratchetChance"].asNumber(1));
  }
  return sanitized(s);
}

void clearLane(Settings& s, Lane lane) {
  if (int(lane) >= kLanes) return;
  s.lane(lane).v.fill(kSpecs[int(lane)].def);
}

void randomizeLane(Settings& s, Lane lane, float depth, uint32_t seed) {
  if (int(lane) >= kLanes) return;
  const LaneSpec& spec = kSpecs[int(lane)];
  LaneData& l = s.lane(lane);
  depth = std::clamp(depth, 0.f, 1.f);
  uint32_t rng = seed ? seed * 2654435761u + 1u : 0x9E3779B9u;
  for (int k = 0; k < int(l.length); ++k) {
    float& v = l.v[size_t(k)];
    const float r = unit(rng);
    if (spec.kind == LaneKind::Toggle) {
      if (unit(rng) < depth) v = r < 0.5f ? 1.f : 0.f;
      continue;
    }
    const float target = spec.min + r * (spec.max - spec.min);
    v = clampLane(spec, v + (target - v) * depth);
  }
}

int cursorAt(const LaneData& lane, int64_t k) {
  const int length = std::clamp(int(lane.length), 1, kMaxSteps);
  const int start = std::clamp(int(lane.start), 0, length - 1);
  const int64_t span = length - start;
  const int64_t divide = std::max(1, int(lane.divide));
  // Floor division and modulo, so steps before zero wrap the same way.
  int64_t q = k / divide;
  if (k % divide != 0 && k < 0) --q;
  int64_t m = q % span;
  if (m < 0) m += span;
  return start + int(m);
}

// --- Scales ---------------------------------------------------------------------------

int ScaleMap::offset(int degree) const {
  const int n = std::clamp(count, 1, int(steps.size()));
  int oct = degree >= 0 ? degree / n : -((-degree + n - 1) / n);
  const int idx = degree - oct * n;
  return oct * period + steps[size_t(idx)];
}

ScaleMap chromaticScale() {
  ScaleMap m;
  m.period = 12;
  m.tonic = 60;
  m.count = 12;
  for (int i = 0; i < 12; ++i) m.steps[size_t(i)] = int16_t(i);
  return m;
}

ScaleMap majorScale() {
  ScaleMap m;
  m.period = 12;
  m.tonic = 60;
  m.count = 7;
  const int16_t major[7] = {0, 2, 4, 5, 7, 9, 11};
  for (int i = 0; i < 7; ++i) m.steps[size_t(i)] = major[i];
  return m;
}

ScaleMap scaleMap(const intonation::Setting& setting) {
  const intonation::Setting s = intonation::sanitize(setting);
  const intonation::TuningInfo t = intonation::tuningInfo(s.tuningId);
  ScaleMap m;
  m.period = std::clamp(t.degrees, 1, 64);
  m.tonic = std::clamp(intonation::tonicNote(s), 0, 127);
  const std::vector<int> degrees = intonation::scaleDegrees(s);
  m.count = 0;
  for (int d : degrees) {
    if (m.count >= int(m.steps.size())) break;
    if (d < 0 || d >= m.period) continue;
    m.steps[size_t(m.count++)] = int16_t(d);
  }
  if (m.count == 0) return chromaticScale();
  return m;
}

// --- Generator --------------------------------------------------------------------------

Generator::Generator() { live_ = neutralValues(); }

void Generator::setSettings(const Settings& in) {
  const Settings s = sanitized(in);
  if (s.mode != s_.mode) {
    // Keys held before the switch went to voices (or the old mode): start clean.
    flushPending_ = true;
    keyCount_ = 0;
    arp_.clear();
  }
  arp_.setSettings(s.arp);
  s_ = s;
  if (s_.mode == Mode::Off) live_ = neutralValues();
}

bool Generator::capturesKeys() const {
  return s_.mode == Mode::Arpeggiator || (s_.mode == Mode::Sequencer && s_.keys != Keys::Play);
}

void Generator::keyDown(uint8_t note, float velocity) {
  note = uint8_t(std::min<int>(note, 127));
  // A fresh press starts the lanes (and the arp) from their first step on the next grid step.
  if (keyCount_ == 0 && ((s_.mode == Mode::Sequencer && s_.keys == Keys::Trigger) ||
                         (s_.mode == Mode::Arpeggiator && !arp_.held(note))))
    restartPending_ = true;
  for (int i = 0; i < keyCount_; ++i)
    if (keys_[size_t(i)] == note) {
      std::move(keys_.begin() + i + 1, keys_.begin() + keyCount_, keys_.begin() + i);
      --keyCount_;
      break;
    }
  if (keyCount_ == int(keys_.size())) {
    std::move(keys_.begin() + 1, keys_.end(), keys_.begin());
    --keyCount_;
  }
  keys_[size_t(keyCount_++)] = note;
  arp_.keyDown(note, std::clamp(velocity, 0.f, 1.f));
}

void Generator::keyUp(uint8_t note) {
  for (int i = 0; i < keyCount_; ++i)
    if (keys_[size_t(i)] == note) {
      std::move(keys_.begin() + i + 1, keys_.begin() + keyCount_, keys_.begin() + i);
      --keyCount_;
      break;
    }
  arp_.keyUp(note);
}

void Generator::releaseKeys() {
  keyCount_ = 0;
  arp_.releaseAll();
}

void Generator::clearKeys() {
  keyCount_ = 0;
  arp_.clear();
}

void Generator::reset() {
  qCount_ = 0;
  sounding_.fill(0);
  keyCount_ = 0;
  arp_.clear();
  arp_.restart();
  cursors_.fill(0);
  live_ = neutralValues();
  lastStep_ = -1;
  origin_ = 0;
  restartPending_ = false;
  haveLast_ = false;
  flushPending_ = false;
}

int Generator::rootNote() const {
  if (s_.mode == Mode::Sequencer && s_.keys != Keys::Play && keyCount_ > 0) return keys_[size_t(keyCount_ - 1)];
  return scale_.tonic + (s_.octave - 4) * scale_.period + s_.transpose;
}

void Generator::schedule(const Pending& p) {
  if (qCount_ == kMaxPending) {
    if (p.on) return;  // a note that can't be scheduled is skipped, never its note-off
    int last = -1;
    for (int i = qCount_ - 1; i >= 0 && last < 0; --i)
      if (q_[size_t(i)].on) last = i;
    if (last < 0) return;
    std::move(q_.begin() + last + 1, q_.begin() + qCount_, q_.begin() + last);
    --qCount_;
  }
  // Sorted by time; at equal times note-offs go first so a repeated note restarts cleanly.
  int at = qCount_;
  while (at > 0) {
    const Pending& prev = q_[size_t(at - 1)];
    if (prev.time < p.time || (prev.time == p.time && (!prev.on || p.on))) break;
    --at;
  }
  std::move_backward(q_.begin() + at, q_.begin() + qCount_, q_.begin() + qCount_ + 1);
  q_[size_t(at)] = p;
  ++qCount_;
}

void Generator::scheduleNote(int note, float velocity, double t, double len, int ratchet,
                             const std::array<float, kValues>& values) {
  if (note < 0 || note > 127) return;
  ratchet = std::clamp(ratchet, 1, arp::kMaxRatchet);
  const double sub = len / double(ratchet);
  const double hold = std::max(1e-4, double(s_.gate) * sub);
  for (int i = 0; i < ratchet; ++i) {
    if (++serial_ == 0) ++serial_;
    Pending on;
    on.time = t + double(i) * sub;
    on.on = true;
    on.note = uint8_t(note);
    on.serial = serial_;
    on.velocity = std::clamp(velocity, 0.01f, 1.f);
    on.values = values;
    schedule(on);
    Pending off = on;
    off.on = false;
    off.time = on.time + hold;
    schedule(off);
  }
}

void Generator::playStep(int64_t k, double t, double len) {
  lastStep_ = k;
  if (restartPending_) {
    origin_ = k;
    restartPending_ = false;
  }
  for (int i = 0; i < kLanes; ++i) cursors_[size_t(i)] = cursorAt(s_.lanes[size_t(i)], k - origin_);
  const auto value = [&](Lane l) { return s_.lane(l).v[size_t(cursors_[size_t(l)])]; };
  for (int i = 0; i < kValues; ++i) live_[size_t(i)] = value(Lane(kFirstValueLane + i));
  const int octave = int(std::lround(value(Lane::Octave))) * scale_.period;
  const float laneVelocity = std::clamp(value(Lane::Velocity), 0.f, 1.f);
  if (s_.mode == Mode::Sequencer) {
    if (value(Lane::Gate) <= 0.5f || (s_.keys == Keys::Trigger && keyCount_ == 0)) return;
    const int degree = int(std::lround(value(Lane::Note)));
    scheduleNote(rootNote() + scale_.offset(degree) + octave, laneVelocity, t, len, 1, live_);
  } else if (s_.mode == Mode::Arpeggiator) {
    const arp::Step step = arp_.next();
    for (int i = 0; i < step.count && i < arp::kMaxChord; ++i)
      scheduleNote(int(step.notes[size_t(i)]) + octave, step.velocity[size_t(i)] * laneVelocity, t, len, step.ratchet,
                   live_);
  }
}

int Generator::emitDue(double limit, NoteEvent* out, int n, int max) {
  int done = 0;
  while (done < qCount_ && n + 2 <= max) {
    const Pending& p = q_[size_t(done)];
    if (!(p.time < limit)) break;
    if (p.on) {
      if (sounding_[p.note]) {  // still sounding from an earlier step: end it first
        out[n++] = NoteEvent{false, p.note, 0.f, p.values};
        sounding_[p.note] = 0;
      }
      out[n++] = NoteEvent{true, p.note, p.velocity, p.values};
      sounding_[p.note] = p.serial;
    } else if (sounding_[p.note] == p.serial) {
      out[n++] = NoteEvent{false, p.note, 0.f, p.values};
      sounding_[p.note] = 0;
    }
    ++done;
  }
  if (done) {
    std::move(q_.begin() + done, q_.begin() + qCount_, q_.begin());
    qCount_ -= done;
  }
  return n;
}

int Generator::flush(NoteEvent* out, int max) {
  int n = 0;
  qCount_ = 0;
  for (int note = 0; note < 128; ++note) {
    if (!sounding_[size_t(note)]) continue;
    if (n == max) {  // no room: the rest end on the next call
      flushPending_ = true;
      return n;
    }
    NoteEvent e;
    e.on = false;
    e.note = uint8_t(note);
    out[n++] = e;
    sounding_[size_t(note)] = 0;
  }
  return n;
}

int Generator::advance(double from, double to, bool running, NoteEvent* out, int max) {
  int n = 0;
  const bool silent = !running || s_.mode == Mode::Off;
  const bool jumped = haveLast_ && std::fabs(from - lastTo_) > 1e-6;
  if (flushPending_ || silent || jumped) {
    flushPending_ = false;
    n = flush(out, max);  // sets flushPending_ again if the buffer was too short
  }
  haveLast_ = true;
  lastTo_ = to;
  if (silent || !(to > from)) return n;
  const double len = 1.0 / stepsPerBeat(s_.rate);
  const double swing = double(s_.swing) * len;
  const int64_t k0 = int64_t(std::floor(from / len)) - 1;
  const int64_t k1 = int64_t(std::floor(to / len));
  for (int64_t k = k0; k <= k1; ++k) {
    const double t = double(k) * len + ((k & 1) ? swing : 0.0);
    if (!(t >= from && t < to)) continue;
    n = emitDue(t, out, n, max);
    // Swing lengthens even steps and shortens odd ones: ratchets and gates fit the real step.
    playStep(k, t, (k & 1) ? len - swing : len + swing);
  }
  return emitDue(to, out, n, max);
}

}  // namespace alembic::seq
