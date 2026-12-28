#include "core/engine.h"
#include "core/midi_clip_player.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>

#include "rpdspx86/transport.h"

namespace alembic {

namespace {
constexpr int kPpqn = 96;
constexpr float kQuietLevel = 1e-4f;  // -80 dBFS
constexpr int kQuietBlocks = 24;
constexpr float kParamSmooth = 0.35f;  // per block, ~1.5 ms
// An audio-rate source (an oscillator) on a modulation input would average to about zero over a
// block, so it is followed in steps of this many samples (12 kHz at 48 kHz) instead.
constexpr int kAudioModStep = 4;
constexpr int kAnyInput = -1, kMissingInput = -2;

uint32_t nowMicros() {
  using namespace std::chrono;
  return uint32_t(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

inline float lanePseudoRandom(uint32_t serial) {
  uint32_t x = serial * 0x9E3779B9u + 0x7F4A7C15u;
  x ^= x >> 16;
  x *= 0x85EBCA6Bu;
  x ^= x >> 13;
  return float(x) / 2147483648.f - 1.f;
}
}  // namespace

// --- Plan ------------------------------------------------------------------------

struct Instance {
  std::string id;
  std::string partId;
  const ModuleDef* def = nullptr;
  Rate rate = Rate::Voice;
  int part = 0, firstLane = 0, lanes = 1;
  int outCount = 0;
  std::vector<std::unique_ptr<ModuleDsp>> dsp;
  std::vector<float> out;
  float* outPtr(int lane, int port) { return out.data() + (size_t(lane) * size_t(outCount) + size_t(port)) * kBlock; }
  int laneEnd() const { return firstLane + lanes; }
  bool ownsLane(int lane) const { return lane >= firstLane && lane < laneEnd(); }
  // Live views for the UI, written by the audio thread every few blocks.
  std::array<std::atomic<float>, kMaxPorts> outMean{};   // focus lane (or the global instance)
  std::array<std::atomic<float>, kMaxPorts> outPeak{};   // peak |x| of the same
  std::unique_ptr<std::atomic<float>[]> laneMean;        // lanes x outCount block means
  std::array<std::atomic<float>, kMaxParams> paramNorm{}; // effective normalised value; NaN = not modulated
  // The "cutoff" parameter per lane, effective value in its natural units (the MIDI monitor's voice table).
  int cutoffParam = -1;
  std::unique_ptr<std::atomic<float>[]> laneCutoff;
  void initViews() {
    const size_t n = size_t(lanes) * size_t(std::max(1, outCount));
    laneMean.reset(new std::atomic<float>[n]);
    for (size_t i = 0; i < n; ++i) laneMean[i].store(0.f, std::memory_order_relaxed);
    cutoffParam = def ? def->paramIndex("cutoff") : -1;
    if (cutoffParam >= 0) {
      laneCutoff.reset(new std::atomic<float>[size_t(lanes)]);
      for (int i = 0; i < lanes; ++i) laneCutoff[size_t(i)].store(0.f, std::memory_order_relaxed);
    }
    for (auto& v : outMean) v.store(0.f, std::memory_order_relaxed);
    for (auto& v : outPeak) v.store(0.f, std::memory_order_relaxed);
    clearParamViews();
  }
  void clearParamViews() {
    for (auto& v : paramNorm) v.store(std::numeric_limits<float>::quiet_NaN(), std::memory_order_relaxed);
  }
};

struct Source {
  Instance* inst = nullptr;
  int port = 0;
};

struct NodeMod {
  Source src;
  int param = 0;
  float depth = 0;
  int input = -1;  // Index of the parameter's virtual input.
};

struct Node {
  std::shared_ptr<Instance> inst;
  bool voice = true;
  int nIn = 0, nOut = 0, nParam = 0;
  std::array<Source, kMaxPorts> src{};
  std::array<Normal, kMaxPorts> normal{};
  std::array<bool, kMaxPorts> voiceTaps{};
  std::array<std::atomic<float>, kMaxPorts + kMaxParams> inputAmount{};
  std::array<std::atomic<float>, kMaxPorts> outputAmount{};
  std::unique_ptr<std::atomic<float>[]> target{new std::atomic<float>[kMaxParams]};      // natural value
  std::unique_ptr<std::atomic<float>[]> targetNorm{new std::atomic<float>[kMaxParams]};  // same, normalised
  std::array<float, kMaxParams> norm{};
  std::array<float, kMaxParams> natural{};
  std::array<bool, kMaxParams> continuous{};
  bool primed = false;
  std::vector<NodeMod> mods;
  std::array<bool, kMaxParams> modded{};  // has at least one route
  std::array<std::array<float, kBlock>, kMaxPorts> scratch{};
};

struct PartPlan {
  std::string id, sourceName;
  std::atomic<int> inputSource{kAnyInput};
  int routedInputSource = kAnyInput;  // audio-thread snapshot for the current block
  int firstLane = 0, lanes = 1;
  int group = 0, channel = 0;
  VoiceMode mode = VoiceMode::Poly;
  float glide = 0, bendRange = 2;
  bool usesPatchBend = true;
  bool firmPressure = false;
  bool hasVoiceTaps = false;
  uint64_t idHash = 0;     // the Note In id, hashed for the audio thread
  seq::Settings seq = seq::neutral();
  uint64_t seqVersion = 0; // the sequencer edits this plan includes
};

struct Plan {
  uint64_t serial = 0;
  uint64_t patchLoad = 0;  // carried by edits made before the new patch reaches audio
  int lanes = 1;
  int partCount = 0;
  std::array<PartPlan, Patch::kMaxNoteIns> parts;
  float glide = 0, tempo = 120;
  std::array<float, kMacroCount> macros{};
  std::vector<std::unique_ptr<Node>> nodes;
  std::map<std::string, int> index;
  // Stereo buffers owned by instances. Final Output alone, or Outputs in patch order.
  std::vector<std::array<const float*, 2>> outputs;
  std::vector<std::shared_ptr<Instance>> instances;
};

// --- Lane ------------------------------------------------------------------------

struct Engine::Lane {
  int index = 0, part = 0;
  bool active = false, gate = false, held = false, sustained = false;
  bool triggered = false, retrig = false, pendingOff = false, detached = false, needsReset = false;
  int note = 60;
  MidiAddress address;
  uint64_t order = 0;
  uint32_t serial = 0;
  float velocity = 0, relVel = 0;
  float pnBend = 0;          // -1..1
  float pitchOverride = -1;  // absolute semitones, < 0 = none
  float pressure = 0;
  bool hasPolyPressure = false;
  float timbre = 0.5f;
  bool hasNoteTimbre = false;
  float mod = 0, volume = 1, pan = 0, random = 0;
  PerNoteValues perNote;
  float strikePitch = 60;    // the pitch per-note bend is measured from
  float pitchTarget = 0, pressTarget = -1, timbreTarget = -1;
  rpdspx86::LinearSmoother pitchS, pressS, timbreS;
  std::array<float, kBlock> pitchBuf{}, pressBuf{}, timbreBuf{}, gateBuf{}, velBuf{};
  int quiet = 0;
  double releasedAt = 0;
  std::array<float, seq::kValues> seq{0.5f, 0, 0, 0, 0};  // sequencer values of the note it plays
  LaneInfo info;
};

// --- Construction / control thread ------------------------------------------------

Engine::Engine() {
  for (int i = 0; i < kMaxLanes; ++i) {
    lanes_.push_back(std::make_unique<Lane>());
    lanes_.back()->index = i;
  }
  ones_.fill(1.f);
  for (int n = 0; n < 128; ++n) tune_[size_t(n)] = tuneWanted_[size_t(n)] = float(n);
  for (auto& s : seqs_) s = std::make_unique<SeqState>();
  for (auto& m : seqMail_) m = std::make_unique<SeqMail>();
  for (auto& part : seqCursorView_)
    for (auto& c : part) c.store(-1, std::memory_order_relaxed);
  scaleWanted_ = scaleMail_ = seq::chromaticScale();
  knobs_.reset(0.f, 0.02f);
  for (auto& b : macroPicked_) b.store(true);
  prepare(48000, 4096);
}

Engine::~Engine() = default;

void Engine::prepare(float sampleRate, int maxFrames) {
  sampleRate_ = sampleRate > 1000 ? sampleRate : 48000;
  maxFrames_ = std::max(kBlock, maxFrames);
  pending_.store(nullptr);
  cur_ = nullptr;
  plans_.clear();
  activeSerial_.store(0);
  masterMeterFrames_ = 0;
  masterMeter_.reset();
  for (auto& l : lanes_) {
    l->pitchS.prepare(sampleRate_, 2.f);
    l->pressS.prepare(sampleRate_, 8.f);
    l->timbreS.prepare(sampleRate_, 8.f);
    l->active = l->gate = false;
  }
  rpdspx86::transport::configure(kPpqn, sampleRate_);
  perfBudget_ = 0;
  loadPatch(patch_);
}

void Engine::loadPatch(const Patch& patch) {
  seqWanted_.clear();  // edits to the old patch's sequencers
  patch_ = patch;
  patch_.sanitize();
  auto plan = compile(patch_, plans_.empty() ? nullptr : plans_.back().get());
  plan->patchLoad = ++patchLoad_;
  publish(std::move(plan));
}

void Engine::commit() {
  patch_.sanitize();
  auto plan = compile(patch_, plans_.empty() ? nullptr : plans_.back().get());
  plan->patchLoad = patchLoad_;
  publish(std::move(plan));
}

int Engine::resolveInputSource(const std::string& name) const {
  if (name.empty()) return kAnyInput;
  for (const auto& input : inputSources_)
    if (input.first == name) return input.second;
  return kMissingInput;
}

void Engine::setInputSources(const std::vector<std::pair<std::string, uint16_t>>& connected) {
  inputSources_ = connected;
  // Update the active and pending plans without replacing their DSP or parameters.
  for (const auto& plan : plans_)
    for (int i = 0; i < plan->partCount; ++i) {
      auto& part = plan->parts[size_t(i)];
      part.inputSource.store(resolveInputSource(part.sourceName), std::memory_order_relaxed);
    }
}

bool Engine::noteInSourceMissing(const std::string& noteInId) const {
  const auto* noteIn = patch_.find(noteInId);
  return noteIn && noteIn->type == "io.note" && resolveInputSource(noteIn->source) == kMissingInput;
}

void Engine::publish(std::shared_ptr<Plan> plan) {
  plan->serial = nextSerial_++;
  Plan* raw = plan.get();
  plans_.push_back(std::move(plan));
  pending_.store(raw, std::memory_order_release);
  collectGarbage();
}

void Engine::collectGarbage() {
  const uint64_t active = activeSerial_.load(std::memory_order_acquire);
  while (plans_.size() > 1 && plans_.front()->serial < active) plans_.pop_front();
  flushNoteTable();
  flushSequencers();
}

void Engine::setNoteTable(const std::array<float, 128>& semis) {
  tuneWanted_ = semis;
  tunePending_ = true;
  flushNoteTable();
}

void Engine::flushNoteTable() {
  // The mailbox is free once the audio thread has taken the last table; if
  // not, collectGarbage() tries again.
  if (!tunePending_ || tuneReady_.load(std::memory_order_acquire)) return;
  tuneMail_ = tuneWanted_;
  tunePending_ = false;
  tuneReady_.store(true, std::memory_order_release);
}

namespace {
uint64_t idHashOf(const std::string& id) { return uint64_t(std::hash<std::string>{}(id)) | 1u; }
const std::array<float, seq::kValues> kNeutralSeq{0.5f, 0, 0, 0, 0};
}  // namespace

void Engine::setSequencer(const std::string& noteInId, const seq::Settings& settings) {
  const seq::Settings s = seq::sanitized(settings);
  patch_.sequencers[noteInId] = s;
  seqWanted_[noteInId] = {s, ++seqVersion_};
  flushSequencers();
}

void Engine::setSequencerScale(const seq::ScaleMap& map) {
  scaleWanted_ = map;
  scalePending_ = true;
  flushSequencers();
}

void Engine::flushSequencers() {
  if (scalePending_ && !scaleReady_.load(std::memory_order_acquire)) {
    scaleMail_ = scaleWanted_;
    scalePending_ = false;
    scaleReady_.store(true, std::memory_order_release);
  }
  for (auto it = seqWanted_.begin(); it != seqWanted_.end();) {
    const uint64_t id = idHashOf(it->first);
    // One letter per part in flight, so a newer edit never lands before an older one.
    bool inFlight = false;
    SeqMail* free = nullptr;
    for (auto& m : seqMail_) {
      if (m->ready.load(std::memory_order_acquire)) inFlight = inFlight || m->id == id;
      else if (!free) free = m.get();
    }
    if (inFlight || !free) {
      ++it;
      continue;
    }
    free->id = id;
    free->settings = it->second.first;
    free->version = it->second.second;
    free->patchLoad = patchLoad_;
    free->ready.store(true, std::memory_order_release);
    it = seqWanted_.erase(it);
  }
}

int Engine::partIndexOf(const std::string& noteInId) const {
  const auto ids = patch_.noteIns();
  for (size_t i = 0; i < ids.size(); ++i)
    if (ids[i] == noteInId) return int(i);
  return -1;
}

int Engine::seqCursor(int part, int lane) const {
  if (part < 0 || part >= Patch::kMaxNoteIns || lane < 0 || lane >= seq::kLanes) return -1;
  return seqCursorView_[size_t(part)][size_t(lane)].load(std::memory_order_relaxed);
}

int64_t Engine::seqStep(int part) const {
  if (part < 0 || part >= Patch::kMaxNoteIns) return -1;
  return seqStepView_[size_t(part)].load(std::memory_order_relaxed);
}

std::shared_ptr<Plan> Engine::compile(const Patch& p, const Plan* previous) {
  auto plan = std::make_shared<Plan>();
  plan->lanes = 0;
  std::map<std::string, int> partIndexes;
  const auto& noteDef = *findModule("io.note");
  const int glide = noteDef.paramIndex("glide"), bend = noteDef.paramIndex("bend");
  const int pcurve = noteDef.paramIndex("pcurve");
  for (const auto& config : p.partLayout()) {
    if (!config.lanes) break;
    auto& part = plan->parts[size_t(plan->partCount)];
    part.bendRange = p.bendRange;
    if (config.noteIn) {
      part.id = config.noteIn->id;
      part.sourceName = config.noteIn->source;
      part.glide = config.noteIn->param(noteDef, glide);
      part.firmPressure = config.noteIn->param(noteDef, pcurve) > 0.5f;
      const float bendOverride = config.noteIn->param(noteDef, bend);
      part.usesPatchBend = bendOverride <= 0.f;
      if (!part.usesPatchBend) part.bendRange = bendOverride;
    }
    part.inputSource.store(resolveInputSource(part.sourceName), std::memory_order_relaxed);
    part.idHash = idHashOf(part.id);
    part.seqVersion = seqVersion_;
    if (const auto it = p.sequencers.find(part.id); !part.id.empty() && it != p.sequencers.end()) part.seq = it->second;
    part.firstLane = config.firstLane;
    part.lanes = config.lanes;
    part.mode = config.mode;
    part.group = config.group;
    part.channel = config.channel;
    plan->lanes += part.lanes;
    partIndexes.emplace(part.id, plan->partCount++);
  }
  plan->glide = p.glide;
  plan->tempo = p.tempo;
  plan->macros = p.macros;

  // Instances, reused from the previous plan where possible.
  std::map<std::string, std::shared_ptr<Instance>> byId;
  const auto* final = p.finalOutput();
  for (const auto& m : p.modules) {
    const ModuleDef* d = findModule(m.type);
    if (!d) continue;
    const Rate rate = p.rateOf(m);
    const int partIndex = partIndexes.at(p.partOf(m));
    const auto& part = plan->parts[size_t(partIndex)];
    const int firstLane = rate == Rate::Voice ? part.firstLane : 0;
    const int lanes = rate == Rate::Voice ? part.lanes : 1;
    std::shared_ptr<Instance> inst;
    if (previous) {
      for (const auto& old : previous->instances)
        if (old->id == m.id && old->def == d && old->rate == rate && old->lanes == lanes &&
            old->firstLane == firstLane && old->part == partIndex && old->partId == part.id) inst = old;
    }
    if (!inst) {
      inst = std::make_shared<Instance>();
      inst->id = m.id;
      inst->def = d;
      inst->rate = rate;
      inst->partId = part.id;
      inst->part = partIndex;
      inst->firstLane = firstLane;
      inst->lanes = lanes;
      inst->outCount = int(d->outputs.size());
      inst->out.assign(size_t(lanes) * size_t(std::max(1, inst->outCount)) * kBlock, 0.f);
      inst->initViews();
      for (int i = 0; i < lanes; ++i) {
        auto dsp = d->make();
        dsp->prepare(sampleRate_);
        dsp->reset();
        inst->dsp.push_back(std::move(dsp));
      }
    } else {
      inst->clearParamViews();  // routes may have gone; the audio thread re-marks the modulated ones
    }
    byId[m.id] = inst;
    if (final ? &m == final : m.type == "io.out")
      plan->outputs.push_back({inst->outPtr(0, 0), inst->outPtr(0, 1)});
    plan->instances.push_back(inst);
  }

  // Processing order: Kahn's algorithm over cables and modulation routes; a
  // cycle is broken at the earliest module in patch order.
  const size_t n = p.modules.size();
  std::map<std::string, size_t> pos;
  for (size_t i = 0; i < n; ++i) pos[p.modules[i].id] = i;
  std::vector<std::vector<size_t>> outs(n);
  std::vector<int> indeg(n, 0);
  auto addEdge = [&](const std::string& a, const std::string& b) {
    if (a == b || !pos.count(a) || !pos.count(b)) return;
    outs[pos[a]].push_back(pos[b]);
    ++indeg[pos[b]];
  };
  for (const auto& c : p.cables) addEdge(c.from.module, c.to.module);
  for (const auto& r : p.mods) addEdge(r.from.module, r.to.module);
  std::vector<size_t> order;
  std::vector<bool> done(n, false);
  while (order.size() < n) {
    size_t pick = n;
    for (size_t i = 0; i < n; ++i)
      if (!done[i] && indeg[i] == 0) {
        pick = i;
        break;
      }
    if (pick == n)
      for (size_t i = 0; i < n; ++i)
        if (!done[i]) {
          pick = i;
          break;
        }
    done[pick] = true;
    order.push_back(pick);
    for (size_t o : outs[pick]) --indeg[o];
  }

  for (size_t oi : order) {
    const PatchModule& m = p.modules[oi];
    auto it = byId.find(m.id);
    if (it == byId.end()) continue;
    auto node = std::make_unique<Node>();
    node->inst = it->second;
    const ModuleDef* d = node->inst->def;
    node->voice = node->inst->rate == Rate::Voice;
    node->nIn = d->dspInputCount();
    node->nOut = int(d->outputs.size());
    node->nParam = int(d->params.size());
    for (int k = 0; k < node->nIn; ++k) node->normal[size_t(k)] = d->inputs[size_t(k)].normal;
    for (size_t k = 0; k < d->inputs.size(); ++k) {
      const auto& port = d->inputs[k];
      node->inputAmount[k].store(port.kind == PortKind::Audio ? 1.f : m.portAmount(port.key, true));
    }
    for (size_t k = 0; k < d->outputs.size(); ++k) {
      const auto& port = d->outputs[k];
      node->outputAmount[k].store(port.kind == PortKind::Audio ? 1.f : m.portAmount(port.key, false));
    }
    for (int i = 0; i < kMaxParams; ++i) {
      const bool has = i < node->nParam;
      const float v = has ? m.param(*d, i) : 0.f;
      node->target[i].store(v);
      node->targetNorm[i].store(has ? d->params[size_t(i)].toNorm(v) : 0.f);
      node->natural[size_t(i)] = v;
      node->norm[size_t(i)] = has ? d->params[size_t(i)].toNorm(v) : 0.f;
      node->continuous[size_t(i)] = has && (d->params[size_t(i)].curve == Curve::Linear || d->params[size_t(i)].curve == Curve::Exp);
    }
    plan->index[m.id] = int(plan->nodes.size());
    plan->nodes.push_back(std::move(node));
  }

  // Wire cables, modulation and voice taps.
  for (const auto& c : p.cables) {
    auto a = byId.find(c.from.module);
    auto bi = plan->index.find(c.to.module);
    if (a == byId.end() || bi == plan->index.end()) continue;
    Node& b = *plan->nodes[size_t(bi->second)];
    const int op = a->second->def->outputIndex(c.from.port);
    const int ip = b.inst->def->inputIndex(c.to.port);
    if (op < 0 || ip < 0) continue;
    const Source src{a->second.get(), op};
    const int pi = b.inst->def->inputs[size_t(ip)].paramIndex;
    if (pi >= 0) {
      b.mods.push_back(NodeMod{src, pi, 1.f, ip});
      b.modded[size_t(pi)] = true;
      continue;
    }
    b.src[size_t(ip)] = src;
    const Instance& source = *a->second;
    if (source.rate == Rate::Voice &&
        (!b.voice || (source.part != b.inst->part && source.def->outputs[size_t(op)].kind == PortKind::Audio))) {
      plan->nodes[size_t(plan->index.at(c.from.module))]->voiceTaps[size_t(op)] = true;
      plan->parts[size_t(source.part)].hasVoiceTaps = true;
    }
  }
  for (const auto& r : p.mods) {
    auto a = byId.find(r.from.module);
    auto bi = plan->index.find(r.to.module);
    if (a == byId.end() || bi == plan->index.end()) continue;
    Node& b = *plan->nodes[size_t(bi->second)];
    const int op = a->second->def->outputIndex(r.from.port);
    const int pi = b.inst->def->paramIndex(r.to.port);
    if (op < 0 || pi < 0) continue;
    const int ip = b.inst->def->inputIndex(paramPortKey(r.to.port));
    b.mods.push_back(NodeMod{Source{a->second.get(), op}, pi, r.depth, ip});
    b.modded[size_t(pi)] = true;
  }
  return plan;
}

bool Engine::setParam(const std::string& moduleId, const std::string& key, float value) {
  PatchModule* m = patch_.find(moduleId);
  if (!m) return false;
  const ModuleDef* d = findModule(m->type);
  const int i = d ? d->paramIndex(key) : -1;
  if (i < 0) return false;
  const auto& spec = d->params[size_t(i)];
  value = spec.clampValue(value);
  if (m->type == "io.note") {
    if (value != m->param(*d, i)) {
      m->params[key] = value;
      commit();
    }
    return true;
  }
  m->params[key] = value;
  if (!plans_.empty()) {
    Plan& plan = *plans_.back();
    auto it = plan.index.find(moduleId);
    if (it != plan.index.end()) {
      Node& node = *plan.nodes[size_t(it->second)];
      node.targetNorm[i].store(spec.toNorm(value), std::memory_order_relaxed);
      node.target[i].store(value, std::memory_order_release);
    }
  }
  return true;
}

float Engine::param(const std::string& moduleId, const std::string& key) const {
  const PatchModule* m = patch_.find(moduleId);
  const ModuleDef* d = m ? findModule(m->type) : nullptr;
  const int i = d ? d->paramIndex(key) : -1;
  return i < 0 ? 0.f : m->param(*d, i);
}

bool Engine::setPortAmount(const std::string& moduleId, const std::string& key, bool input, float amount) {
  PatchModule* m = patch_.find(moduleId);
  const ModuleDef* d = m ? findModule(m->type) : nullptr;
  if (!d) return false;
  const int i = input ? d->inputIndex(key) : d->outputIndex(key);
  const auto& ports = input ? d->inputs : d->outputs;
  if (i < 0 || ports[size_t(i)].kind == PortKind::Audio) return false;
  amount = clampPortAmount(amount);
  auto& amounts = input ? m->inputAmounts : m->outputAmounts;
  amounts[key] = amount;
  if (!plans_.empty()) {
    Plan& plan = *plans_.back();
    auto it = plan.index.find(moduleId);
    if (it != plan.index.end()) {
      Node& node = *plan.nodes[size_t(it->second)];
      if (node.inst->def == d) {
        auto& target = input ? node.inputAmount[size_t(i)] : node.outputAmount[size_t(i)];
        target.store(amount, std::memory_order_relaxed);
      }
    }
  }
  return true;
}

float Engine::readout(const std::string& moduleId, int index) const {
  const Instance* inst = viewInstance(moduleId);
  return !inst || inst->dsp.empty() ? 0.f : inst->dsp[0]->readout(index);
}

StereoPeaks Engine::mixerPeaks(const std::string& moduleId, int channel) const {
  const Instance* inst = viewInstance(moduleId);
  return !inst || inst->dsp.empty() ? StereoPeaks{} : inst->dsp[0]->mixerPeaks(channel);
}

void Engine::setMasterGain(float linear) {
  if (std::isfinite(linear)) masterGain_.store(std::clamp(linear, 0.f, 4.f), std::memory_order_relaxed);
}

void Engine::setMasterPan(float pan) {
  if (std::isfinite(pan)) masterPan_.store(std::clamp(pan, -1.f, 1.f), std::memory_order_relaxed);
}

const Instance* Engine::viewInstance(const std::string& moduleId) const {
  if (plans_.empty()) return nullptr;
  const Plan& plan = *plans_.back();
  auto it = plan.index.find(moduleId);
  return it == plan.index.end() ? nullptr : plan.nodes[size_t(it->second)]->inst.get();
}

float Engine::outputMean(const std::string& moduleId, int port) const {
  const Instance* i = viewInstance(moduleId);
  return (i && port >= 0 && port < i->outCount) ? i->outMean[size_t(port)].load(std::memory_order_relaxed) : 0.f;
}

float Engine::outputPeak(const std::string& moduleId, int port) const {
  const Instance* i = viewInstance(moduleId);
  return (i && port >= 0 && port < i->outCount) ? i->outPeak[size_t(port)].load(std::memory_order_relaxed) : 0.f;
}

float Engine::laneOutput(const std::string& moduleId, int port, int lane) const {
  const Instance* i = viewInstance(moduleId);
  if (!i || port < 0 || port >= i->outCount) return 0.f;
  if (i->rate == Rate::Voice && !i->ownsLane(lane)) return 0.f;
  const int l = i->rate == Rate::Voice ? lane - i->firstLane : 0;
  return i->laneMean[size_t(l) * size_t(i->outCount) + size_t(port)].load(std::memory_order_relaxed);
}

bool Engine::laneOwnedBy(const std::string& moduleId, int lane) const {
  const Instance* i = viewInstance(moduleId);
  return i && (i->rate == Rate::Global || i->ownsLane(lane));
}

float Engine::laneCutoff(const std::string& moduleId, int lane) const {
  const Instance* i = viewInstance(moduleId);
  if (!i || !i->laneCutoff) return std::numeric_limits<float>::quiet_NaN();
  if (i->rate == Rate::Voice && !i->ownsLane(lane)) return std::numeric_limits<float>::quiet_NaN();
  const int l = i->rate == Rate::Voice ? lane - i->firstLane : 0;
  return i->laneCutoff[size_t(l)].load(std::memory_order_relaxed);
}

Engine::VoiceView Engine::voiceView(int lane) const {
  VoiceView v;
  if (lane < 0 || lane >= kMaxLanes) return v;
  const VoiceSlot& s = voiceViews_[size_t(lane)];
  const uint32_t bits = s.bits.load(std::memory_order_relaxed);
  v.active = (bits & 1u) != 0;
  v.gate = (bits & 2u) != 0;
  v.note = int((bits >> 8) & 0x7F);
  v.channel = int((bits >> 16) & 0xF);
  v.part = int((bits >> 20) & 0xFF);
  v.velocity = s.velocity.load(std::memory_order_relaxed);
  v.pressure = s.pressure.load(std::memory_order_relaxed);
  return v;
}

size_t Engine::copyScope(float* out, size_t n) const {
  n = std::min(n, kScopeSize);
  const uint32_t w = scopeWrite_.load(std::memory_order_acquire);
  for (size_t i = 0; i < n; ++i)
    out[i] = scope_[(w - uint32_t(n) + uint32_t(i)) & uint32_t(kScopeSize - 1)].load(std::memory_order_relaxed);
  return n;
}

float Engine::paramModulated(const std::string& moduleId, int paramIndex) const {
  const Instance* i = viewInstance(moduleId);
  if (!i || paramIndex < 0 || paramIndex >= kMaxParams) return std::numeric_limits<float>::quiet_NaN();
  return i->paramNorm[size_t(paramIndex)].load(std::memory_order_relaxed);
}

bool Engine::noteHeld(int note) const {
  if (note < 0 || note > 127) return false;
  return (heldNotes_[size_t(note >> 6)].load(std::memory_order_relaxed) >> (note & 63)) & 1u;
}

Engine::LaneView Engine::laneView(int lane) const {
  const Lane& l = *lanes_[size_t(std::clamp(lane, 0, kMaxLanes - 1))];
  return LaneView{l.active, l.gate, l.note, l.pitchBuf[0], l.pressBuf[0], l.timbreBuf[0], l.velocity};
}

// --- Audio thread -----------------------------------------------------------------------

void Engine::activatePlan(Plan& plan) {
  const Plan* previous = cur_;
  const bool fresh = !previous || plan.patchLoad != previous->patchLoad;
  std::array<bool, Patch::kMaxNoteIns> resetVoices{};
  std::array<bool, Patch::kMaxNoteIns> newPart{};
  // Read everything needed from `previous` before publishing the new serial: once
  // published, the control thread may free the previous plan.
  std::array<bool, Patch::kMaxNoteIns> bendChanged{};
  for (int i = 0; i < std::max(partCount_, plan.partCount); ++i) {
    auto& next = plan.parts[size_t(i)];
    const auto* old = previous && i < partCount_ ? &previous->parts[size_t(i)] : nullptr;
    bendChanged[size_t(i)] = !old || next.bendRange != old->bendRange || next.usesPatchBend != old->usesPatchBend;
    const bool exists = i < plan.partCount;
    const bool samePart = exists && old && (old->id == next.id || (partCount_ == 1 && plan.partCount == 1));
    const bool sameFilter = samePart && old->channel == next.channel && old->group == next.group &&
                            old->sourceName == next.sourceName;
    next.routedInputSource = sameFilter ? old->routedInputSource : next.inputSource.load(std::memory_order_relaxed);
    const bool keep = sameFilter && old->mode == next.mode &&
                      old->firstLane == next.firstLane && old->lanes == next.lanes;
    if (!keep && i < partCount_) allNotesOff(parts_[size_t(i)], true);
    resetVoices[size_t(i)] = !keep;
    newPart[size_t(i)] = exists && !samePart && (previous || i >= partCount_);
    Part& part = parts_[size_t(i)];
    if (newPart[size_t(i)]) {
      part = {};
      for (auto& word : perNoteReceived_[size_t(i)]) word.store(0, std::memory_order_relaxed);
      part.mpeOn = mpeProfileOn_;
      part.mpeConfigValue = mpeProfileOn_ ? 15u << 25 : 0;
    } else if (samePart && !sameFilter) {
      part.chBend.fill(0);
      part.chPressure.fill(0);
      part.chTimbre.fill(0);
      part.chTimbreSet.fill(false);
      part.rpnMsb.fill(0);
      part.rpnLsb.fill(0);
      part.bankMsb.fill(0);
      part.bankLsb.fill(0);
      setBendRange(part, next.bendRange);
      part.mpeBendRange = 48.f;
      part.mpeBendRangeValue = 48u << 25;
      part.global.modWheel = part.global.breath = part.global.sustain = 0;
      part.global.channelPressure = part.global.pitchBendSemis = 0;
      part.global.expression = 1;
    }
  }

  cur_ = &plan;
  activeSerial_.store(plan.serial, std::memory_order_release);
  laneCount_ = plan.lanes;
  for (int i = 0; i < plan.partCount; ++i) {
    const auto& config = plan.parts[size_t(i)];
    Part& part = parts_[size_t(i)];
    part.index = i;
    part.firstLane = config.firstLane;
    part.laneEnd = config.firstLane + config.lanes;
    part.mode = config.mode;
    part.allChannels = config.channel == 0;
    part.glide = config.glide > 0.f ? config.glide : plan.glide;
    part.firmPressure = config.firmPressure;
    if (fresh || newPart[size_t(i)] || bendChanged[size_t(i)]) setBendRange(part, config.bendRange);
    for (int l = part.firstLane; l < part.laneEnd; ++l) lanes_[size_t(l)]->part = i;
    if (resetVoices[size_t(i)] && part.mode == VoiceMode::Drone)
      startLane(*lanes_[size_t(part.firstLane)], {}, 48, 0.8f, false, false, -1);
  }
  partCount_ = plan.partCount;
  for (int i = 0; i < plan.partCount; ++i) {
    SeqState& st = *seqs_[size_t(i)];
    const auto& config = plan.parts[size_t(i)];
    if (newPart[size_t(i)] || st.id != config.idHash || resetVoices[size_t(i)]) {
      st.gen.reset();
      st.id = config.idHash;
      st.version = 0;
      st.captures = false;
    }
    applySequencer(i, config.seq, config.seqVersion);
  }
  for (int i = plan.partCount; i < Patch::kMaxNoteIns; ++i)
    for (auto& c : seqCursorView_[size_t(i)]) c.store(-1, std::memory_order_relaxed);
  mpeView_.store(parts_[0].mpe(), std::memory_order_relaxed);
  if (fresh) {
    macros_ = plan.macros;
    for (size_t i = 0; i < macros_.size(); ++i) macroValues_[i] = fromUnit(macros_[i]);
    knobsDirty_ = true;
    tempoView_.store(plan.tempo, std::memory_order_relaxed);
  }
}

void Engine::process(float* left, float* right, int frames, MidiClipPlayer* clip) {
  const uint32_t t0 = nowMicros();
  const uint32_t budget = uint32_t(double(frames) / sampleRate_ * 1e6);
  if (budget != perfBudget_) {
    perfBudget_ = budget;
    perf_.prepare(budget);
  }
  perf_.beginBlock(t0);

  if (tuneReady_.load(std::memory_order_acquire)) {
    tune_ = tuneMail_;
    tuneReady_.store(false, std::memory_order_release);
  }
  if (Plan* p = pending_.exchange(nullptr, std::memory_order_acq_rel)) activatePlan(*p);
  if (scaleReady_.load(std::memory_order_acquire)) {
    for (auto& st : seqs_) st->gen.setScale(scaleMail_);
    scaleReady_.store(false, std::memory_order_release);
  }
  for (auto& m : seqMail_) {
    if (!m->ready.load(std::memory_order_acquire)) continue;
    for (int i = 0; cur_ && m->patchLoad == cur_->patchLoad && i < partCount_; ++i)
      if (cur_->parts[size_t(i)].idHash == m->id) applySequencer(i, m->settings, m->version);
    m->ready.store(false, std::memory_order_release);
  }

  int done = 0;
  while (done < frames) {
    const int n = std::min(kBlock, frames - done);
    if (cur_) {
      processBlock(*cur_, left + done, right + done, n, clip);
    } else {
      std::fill(left + done, left + done + n, 0.f);
      std::fill(right + done, right + done + n, 0.f);
    }
    done += n;
  }

  perf_.endBlock(nowMicros());
  if (budget > 0) {
    cpuLoad_.store(perf_.averageTicks() / float(budget), std::memory_order_relaxed);
    cpuPeak_.store(float(perf_.worstTicks()) / float(budget), std::memory_order_relaxed);
  }
  overruns_.store(perf_.overrunCount(), std::memory_order_relaxed);
}

void Engine::processBlock(Plan& plan, float* left, float* right, int frames, MidiClipPlayer* clip) {
  Command c;
  while (commands_.pop(c)) handleCommand(c);
  for (int i = 0; i < partCount_; ++i) {
    auto& config = plan.parts[size_t(i)];
    const int resolved = config.inputSource.load(std::memory_order_relaxed);
    if (resolved == config.routedInputSource) continue;
    config.routedInputSource = resolved;
    releaseLiveInput(parts_[size_t(i)]);
    seqs_[size_t(i)]->gen.releaseKeys();  // keys held on the old input never send their note-offs here
  }
  RecordedController u;
  while (umpIn_.pop(u)) handleUmp(u.packet, u.take);
  if (clip) clip->processBlock(*this, frames);
  if (knobsDirty_) syncKnobBank();

  updateClock(frames);
  for (int i = 0; i < partCount_; ++i) runSequencer(parts_[size_t(i)], i, (blockIndex_ & 3u) == 0);
  for (int i = 0; i < partCount_; ++i) prepareLanes(parts_[size_t(i)], frames);

  for (auto& l : lanes_)
    if (l->needsReset) {
      if (l->index < laneCount_) resetLaneDsp(plan, l->index);
      l->needsReset = false;
    }

  ProcessArgs a;
  a.sampleRate = sampleRate_;
  a.frames = frames;
  static thread_local std::array<float, kBlock> junk;

  // Live views for the UI: refreshed every fourth block (about 375 Hz at 48 kHz).
  const bool viewTick = (blockIndex_ & 3u) == 0;
  int focus = -1;
  {
    uint64_t best = 0;
    bool bestGated = false;
    uint32_t gatedMask = 0, activeMask = 0;
    if (viewTick) {
      for (int i = 0; i < kMaxLanes; ++i) {
        const Lane& ln = *lanes_[size_t(i)];
        VoiceSlot& v = voiceViews_[size_t(i)];
        const bool on = i < laneCount_ && ln.active;
        v.bits.store((on ? 1u : 0u) | (on && ln.gate ? 2u : 0u) | (uint32_t(ln.note & 0x7F) << 8) |
                         (uint32_t(ln.address.channel & 0xF) << 16) | (uint32_t(ln.part & 0xFF) << 20),
                     std::memory_order_relaxed);
        v.velocity.store(ln.velocity, std::memory_order_relaxed);
        v.pressure.store(ln.info.pressure, std::memory_order_relaxed);
      }
    }
    for (int i = 0; i < laneCount_; ++i) {
      const Lane& ln = *lanes_[size_t(i)];
      if (!ln.active) continue;
      activeMask |= 1u << i;
      if (ln.gate) gatedMask |= 1u << i;
      if (focus < 0 || (ln.gate && !bestGated) || (ln.gate == bestGated && ln.order > best)) {
        focus = i;
        best = ln.order;
        bestGated = ln.gate;
      }
    }
    focusLaneView_.store(focus, std::memory_order_relaxed);
    gatedLanesView_.store(gatedMask, std::memory_order_relaxed);
    activeLanesView_.store(activeMask, std::memory_order_relaxed);
  }
  auto publishOutputs = [&](Instance& inst, int lane, bool isFocus) {
    for (int k = 0; k < inst.outCount; ++k) {
      const float* x = inst.outPtr(lane, k);
      float sum = 0, peak = 0;
      for (int i = 0; i < frames; ++i) {
        sum += x[i];
        peak = std::max(peak, std::fabs(x[i]));
      }
      const float mean = frames > 0 ? sum / float(frames) : 0.f;
      inst.laneMean[size_t(lane) * size_t(inst.outCount) + size_t(k)].store(mean, std::memory_order_relaxed);
      if (isFocus) {
        inst.outMean[size_t(k)].store(mean, std::memory_order_relaxed);
        inst.outPeak[size_t(k)].store(peak, std::memory_order_relaxed);
      }
    }
  };

  auto voiceMix = [&](const Source& source, float* mix) {
    Instance& inst = *source.inst;
    std::fill(mix, mix + frames, 0.f);
    for (int l = inst.firstLane; l < inst.laneEnd(); ++l) {
      if (!lanes_[size_t(l)]->active) continue;
      const float* x = inst.outPtr(l - inst.firstLane, source.port);
      for (int i = 0; i < frames; ++i) mix[i] += x[i];
    }
  };
  auto voiceFocus = [&](const Source& source) -> const float* {
    Instance& inst = *source.inst;
    const int lane = parts_[size_t(inst.part)].focusLane;
    return lane < 0 ? zeros_.data() : inst.outPtr(lane - inst.firstLane, source.port);
  };
  auto audioSource = [](const Source& source) {
    return source.inst->def->outputs[size_t(source.port)].kind == PortKind::Audio;
  };

  std::array<float, kMaxLanes> tapPeaks{};
  std::array<float, kBlock> modMix;
  for (auto& np : plan.nodes) {
    Node& nd = *np;
    Instance& inst = *nd.inst;
    const ModuleDef& d = *inst.def;
    const Part& part = parts_[size_t(inst.part)];
    a.global = &part.global;

    // Use the same port amounts for all lanes in this block.
    std::array<float, kMaxPorts + kMaxParams> inputAmount;
    std::array<float, kMaxPorts> outputAmount;
    for (size_t k = 0; k < d.inputs.size(); ++k)
      inputAmount[k] = nd.inputAmount[k].load(std::memory_order_relaxed);
    for (int k = 0; k < nd.nOut; ++k)
      outputAmount[k] = nd.outputAmount[k].load(std::memory_order_relaxed);

    // Smoothed base parameters.
    for (int i = 0; i < nd.nParam; ++i) {
      if (nd.continuous[size_t(i)]) {
        const float tn = nd.targetNorm[i].load(std::memory_order_relaxed);
        float& cur = nd.norm[size_t(i)];
        if (!nd.primed) {
          cur = tn;
          nd.natural[size_t(i)] = nd.target[i].load(std::memory_order_relaxed);
        } else if (cur != tn) {
          const float diff = tn - cur;
          cur = std::fabs(diff) < 1e-5f ? tn : cur + diff * kParamSmooth;
          nd.natural[size_t(i)] = cur == tn ? nd.target[i].load(std::memory_order_relaxed) : d.params[size_t(i)].fromNorm(cur);
        }
      } else {
        nd.natural[size_t(i)] = nd.target[i].load(std::memory_order_relaxed);
        if (nd.modded[size_t(i)]) nd.norm[size_t(i)] = d.params[size_t(i)].toNorm(nd.natural[size_t(i)]);
      }
    }
    nd.primed = true;

    for (int k = nd.nIn; k < kMaxPorts; ++k) {
      a.in[k] = zeros_.data();
      a.connected[k] = false;
    }
    for (int k = nd.nOut; k < kMaxPorts; ++k) a.out[k] = junk.data();

    std::array<std::array<float, kMaxParams>, kBlock> modParams;
    auto prepareMods = [&](int lane) {
      // Snapshot the entire modulation timeline before rendering the destination:
      // self-routes and graph feedback must not read partially overwritten output.
      // Gates keep their edges and audio sources their waveform, so either needs a per-sample
      // timeline; every other kind contributes one block mean.
      const bool timeline = std::any_of(nd.mods.begin(), nd.mods.end(), [&](const NodeMod& m) {
        const PortKind kind = m.src.inst->def->outputs[size_t(m.src.port)].kind;
        return (kind == PortKind::Gate || kind == PortKind::Audio) &&
               m.depth * (m.input >= 0 ? inputAmount[size_t(m.input)] : 1.f) != 0.f;
      });
      const int count = timeline ? frames : 1;
      for (int n = 0; n < count; ++n) modParams[size_t(n)].fill(0.f);
      for (const auto& m : nd.mods) {
        const float depth = m.depth * (m.input >= 0 ? inputAmount[size_t(m.input)] : 1.f);
        if (depth == 0.f) continue;
        Instance& s = *m.src.inst;
        if (s.def->outputs[size_t(m.src.port)].kind == PortKind::Gate) {
          for (int n = 0; n < count; ++n) {
            float v = 0;
            if (s.rate == Rate::Global) {
              v = s.outPtr(0, m.src.port)[n];
            } else if (nd.voice) {
              v = s.part == inst.part ? s.outPtr(lane - s.firstLane, m.src.port)[n]
                                     : voiceFocus(m.src)[n];
            } else {
              // Any-voice gate, without overlap gain or release-tail dilution.
              // Keep signed/fractional socket amounts, already applied upstream.
              for (int l = s.firstLane; l < s.laneEnd(); ++l) {
                if (!lanes_[size_t(l)]->active) continue;
                const float x = s.outPtr(l - s.firstLane, m.src.port)[n];
                if (std::fabs(x) > std::fabs(v)) v = x;
              }
            }
            modParams[size_t(n)][size_t(m.param)] += depth * v;
          }
        } else if (audioSource(m.src)) {
          // Same lane choices as below, but the waveform survives: a mean per kAudioModStep.
          const float* x;
          if (s.rate == Rate::Global) {
            x = s.outPtr(0, m.src.port);
          } else if (nd.voice) {
            if (s.part == inst.part) {
              x = s.outPtr(lane - s.firstLane, m.src.port);
            } else {
              voiceMix(m.src, modMix.data());
              x = modMix.data();
            }
          } else {  // the mean over sounding lanes, sample by sample
            std::fill(modMix.begin(), modMix.begin() + frames, 0.f);
            int cnt = 0;
            for (int l = s.firstLane; l < s.laneEnd(); ++l)
              if (lanes_[size_t(l)]->active) {
                const float* y = s.outPtr(l - s.firstLane, m.src.port);
                for (int n = 0; n < frames; ++n) modMix[size_t(n)] += y[n];
                ++cnt;
              }
            if (cnt > 1)
              for (int n = 0; n < frames; ++n) modMix[size_t(n)] /= float(cnt);
            x = modMix.data();
          }
          for (int n = 0; n < count; n += kAudioModStep) {
            const int end = std::min(count, n + kAudioModStep);
            const float v = depth * blockMeanOf(x + n, end - n);
            for (int k = n; k < end; ++k) modParams[size_t(k)][size_t(m.param)] += v;
          }
        } else {
          float v = 0;
          if (s.rate == Rate::Global) {
            v = blockMeanOf(s.outPtr(0, m.src.port), frames);
          } else if (nd.voice) {
            if (s.part == inst.part) {
              v = blockMeanOf(s.outPtr(lane - s.firstLane, m.src.port), frames);
            } else {
              v = blockMeanOf(voiceFocus(m.src), frames);
            }
          } else {  // Continuous voice sources retain their mean over sounding lanes.
            int cnt = 0;
            for (int l = s.firstLane; l < s.laneEnd(); ++l)
              if (lanes_[size_t(l)]->active) {
                v += blockMeanOf(s.outPtr(l - s.firstLane, m.src.port), frames);
                ++cnt;
              }
            v = cnt ? v / float(cnt) : 0.f;
          }
          for (int n = 0; n < count; ++n) modParams[size_t(n)][size_t(m.param)] += depth * v;
        }
      }
      const bool show = viewTick && (!nd.voice || lane == part.focusLane);
      for (int n = 0; n < count;) {
        int end = n + 1;
        while (end < count && std::equal(modParams[size_t(n)].begin(),
                                        modParams[size_t(n)].begin() + nd.nParam,
                                        modParams[size_t(end)].begin())) ++end;
        // A held gate normally has one constant run; avoid repeating expensive
        // normalized-to-natural conversions for every sample of that run.
        for (int i = 0; i < nd.nParam; ++i) {
          const float acc = modParams[size_t(n)][size_t(i)];
          float& value = modParams[size_t(n)][size_t(i)];
          value = acc == 0.f ? nd.natural[size_t(i)] : d.params[size_t(i)].fromNorm(nd.norm[size_t(i)] + acc);
          if (show && end == count && nd.modded[size_t(i)]) {
            const float effective = nd.continuous[size_t(i)]
                                        ? std::clamp(nd.norm[size_t(i)] + acc, 0.f, 1.f)
                                        : d.params[size_t(i)].toNorm(value);
            inst.paramNorm[size_t(i)].store(effective, std::memory_order_relaxed);
          }
        }
        for (int j = n + 1; j < end; ++j) modParams[size_t(j)] = modParams[size_t(n)];
        n = end;
      }
      return count;
    };

    auto processLane = [&](int lane) {
      const int localLane = nd.voice ? lane - inst.firstLane : 0;
      for (int k = 0; k < nd.nIn; ++k) {
        const Source& s = nd.src[size_t(k)];
        a.connected[k] = s.inst != nullptr;
        if (!s.inst) {
          a.in[k] = nd.normal[size_t(k)] == Normal::One ? ones_.data() : zeros_.data();
          continue;
        }

        float* scratch = nd.scratch[size_t(k)].data();
        const float* signal;
        if (s.inst->rate == Rate::Global) {
          signal = s.inst->outPtr(0, s.port);
        } else if (!nd.voice || (s.inst->part != inst.part && audioSource(s))) {
          voiceMix(s, scratch);
          signal = scratch;
        } else if (s.inst->part != inst.part) {
          signal = voiceFocus(s);
        } else {
          signal = s.inst->outPtr(localLane, s.port);
        }
        const float amount = inputAmount[size_t(k)];
        if (amount != 1.f) {
          for (int i = 0; i < frames; ++i) scratch[i] = signal[i] * amount;
          signal = scratch;
        }
        a.in[k] = signal;
      }
      for (int k = 0; k < nd.nOut; ++k) a.out[k] = inst.outPtr(localLane, k);
      const int count = nd.mods.empty() ? 1 : prepareMods(lane);
      a.p = nd.mods.empty() ? nd.natural.data() : modParams[0].data();
      if (viewTick && inst.laneCutoff) {  // the Monitor page shows where the block ended
        const float* last = nd.mods.empty() ? nd.natural.data() : modParams[size_t(count - 1)].data();
        inst.laneCutoff[size_t(localLane)].store(last[inst.cutoffParam], std::memory_order_relaxed);
      }
      const Lane* voice = nd.voice ? lanes_[size_t(lane)].get() : nullptr;
      a.lane = voice ? &voice->info : nullptr;
      const auto sameParams = [&](int x, int y) {
        return std::equal(modParams[size_t(x)].begin(), modParams[size_t(x)].begin() + nd.nParam,
                          modParams[size_t(y)].begin());
      };
      int end = 1;
      while (end < count && sameParams(0, end)) ++end;
      if (end == count) {
        inst.dsp[size_t(localLane)]->process(a);
      } else {
        // Preserve full-block control windows, including self-connected inputs.
        std::array<std::array<float, kBlock>, kMaxPorts> inputs;
        for (int k = 0; k < nd.nIn; ++k) std::copy_n(a.in[k], frames, inputs[size_t(k)].data());
        for (int start = 0; start < frames;) {
          ProcessArgs span = a;
          span.blockFrames = frames;
          span.blockOffset = start;
          span.frames = end - start;
          span.p = modParams[size_t(start)].data();
          for (int k = 0; k < kMaxPorts; ++k) {
            span.blockIn[k] = k < nd.nIn ? inputs[size_t(k)].data() : a.in[k];
            span.in[k] = span.blockIn[k] + start;
            span.out[k] = a.out[k] + start;
          }
          GlobalInfo global = *a.global;
          global.beatPosition += double(start) * global.tempoBpm / (60.0 * a.sampleRate);
          if (global.lastPitchBlock) global.lastPitchBlock += start;
          if (global.anyGateBlock) global.anyGateBlock += start;
          span.global = &global;
          LaneInfo info;
          if (a.lane) {
            info = *a.lane;
            info.triggered = info.triggered && start == 0;
            if (info.pitchBlock) info.pitchBlock += start;
            if (info.pressureBlock) info.pressureBlock += start;
            if (info.timbreBlock) info.timbreBlock += start;
            span.lane = &info;
          }
          inst.dsp[size_t(localLane)]->process(span);
          start = end;
          end = start + 1;
          while (end < frames && sameParams(start, end)) ++end;
        }
      }
      const bool releasing = voice && part.mode != VoiceMode::Drone && (!voice->gate || voice->pendingOff);
      for (int k = 0; k < nd.nOut; ++k) {
        // Muting a tap must not end a still-decaying voice.
        if (releasing && nd.voiceTaps[size_t(k)]) {
          float& peak = tapPeaks[size_t(lane)];
          for (int i = 0; i < frames; ++i) peak = std::max(peak, std::fabs(a.out[k][i]));
        }
        const float amount = outputAmount[size_t(k)];
        if (amount != 1.f)
          for (int i = 0; i < frames; ++i) a.out[k][i] *= amount;
      }
      if (viewTick) publishOutputs(inst, localLane, !nd.voice || lane == part.focusLane);
    };

    if (nd.voice) {
      for (int l = inst.firstLane; l < inst.laneEnd(); ++l)
        if (lanes_[size_t(l)]->active) processLane(l);
    } else {
      processLane(0);
    }
  }

  // Master. Ramp both sides independently across one block on a control change.
  const float gain = masterMuted() ? 0.f : masterGain() * channelVolume_ * channelVolume_;
  const float pan = masterPan();
  const float targetL = gain * std::min(1.f, 1.f - pan), targetR = gain * std::min(1.f, 1.f + pan);
  const uint32_t scopeAt = scopeWrite_.load(std::memory_order_relaxed);
  if (!plan.outputs.empty()) {
    const auto& [l, r] = plan.outputs.front();
    const float stepL = (targetL - gainSmoothedL_) / float(frames);
    const float stepR = (targetR - gainSmoothedR_) / float(frames);
    const auto write = [&](int i, float sampleL, float sampleR) {
      gainSmoothedL_ += stepL;
      gainSmoothedR_ += stepR;
      left[i] = sampleL * gainSmoothedL_;
      right[i] = sampleR * gainSmoothedR_;
      masterMeter_.process(left[i], right[i]);
      scope_[(scopeAt + uint32_t(i)) & uint32_t(kScopeSize - 1)].store(0.5f * (left[i] + right[i]),
                                                                       std::memory_order_relaxed);
    };
    if (plan.outputs.size() == 1) {
      for (int i = 0; i < frames; ++i) write(i, l[i], r[i]);
    } else {
      for (int i = 0; i < frames; ++i) {
        float sumL = l[i], sumR = r[i];
        for (size_t k = 1; k < plan.outputs.size(); ++k) {
          const auto& [outL, outR] = plan.outputs[k];
          sumL += outL[i];
          sumR += outR[i];
        }
        write(i, sumL, sumR);
      }
    }
  } else {
    std::fill(left, left + frames, 0.f);
    std::fill(right, right + frames, 0.f);
    for (int i = 0; i < frames; ++i)
      scope_[(scopeAt + uint32_t(i)) & uint32_t(kScopeSize - 1)].store(0.f, std::memory_order_relaxed);
  }
  scopeWrite_.store(scopeAt + uint32_t(frames), std::memory_order_release);
  gainSmoothedL_ = targetL;
  gainSmoothedR_ = targetR;
  masterMeterFrames_ += frames;
  if (float(masterMeterFrames_) >= sampleRate_ * 0.05f) {
    masterMeter_.publish();
    masterMeterFrames_ = 0;
  }

  finishLanes(plan, tapPeaks);
  ++blockIndex_;
  blocks_.fetch_add(1, std::memory_order_relaxed);
}

float Engine::blockMeanOf(const float* x, int n) {
  float s = 0;
  for (int i = 0; i < n; ++i) s += x[i];
  return n > 0 ? s / float(n) : 0.f;
}

void Engine::prepareLanes(Part& part, int frames) {
  const Lane* newest = nullptr;
  const Lane* newestGated = nullptr;
  int active = 0;
  float maxPressure = 0;
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    Lane& l = *lanes_[size_t(i)];
    if (!l.active) continue;
    ++active;
    const float pitch = (lanePitchSemis(l) - 60.f) / 12.f;
    if (pitch != l.pitchTarget) {
      l.pitchTarget = pitch;
      l.pitchS.setTarget(pitch);
    }
    const float raw = l.hasPolyPressure ? l.pressure : channelPressure(part, l.address);
    const float press = shapePressure(part, raw);
    if (press != l.pressTarget) {
      l.pressTarget = press;
      l.pressS.setTarget(press);
    }
    const float tim = l.hasNoteTimbre ? l.timbre : channelTimbre(part, l.address);
    if (tim != l.timbreTarget) {
      l.timbreTarget = tim;
      l.timbreS.setTarget(tim);
    }
    const float g = l.gate ? 1.f : 0.f;
    for (int n = 0; n < frames; ++n) {
      l.pitchBuf[size_t(n)] = l.pitchS.next();
      l.pressBuf[size_t(n)] = l.pressS.next();
      l.timbreBuf[size_t(n)] = l.timbreS.next();
      l.gateBuf[size_t(n)] = g;
      l.velBuf[size_t(n)] = l.velocity;
    }
    if (l.retrig) l.gateBuf[0] = 0.f;
    LaneInfo& in = l.info;
    in.index = l.index;
    in.gate = l.gate;
    in.triggered = l.triggered;
    in.pitchVoct = l.pitchBuf[size_t(frames - 1)];
    in.velocity = l.velocity;
    in.releaseVelocity = l.relVel;
    in.pressure = l.pressBuf[size_t(frames - 1)];
    in.timbre = l.timbreBuf[size_t(frames - 1)];
    in.perNoteMod = l.mod;
    in.perNoteVolume = l.volume;
    if (l.address.isClip()) {
      const ClipChannel& channel = part.clipChannels[l.address.clipSlot()];
      in.perNoteVolume *= channel.volume * channel.expression;
    }
    in.perNotePan = l.pan;
    in.perNote = &l.perNote;
    in.noteBend = l.pnBend * perNoteBendRange_ + (l.pitchOverride >= 0 ? l.pitchOverride - l.strikePitch : 0.f);
    in.random = l.random;
    in.note = l.note;
    in.noteSerial = l.serial;
    in.seq = l.seq;
    in.pitchBlock = l.pitchBuf.data();
    in.pressureBlock = l.pressBuf.data();
    in.timbreBlock = l.timbreBuf.data();
    if (l.gate) {
      if (!newestGated || l.order > newestGated->order) newestGated = &l;
      maxPressure = std::max(maxPressure, in.pressure);
    }
    if (!newest || l.order > newest->order) newest = &l;
  }
  part.focusLane = newestGated ? newestGated->index : (newest ? newest->index : -1);
  part.anyGate.fill(newestGated ? 1.f : 0.f);
  if (newest) {
    part.lastPitchVoct = newest->pitchBuf[size_t(frames - 1)];
    part.lastVelocity = newest->velocity;
    std::copy(newest->pitchBuf.begin(), newest->pitchBuf.begin() + frames, part.lastPitch.begin());
  } else {
    part.lastPitch.fill(part.lastPitchVoct);
  }
  GlobalInfo& info = part.global;
  info.sampleRate = sampleRate_;
  info.blockIndex = blockIndex_;
  info.macros = macros_;
  info.pitchBendSemis = part.chBend[0] * part.bendRange;
  info.channelPressure = part.chPressure[0];
  info.activeVoices = active;
  info.lastPitchBlock = part.lastPitch.data();
  info.anyGateBlock = part.anyGate.data();
  info.lastVelocity = part.lastVelocity;
  info.maxPressure = maxPressure;
}

void Engine::finishLanes(Plan& plan, const std::array<float, kMaxLanes>& tapPeaks) {
  int active = 0;
  uint64_t held[2] = {0, 0};
  for (int i = 0; i < laneCount_; ++i) {
    Lane& l = *lanes_[size_t(i)];
    l.triggered = false;
    l.retrig = false;
    if (!l.active) continue;
    if (l.pendingOff) {
      l.pendingOff = false;
      releaseLane(l, l.relVel);
    }
    if (!l.gate && parts_[size_t(l.part)].mode != VoiceMode::Drone) {
      if (!plan.parts[size_t(l.part)].hasVoiceTaps) {
        if (samplesTotal_ - l.releasedAt > 2.0 * sampleRate_) l.active = false;
      } else {
        l.quiet = tapPeaks[size_t(i)] < kQuietLevel ? l.quiet + 1 : 0;
        if (l.quiet >= kQuietBlocks || samplesTotal_ - l.releasedAt > 60.0 * sampleRate_) l.active = false;
      }
      if (!l.active) {
        // Silence its outputs so feedback reads and late taps see nothing.
        for (const auto& inst : plan.instances)
          if (inst->rate == Rate::Voice && inst->ownsLane(i)) {
            float* out = inst->outPtr(i - inst->firstLane, 0);
            std::fill(out, out + size_t(inst->outCount) * kBlock, 0.f);
          }
      }
    }
    if (l.active) ++active;
    if (l.gate && l.note >= 0 && l.note < 128) held[l.note >> 6] |= uint64_t(1) << (l.note & 63);
  }
  activeVoices_.store(active, std::memory_order_relaxed);
  heldNotes_[0].store(held[0], std::memory_order_relaxed);
  heldNotes_[1].store(held[1], std::memory_order_relaxed);
}

void Engine::resetLaneDsp(Plan& plan, int lane) {
  for (const auto& inst : plan.instances)
    if (inst->rate == Rate::Voice && inst->ownsLane(lane)) {
      const int localLane = lane - inst->firstLane;
      inst->dsp[size_t(localLane)]->reset();
      float* out = inst->outPtr(localLane, 0);
      std::fill(out, out + size_t(inst->outCount) * kBlock, 0.f);
    }
}

void Engine::resetAllDsp(Plan& plan) {
  for (const auto& inst : plan.instances) {
    for (auto& d : inst->dsp) d->reset();
    std::fill(inst->out.begin(), inst->out.end(), 0.f);
  }
}

// --- Clock -------------------------------------------------------------------------------

void Engine::updateClock(int frames) {
  samplesTotal_ += frames;
  const double sr = sampleRate_;
  extActive_ = (samplesTotal_ - extLastSeen_) < 0.5 * sr;
  double beat;
  bool running;
  double bpm;
  double before;
  if (extActive_) {
    before = extBeat_;
    if (extRunning_) {
      extBeat_ += extBpm_ / 60.0 * frames / sr;
      const double lo = double(extClocks_) / 24.0, hi = double(extClocks_ + 1) / 24.0;
      extBeat_ = std::clamp(extBeat_, lo, hi);
    }
    beat = extBeat_;
    running = extRunning_;
    bpm = extBpm_;
  } else {
    bpm = cur_ ? std::clamp(double(tempoView_.load(std::memory_order_relaxed)), 20.0, 300.0) : 120.0;
    before = internalBeat_;
    if (internalRunning_) internalBeat_ += bpm / 60.0 * frames / sr;
    beat = internalBeat_;
    running = internalRunning_;
  }
  genFrom_ = before;
  genTo_ = beat;
  genRunning_ = running;
  for (int i = 0; i < partCount_; ++i) {
    auto& info = parts_[size_t(i)].global;
    info.beatPosition = beat;
    info.running = running;
    info.tempoBpm = float(bpm);
  }
  rpdspx86::transport::setRunning(running);
  rpdspx86::transport::publish(uint32_t(std::max(0.0, beat) * kPpqn), uint32_t(samplesTotal_ / sr * 1e6));
  beatView_.store(beat, std::memory_order_relaxed);
  runningView_.store(running, std::memory_order_relaxed);
  externalClockView_.store(extActive_, std::memory_order_relaxed);
  if (extActive_) tempoView_.store(float(extBpm_), std::memory_order_relaxed);
}

// --- Commands --------------------------------------------------------------------------

void Engine::handleCommand(const Command& c) {
  switch (c.type) {
    case CommandType::SetMacro:
      if (c.index >= 0 && c.index < kMacroCount) {
        macros_[size_t(c.index)] = std::clamp(c.value, 0.f, 1.f);
        macroValues_[size_t(c.index)] = fromUnit(macros_[size_t(c.index)]);
        knobsDirty_ = true;
      }
      break;
    case CommandType::SetMacroPage:
      page_ = std::clamp(c.index, 0, kMacroPages - 1);
      pageControlValue_ = uint32_t(page_) << 30;
      knobs_.setBank(size_t(page_));
      macroPage_.store(page_, std::memory_order_relaxed);
      break;
    case CommandType::Panic:
      for (int i = 0; i < partCount_; ++i) allNotesOff(parts_[size_t(i)], true);
      for (auto& st : seqs_) {
        st->gen.reset();
        st->captures = st->gen.capturesKeys();
      }
      if (cur_) resetAllDsp(*cur_);
      for (int i = 0; i < partCount_; ++i) {
        const Part& part = parts_[size_t(i)];
        if (part.mode == VoiceMode::Drone)
          startLane(*lanes_[size_t(part.firstLane)], {}, 48, 0.8f, false, false, -1);
      }
      break;
    case CommandType::TransportPlay:
      if (!internalRunning_) internalBeat_ = 0;
      internalRunning_ = true;
      break;
    case CommandType::TransportStop:
      internalRunning_ = false;
      break;
    case CommandType::SetMasterGain:
      setMasterGain(c.value);
      break;
    case CommandType::SetMpe:
      mpeProfileOn_ = c.index != 0;
      for (int i = 0; i < partCount_; ++i) {
        Part& part = parts_[size_t(i)];
        part.mpeOn = mpeProfileOn_;
        part.mpeConfigValue = mpeProfileOn_ ? 15u << 25 : 0;
      }
      mpeView_.store(parts_[0].mpe(), std::memory_order_relaxed);
      break;
    case CommandType::SetTempo:
      tempoView_.store(std::clamp(c.value, 20.f, 300.f), std::memory_order_relaxed);
      break;
    case CommandType::SetGlide:
      for (int i = 0; i < partCount_; ++i)
        if (cur_->parts[size_t(i)].glide == 0.f)
          parts_[size_t(i)].glide = std::clamp(c.value, 0.f, 10.f);
      break;
    case CommandType::SetBendRange:
      for (int i = 0; i < partCount_; ++i)
        if (cur_->parts[size_t(i)].usesPatchBend)
          setBendRange(parts_[size_t(i)], std::clamp(c.value, 0.f, 96.f));
      break;
    case CommandType::SetMacroCcs:
      macroCcs_ = c.index != 0;
      macroCcsView_.store(macroCcs_, std::memory_order_relaxed);
      break;
    case CommandType::SetClockFollow:
      clockFollow_ = c.index != 0;
      clockFollowView_.store(clockFollow_, std::memory_order_relaxed);
      if (!clockFollow_) {
        extActive_ = false;
        extLastSeen_ = -1e9;
      }
      break;
  }
}

void Engine::syncKnobBank() {
  // KnobBank stores one value per knob per page; load ours into it and re-arm
  // the current page so hardware knobs pick up (soft takeover) from these values.
  knobs_.reset(0.f, 0.02f);
  for (size_t b = 0; b < size_t(kMacroPages); ++b) {
    knobs_.setBank(b);  // arms page b at its stored value (0 after reset)
    for (size_t k = 0; k < 8; ++k) {
      knobs_.processKnob(k, 0.f);  // picked up at 0 ...
      knobs_.processKnob(k, macros_[b * 8 + k]);  // ... so this value is stored
    }
  }
  knobs_.setBank(size_t((page_ + 1) % kMacroPages));
  knobs_.setBank(size_t(page_));  // re-arm the visible page
  for (int i = 0; i < kMacroCount; ++i) {
    macroView_[size_t(i)].store(macros_[size_t(i)], std::memory_order_relaxed);
    macroPicked_[size_t(i)].store(i / 8 != page_, std::memory_order_relaxed);
  }
  knobsDirty_ = false;
}

// --- MIDI ---------------------------------------------------------------------------------

void Engine::handleUmp(const Ump& p, uint32_t take) {
  const uint8_t mt = umpMt(p);
  if (mt == 0x1) {
    const uint8_t st = uint8_t((p.w[0] >> 16) & 0xFF);
    if (!clockFollow_ && (st == 0xF8 || st == 0xFA || st == 0xFB || st == 0xFC || st == 0xF2)) return;
    switch (st) {
      case 0xF8: {
        const double now = samplesTotal_;
        if (extActive_ && extLastSeen_ > 0) {
          const double interval = now - extLastSeen_;
          // Clocks are drained at block boundaries; average over many to smooth that out.
          if (interval > 0) samplesSinceClock_ += (interval - samplesSinceClock_) * 0.05;
          if (samplesSinceClock_ > 0) extBpm_ = std::clamp(60.0 * sampleRate_ / (samplesSinceClock_ * 24.0), 20.0, 300.0);
        } else {
          samplesSinceClock_ = 60.0 * sampleRate_ / (extBpm_ * 24.0);
        }
        extLastSeen_ = now;
        extActive_ = true;
        if (extRunning_) ++extClocks_;
        break;
      }
      case 0xFA:
        extClocks_ = 0;
        extBeat_ = 0;
        extRunning_ = true;
        extLastSeen_ = samplesTotal_;
        break;
      case 0xFB:
        extRunning_ = true;
        break;
      case 0xFC:
        extRunning_ = false;
        internalRunning_ = false;
        break;
      case 0xF2: {
        const uint32_t pos = (p.w[0] & 0x7F) << 7 | ((p.w[0] >> 8) & 0x7F);
        extClocks_ = uint64_t(pos) * 6;
        extBeat_ = double(extClocks_) / 24.0;
        break;
      }
      default:
        break;
    }
    return;
  }
  if (mt != 0x2 && mt != 0x4) return;
  if (p.source == kSourceUi) {
    handleChannelVoice(parts_[0], p, take);
    return;
  }
  for (int i = 0; i < partCount_; ++i) {
    const auto& config = cur_->parts[size_t(i)];
    if (config.channel && config.channel != umpChannel(p) + 1) continue;
    if (config.group && config.group != umpGroup(p) + 1) continue;
    const int source = config.routedInputSource;
    if (p.source != kSourceMidiClip && source != kAnyInput && source != p.source) continue;
    if (handleChannelVoice(parts_[size_t(i)], p, take)) take = 0;
  }
  // Recording captures absolute controllers even when the current patch filters them out.
  const int op = umpStatus(p);
  if (take && mt == 0x4 && (op == kOpRegCtrl || op == kOpAsgCtrl))
    recordController(p, umpByte2(p) & 0x7F, umpByte3(p) & 0x7F, p.w[1], take);
}

bool Engine::handleChannelVoice(Part& part, const Ump& p, uint32_t take) {
  const bool clip = p.source == kSourceMidiClip;
  const MidiAddress address{umpChannel(p), clip ? int(umpGroup(p)) : -1, !clip && p.source != kSourceUi};
  if (umpMt(p) == 0x2) {  // MIDI 1.0 channel voice
    const int st = umpStatus(p), ch = umpChannel(p), d1 = umpByte2(p) & 0x7F, d2 = umpByte3(p) & 0x7F;
    switch (st) {
      case 0x9:
        if (d2 == 0) {
          if (!captureKey(part, address, d1, 0.f, false)) noteOff(part, address, d1, 0.5f);
        } else {
          const float vel = unit16(scale7To16(uint8_t(d2)));
          if (!captureKey(part, address, d1, vel, true)) noteOn(part, address, d1, vel, 0, 0);
        }
        break;
      case 0x8:
        if (!captureKey(part, address, d1, 0.f, false)) noteOff(part, address, d1, float(d2) / 127.f);
        break;
      case 0xA:
        perNoteController(part, address, d1, true, kPolyPressureIndex, scale7To32(uint8_t(d2)));
        break;
      case 0xB: controlChange(part, address, d1, float(d2) / 127.f, scale7To32(uint8_t(d2))); break;
      case 0xC: {
        if (clip || part.index != 0) break;
        EngineEvent e;
        e.channel = ch;
        e.value = d1;
        e.bank = (part.bankMsb[size_t(ch)] << 7) | part.bankLsb[size_t(ch)];
        events_.push(e);
        break;
      }
      case 0xD: channelPressure(part, address) = float(d1) / 127.f; break;
      case 0xE: {
        const int v14 = d1 | (d2 << 7);
        channelBend(part, address) = std::clamp(float(v14 - 8192) / 8192.f, -1.f, 1.f);
        break;
      }
      default:
        break;
    }
    return false;
  }

  const int op = umpStatus(p), ch = umpChannel(p), b2 = umpByte2(p), b3 = umpByte3(p);
  const uint32_t v = p.w[1];
  switch (op) {
    case kOpNoteOn: {
      const float vel = unit16(uint16_t(v >> 16));
      if (!captureKey(part, address, b2 & 0x7F, vel, true))
        noteOn(part, address, b2 & 0x7F, vel, b3, uint16_t(v & 0xFFFF));
      break;
    }
    case kOpNoteOff:
      if (!captureKey(part, address, b2 & 0x7F, 0.f, false))
        noteOff(part, address, b2 & 0x7F, unit16(uint16_t(v >> 16)));
      break;
    case kOpPolyPressure: perNoteController(part, address, b2 & 0x7F, true, kPolyPressureIndex, v); break;
    case kOpPerNoteBend: perNoteController(part, address, b2 & 0x7F, true, kPerNoteBendIndex, v); break;
    case kOpRegPerNoteCtrl: perNoteController(part, address, b2 & 0x7F, true, b3, v); break;
    case kOpAsgPerNoteCtrl: perNoteController(part, address, b2 & 0x7F, false, b3, v); break;
    case kOpPerNoteMgmt: {
      const int note = b2 & 0x7F;
      for (int i = part.firstLane; i < part.laneEnd; ++i) {
        Lane& l = *lanes_[size_t(i)];
        if (!l.active || l.note != note || l.address != address) continue;
        if (b3 & 0x02) l.detached = true;
        if (b3 & 0x01) {
          l.pnBend = 0;
          l.pitchOverride = -1;
          l.hasPolyPressure = false;
          l.hasNoteTimbre = false;
          l.mod = 0;
          l.volume = 1;
          l.pan = 0;
          l.perNote.clear();
        }
      }
      if (b3 & 0x01) {
        for (EarlyPerNote& e : part.early)
          if (e.note == note && e.address == address) e.note = -1;
      }
      break;
    }
    case kOpControlChange: controlChange(part, address, b2 & 0x7F, unit32(v), v); break;
    case kOpRegCtrl:
    case kOpRelRegCtrl: {
      if (clip && op == kOpRelRegCtrl) break;
      uint32_t value = v;
      const bool relative = op == kOpRelRegCtrl;
      if (registeredController(part, address, b2 & 0x7F, b3 & 0x7F, value, relative) || !relative) {
        recordController(p, b2 & 0x7F, b3 & 0x7F, value, take);
        return true;
      }
      break;
    }
    case kOpAsgCtrl:
    case kOpRelAsgCtrl: {
      const bool relative = op == kOpRelAsgCtrl;
      if (part.index != 0 || (clip && (relative || (b2 & 0x7F) != 1))) break;
      int bank = b2 & 0x7F, index = b3 & 0x7F;
      uint32_t value = v;
      if (assignableController(bank, index, value, relative) || !relative) {
        recordController(p, bank, index, value, take);
        return true;
      }
      break;
    }
    case kOpProgramChange: {
      if (clip || part.index != 0) break;
      EngineEvent e;
      e.channel = ch;
      e.value = int(v >> 24) & 0x7F;
      e.bank = (b3 & 0x01) ? int(((v >> 8) & 0x7F) << 7 | (v & 0x7F)) : -1;
      events_.push(e);
      break;
    }
    case kOpChannelPressure: channelPressure(part, address) = unit32(v); break;
    case kOpPitchBend: channelBend(part, address) = std::clamp(bipolar32(v), -1.f, 1.f); break;
    default: break;
  }
  return false;
}

float Engine::lanePitchSemis(const Lane& l) const {
  const Part& part = parts_[size_t(l.part)];
  float semis = l.pitchOverride >= 0 ? l.pitchOverride : (l.note >= 0 && l.note < 128 ? tune_[size_t(l.note)] : float(l.note));
  semis += l.pnBend * perNoteBendRange_;
  if (l.address.isClip()) {
    const ClipChannel& channel = part.clipChannels[l.address.clipSlot()];
    const float range = channel.bendRange >= 0 ? channel.bendRange : cur_->parts[size_t(l.part)].bendRange;
    semis += channel.bend * range;
  } else {
    if (part.mpe() && l.address.channel != 0)
      semis += part.chBend[size_t(l.address.channel)] * part.mpeBendRange;
    semis += part.chBend[0] * part.bendRange;
  }
  return semis;
}

float& Engine::channelPressure(Part& part, MidiAddress address) {
  if (address.isClip()) return part.clipChannels[address.clipSlot()].pressure;
  return part.chPressure[size_t(part.mpe() ? address.channel : 0)];
}

float Engine::channelTimbre(const Part& part, MidiAddress address) {
  if (address.isClip()) return part.clipChannels[address.clipSlot()].timbre;
  const size_t slot = size_t(part.mpe() ? address.channel : 0);
  return part.chTimbreSet[slot] ? part.chTimbre[slot] : 0.5f;
}

float& Engine::channelBend(Part& part, MidiAddress address) {
  if (address.isClip()) return part.clipChannels[address.clipSlot()].bend;
  return part.chBend[size_t(part.mpe() ? address.channel : 0)];
}

void Engine::startLane(Lane& l, MidiAddress address, int note, float vel, bool retrigger,
                       bool glide, float pitchOverride) {
  Part& part = parts_[size_t(l.part)];
  if (!l.active) l.needsReset = true;
  const bool wasActive = l.active;
  l.active = true;
  l.gate = true;
  l.held = true;
  l.sustained = false;
  l.triggered = true;
  l.retrig = retrigger;
  l.pendingOff = false;
  l.detached = false;
  l.note = note;
  l.address = address;
  l.velocity = vel;
  l.relVel = 0;
  l.order = ++startCounter_;
  l.serial = ++noteSerial_;
  l.pnBend = 0;
  l.pitchOverride = pitchOverride;
  l.hasPolyPressure = false;
  l.pressure = 0;
  l.hasNoteTimbre = false;
  l.mod = 0;
  l.volume = 1;
  l.pan = 0;
  l.perNote.clear();
  takeEarlyPerNote(part, l);
  l.strikePitch = l.pitchOverride >= 0 ? l.pitchOverride : float(l.note);
  l.random = lanePseudoRandom(l.serial);
  l.seq = part.seqStamp;
  l.quiet = 0;
  const float pitch = (lanePitchSemis(l) - 60.f) / 12.f;
  l.pitchTarget = pitch;
  if (glide && part.glide > 0.f) {
    if (!wasActive) l.pitchS.reset(part.lastPitchVoct);
    l.pitchS.setRampMilliseconds(part.glide * 1000.f);
    l.pitchS.setTarget(pitch);
  } else {
    l.pitchS.setRampMilliseconds(2.f);
    if (!wasActive) l.pitchS.reset(pitch);
    else l.pitchS.setTarget(pitch);
  }
  if (!wasActive) {
    l.pressTarget = shapePressure(part, channelPressure(part, address));
    l.pressS.reset(l.pressTarget);
    l.timbreTarget = l.hasNoteTimbre ? l.timbre : channelTimbre(part, address);
    l.timbreS.reset(l.timbreTarget);
  }
  part.lastVelocity = vel;
}

int Engine::allocateLane(const Part& part, MidiAddress address, int note) {
  // 1. The same note still sounding on this channel: retrigger it.
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    const Lane& l = *lanes_[size_t(i)];
    if (l.active && l.note == note && l.address == address) return i;
  }
  // 2. A free lane (the one free longest, so release tails are not cut).
  int best = -1;
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    const Lane& l = *lanes_[size_t(i)];
    if (!l.active && (best < 0 || l.order < lanes_[size_t(best)]->order)) best = i;
  }
  if (best >= 0) return best;
  // 3. The oldest released lane.
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    const Lane& l = *lanes_[size_t(i)];
    if (!l.gate && (best < 0 || l.releasedAt < lanes_[size_t(best)]->releasedAt)) best = i;
  }
  if (best >= 0) return best;
  // 4. Steal the oldest held note.
  best = part.firstLane;
  for (int i = part.firstLane + 1; i < part.laneEnd; ++i)
    if (lanes_[size_t(i)]->order < lanes_[size_t(best)]->order) best = i;
  return best;
}

void Engine::noteOn(Part& part, MidiAddress address, int note, float vel, int attrType, uint16_t attr) {
  // Attribute type 3: pitch 7.9 (MIDI 2.0), an absolute pitch for this note.
  const float override = attrType == 3 ? float(attr) / 512.f : -1.f;
  if (part.mode == VoiceMode::Poly) {
    Lane& l = *lanes_[size_t(allocateLane(part, address, note))];
    // A clip or sequencer note-off and note-on can land before the next rendered gate sample.
    const bool scheduled = address.isClip() || address.clipGroup == kGeneratorGroup;
    const bool retrigger = l.active && (l.gate || (scheduled && l.info.gate));
    startLane(l, address, note, vel, retrigger, true, override);
    return;
  }
  // Mono / Legato / Drone: one lane and a last-note-priority stack.
  for (int i = 0; i < part.noteStackSize; ++i) {
    const StackNote& held = part.noteStack[size_t(i)];
    if (held.note == note && held.address == address) {
      std::move(part.noteStack.begin() + i + 1, part.noteStack.begin() + part.noteStackSize, part.noteStack.begin() + i);
      --part.noteStackSize;
      break;
    }
  }
  if (part.noteStackSize == int(part.noteStack.size())) {
    std::move(part.noteStack.begin() + 1, part.noteStack.end(), part.noteStack.begin());
    --part.noteStackSize;
  }
  const bool overlapping = part.noteStackSize > 0;
  part.noteStack[size_t(part.noteStackSize++)] = {address, note, vel, override, part.seqStamp};
  Lane& l = *lanes_[size_t(part.firstLane)];
  switch (part.mode) {
    case VoiceMode::Mono:
      startLane(l, address, note, vel,
                l.active && (l.gate || ((address.isClip() || address.clipGroup == kGeneratorGroup) && l.info.gate)),
                true, override);
      break;
    case VoiceMode::Legato:
      if (overlapping && l.active && l.gate) {
        const float keepVel = l.velocity;
        startLane(l, address, note, keepVel, false, true, override);
        l.triggered = false;
      } else {
        const bool retrigger = address.isClip() && l.active && l.info.gate;
        startLane(l, address, note, vel, retrigger, false, override);
      }
      break;
    case VoiceMode::Drone: {
      startLane(l, address, note, vel, false, true, override);
      l.triggered = !overlapping;
      break;
    }
    default:
      break;
  }
}

void Engine::queueLaneRelease(Lane& l, float relVel) {
  if (l.triggered) {  // started this block: let the gate be seen for one block
    l.pendingOff = true;
    l.relVel = relVel;
    l.held = false;
  } else {
    releaseLane(l, relVel);
  }
}

void Engine::releaseLane(Lane& l, float relVel) {
  const Part& part = parts_[size_t(l.part)];
  l.relVel = relVel;
  l.held = false;
  const bool pedal = l.address.isClip() ? part.clipChannels[l.address.clipSlot()].sustain
                                        : part.sustain && l.address.clipGroup != kGeneratorGroup;
  if (pedal) {
    l.sustained = true;
    return;
  }
  l.sustained = false;
  l.gate = false;
  l.releasedAt = samplesTotal_;
  l.quiet = 0;
}

void Engine::noteOff(Part& part, MidiAddress address, int note, float relVel) {
  if (part.mode == VoiceMode::Poly) {
    for (int i = part.firstLane; i < part.laneEnd; ++i) {
      Lane& l = *lanes_[size_t(i)];
      if (!l.active || !l.held || l.note != note || l.address != address) continue;
      queueLaneRelease(l, relVel);
    }
    return;
  }
  int found = -1;
  for (int i = 0; i < part.noteStackSize; ++i) {
    const StackNote& held = part.noteStack[size_t(i)];
    if (held.note == note && held.address == address) found = i;
  }
  if (found < 0) return;
  const bool wasTop = found == part.noteStackSize - 1;
  std::move(part.noteStack.begin() + found + 1, part.noteStack.begin() + part.noteStackSize, part.noteStack.begin() + found);
  --part.noteStackSize;
  if (!wasTop) return;
  Lane& l = *lanes_[size_t(part.firstLane)];
  if (part.noteStackSize > 0) restoreMonoNote(l);
  else if (part.mode != VoiceMode::Drone) queueLaneRelease(l, relVel);
}

void Engine::restoreMonoNote(Lane& l) {
  Part& part = parts_[size_t(l.part)];
  const StackNote& prev = part.noteStack[size_t(part.noteStackSize - 1)];
  const bool changeSource = prev.address.isClip() != l.address.isClip();
  const float vel = changeSource ? prev.velocity : l.velocity;
  const float pitchOverride = changeSource || prev.address.isClip() ? prev.pitchOverride : -1.f;
  const bool triggered = l.triggered || !l.active;
  const auto stamp = part.seqStamp;
  part.seqStamp = prev.seq;
  startLane(l, prev.address, prev.note, vel, false, true, pitchOverride);
  part.seqStamp = stamp;
  l.triggered = triggered;
}

// --- Step sequencer (audio thread) -------------------------------------------------------

void Engine::applySequencer(int index, const seq::Settings& settings, uint64_t version) {
  SeqState& st = *seqs_[size_t(index)];
  if (version < st.version) return;  // a letter posted before the plan that already holds a newer edit
  st.version = version;
  st.gen.setSettings(settings);
  const bool captures = st.gen.capturesKeys();
  if (captures == st.captures) return;
  st.captures = captures;
  // Keys now feed the sequencer: voices they started would never hear their note-offs.
  if (captures) releaseKeyVoices(parts_[size_t(index)]);
  else st.gen.releaseKeys();
}

bool Engine::captureKey(Part& part, MidiAddress address, int note, float velocity, bool on) {
  if (address.isClip() || address.clipGroup == kGeneratorGroup) return false;
  SeqState& st = *seqs_[size_t(part.index)];
  if (!st.gen.capturesKeys()) return false;
  if (on) st.gen.keyDown(uint8_t(note & 0x7F), velocity);
  else st.gen.keyUp(uint8_t(note & 0x7F));
  return true;
}

void Engine::releaseKeyVoices(Part& part) {
  const auto fromKeys = [](MidiAddress a) { return !a.isClip() && a.clipGroup != kGeneratorGroup; };
  const auto end = std::remove_if(part.noteStack.begin(), part.noteStack.begin() + part.noteStackSize,
                                  [&](const StackNote& note) { return fromKeys(note.address); });
  part.noteStackSize = int(end - part.noteStack.begin());
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    Lane& l = *lanes_[size_t(i)];
    if (!l.active || !l.gate || !fromKeys(l.address) || part.mode == VoiceMode::Drone) continue;
    if (part.mode != VoiceMode::Poly && part.noteStackSize > 0) restoreMonoNote(l);
    else releaseLane(l, l.relVel);
  }
}

void Engine::runSequencer(Part& part, int index, bool viewTick) {
  SeqState& st = *seqs_[size_t(index)];
  const int n = st.gen.advance(genFrom_, genTo_, genRunning_, st.events.data(), int(st.events.size()));
  const int channel = cur_ ? cur_->parts[size_t(index)].channel : 0;
  const MidiAddress address{channel > 0 ? channel - 1 : 0, kGeneratorGroup, false};
  for (int k = 0; k < n; ++k) {
    const seq::NoteEvent& e = st.events[size_t(k)];
    if (e.on) {
      part.seqStamp = e.values;
      noteOn(part, address, e.note, e.velocity, 0, 0);
      part.seqStamp = kNeutralSeq;
    } else {
      noteOff(part, address, e.note, 0.5f);
    }
  }
  const bool on = st.gen.settings().mode != seq::Mode::Off;
  part.global.seqLive = on ? st.gen.live() : kNeutralSeq;
  if (!viewTick) return;
  for (int l = 0; l < seq::kLanes; ++l)
    seqCursorView_[size_t(index)][size_t(l)].store(on ? st.gen.cursor(seq::Lane(l)) : -1, std::memory_order_relaxed);
  seqStepView_[size_t(index)].store(st.gen.gridStep(), std::memory_order_relaxed);
}

void Engine::setSustain(Part& part, bool on) {
  if (on == part.sustain) return;
  part.sustain = on;
  if (on) return;
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    Lane& l = *lanes_[size_t(i)];
    if (l.active && !l.address.isClip() && l.sustained && !l.held) {
      l.sustained = false;
      releaseLane(l, l.relVel);
    }
  }
}

void Engine::setClipSustain(Part& part, MidiAddress address, bool on) {
  ClipChannel& channel = part.clipChannels[address.clipSlot()];
  if (on == channel.sustain) return;
  channel.sustain = on;
  if (on) return;
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    Lane& l = *lanes_[size_t(i)];
    if (l.active && l.address == address && l.sustained && !l.held) releaseLane(l, l.relVel);
  }
}

void Engine::releaseLiveInput(Part& part) {
  setSustain(part, false);
  part.global.sustain = 0;
  const auto end = std::remove_if(part.noteStack.begin(), part.noteStack.begin() + part.noteStackSize,
                                  [](const StackNote& note) { return note.address.liveInput; });
  part.noteStackSize = int(end - part.noteStack.begin());
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    Lane& l = *lanes_[size_t(i)];
    if (!l.active || !l.gate || !l.address.liveInput) continue;
    if (part.noteStackSize > 0) restoreMonoNote(l);
    else releaseLane(l, l.relVel);
  }
}

void Engine::allNotesOff(Part& part, bool hard, bool liveOnly) {
  if (liveOnly) {
    const auto end = std::remove_if(part.noteStack.begin(), part.noteStack.begin() + part.noteStackSize,
                                    [](const StackNote& note) { return !note.address.isClip(); });
    part.noteStackSize = int(end - part.noteStack.begin());
  } else {
    part.noteStackSize = 0;
    part.clipChannels.fill({});
  }
  part.sustain = false;
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    Lane& l = *lanes_[size_t(i)];
    if (!l.active || (liveOnly && l.address.isClip())) continue;
    if (hard) {
      l.active = l.gate = l.held = l.sustained = l.pendingOff = false;
    } else if (l.gate && part.mode != VoiceMode::Drone) {
      l.held = false;
      l.gate = false;
      l.releasedAt = samplesTotal_;
    }
    if (part.mode != VoiceMode::Poly && part.noteStackSize > 0 && !l.gate) restoreMonoNote(l);
  }
}

void Engine::silenceClipVoices(Part& part, const MidiAddress* channel, bool hard) {
  const auto matches = [channel](MidiAddress address) {
    return address.isClip() && (!channel || address == *channel);
  };
  const auto end = std::remove_if(part.noteStack.begin(), part.noteStack.begin() + part.noteStackSize,
                                  [matches](const StackNote& note) { return matches(note.address); });
  part.noteStackSize = int(end - part.noteStack.begin());
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    Lane& l = *lanes_[size_t(i)];
    if (!l.active || !matches(l.address)) continue;
    const bool restore = part.mode != VoiceMode::Poly && part.noteStackSize > 0;
    if (hard) {
      l.active = l.gate = l.held = l.sustained = l.pendingOff = false;
      l.needsReset = true;
    }
    if (restore) restoreMonoNote(l);
    else if (!hard && l.gate && part.mode != VoiceMode::Drone) queueLaneRelease(l, l.relVel);
  }
}

void Engine::resetClipVoices(bool hard) {
  for (int i = 0; i < partCount_; ++i) {
    Part& part = parts_[size_t(i)];
    if (hard) part.clipChannels.fill({});
    else {
      for (ClipChannel& channel : part.clipChannels) channel.sustain = false;
    }
    silenceClipVoices(part, nullptr, hard || part.mode == VoiceMode::Drone);
  }
}

void Engine::applyPerNote(Lane& l, bool registered, int index, uint32_t v) {
  if (index == kPolyPressureIndex) {
    l.pressure = unit32(v);
    l.hasPolyPressure = true;
    return;
  }
  if (index == kPerNoteBendIndex) {
    l.pnBend = std::clamp(bipolar32(v), -1.f, 1.f);
    return;
  }
  l.perNote.set(perNoteSlot(registered, index), unit32(v));
  if (registered) {
    switch (index) {
      case 1: l.mod = unit32(v); break;                                 // modulation
      case 3: l.pitchOverride = float(double(v) / 33554432.0); break;  // pitch 7.25
      case 7: l.volume = 2.f * unit32(v); break;                        // volume (0x80000000 = unity)
      case 8:
      case 10: l.pan = std::clamp(bipolar32(v), -1.f, 1.f); break;     // balance / pan
      case 74:
        l.timbre = unit32(v);
        l.hasNoteTimbre = true;
        break;
      default: break;
    }
  } else if (index == 74) {  // some controllers send timbre as assignable 74
    l.timbre = unit32(v);
    l.hasNoteTimbre = true;
  }
}

void Engine::perNoteController(Part& part, MidiAddress address, int note, bool registered, int index, uint32_t v) {
  if (index != kPolyPressureIndex) {
    const auto mark = [&](int slot) {
      perNoteReceived_[size_t(part.index)][size_t(slot / 64)].fetch_or(uint64_t(1) << (slot % 64),
                                                                        std::memory_order_relaxed);
    };
    if (index == kPerNoteBendIndex || (registered && index == 3)) mark(kPerNoteBendSlot);
    if (index < kPolyPressureIndex) mark(perNoteSlot(registered, index));
  }
  bool held = false;
  for (int i = part.firstLane; i < part.laneEnd; ++i) {
    Lane& l = *lanes_[size_t(i)];
    if (!l.active || l.detached || l.note != note || l.address != address) continue;
    applyPerNote(l, registered, index, v);
    held |= l.gate;
  }
  // Nothing holds the note: this may be the start of the next one.
  if (!held && index != kPolyPressureIndex) holdEarlyPerNote(part, address, note, registered, index, v);
}

void Engine::holdEarlyPerNote(Part& part, MidiAddress address, int note, bool registered, int index, uint32_t v) {
  EarlyPerNote* slot = &part.early[0];
  for (EarlyPerNote& e : part.early) {
    if (e.note == note && e.address == address && e.registered == registered && e.index == index) {
      slot = &e;
      break;
    }
    // Otherwise an empty entry, or the oldest.
    if (slot->note >= 0 && (e.note < 0 || e.block < slot->block)) slot = &e;
  }
  *slot = {address, note, registered, index, v, blockIndex_};
}

void Engine::takeEarlyPerNote(Part& part, Lane& l) {
  const uint64_t maxAge = uint64_t(0.1f * sampleRate_ / float(kBlock));  // 100 ms
  for (EarlyPerNote& e : part.early) {
    if (e.note != l.note || e.address != l.address) continue;
    if (blockIndex_ - e.block <= maxAge) applyPerNote(l, e.registered, e.index, e.value);
    e.note = -1;
  }
}

bool Engine::perNoteReceived(int part, int slot) const {
  if (part < 0 || part >= Patch::kMaxNoteIns || slot < 0 || slot > kPerNoteBendSlot) return false;
  return (perNoteReceived_[size_t(part)][size_t(slot / 64)].load(std::memory_order_relaxed) >> (slot % 64)) & 1u;
}

void Engine::clipControlChange(Part& part, MidiAddress address, int cc, float value) {
  ClipChannel& channel = part.clipChannels[address.clipSlot()];
  switch (cc) {
    case 7: channel.volume = value; break;
    case 11: channel.expression = value; break;
    case 64: setClipSustain(part, address, value >= 0.5f); break;
    case 74: channel.timbre = value; break;
    case 120: silenceClipVoices(part, &address, true); break;
    case 121:
      setClipSustain(part, address, false);
      channel = {};
      break;
    case 123: silenceClipVoices(part, &address, false); break;
    default: break;
  }
}

void Engine::controlChange(Part& part, MidiAddress address, int cc, float v01, uint32_t raw32) {
  if (address.isClip()) {
    clipControlChange(part, address, cc, v01);
    return;
  }
  const int ch = address.channel;
  const int slot = part.mpe() ? ch : 0;
  switch (cc) {
    case 0: part.bankMsb[size_t(ch)] = int(raw32 >> 25); break;
    case 32: part.bankLsb[size_t(ch)] = int(raw32 >> 25); break;
    case 1: part.global.modWheel = v01; break;
    case 2: part.global.breath = v01; break;
    case 7: if (part.index == 0) channelVolume_ = v01; break;
    case 11: part.global.expression = v01; break;
    case 64: setSustain(part, v01 >= 0.5f); break;
    case 74:
      part.chTimbre[size_t(slot)] = v01;
      part.chTimbreSet[size_t(slot)] = true;
      break;
    case 16: case 17: case 18: case 19: case 20: case 21: case 22: case 23: {
      if (part.index != 0 || !macroCcs_) break;
      const size_t k = size_t(cc - 16);
      knobs_.processKnob(k, v01);
      const bool picked = knobs_.pickedUp(k);
      if (picked) {
        macros_[size_t(page_) * 8 + k] = knobs_.currentValue(k);
        macroValues_[size_t(page_) * 8 + k] = raw32;
      }
      macroView_[size_t(page_) * 8 + k].store(macros_[size_t(page_) * 8 + k], std::memory_order_relaxed);
      macroPicked_[size_t(page_) * 8 + k].store(picked, std::memory_order_relaxed);
      break;
    }
    case 24: {  // macro page
      if (part.index != 0 || !macroCcs_) break;
      pageControlValue_ = raw32;
      // CC 24 picks the page: 0-31 page 1, 32-63 page 2, 64-95 page 3, 96-127 page 4.
      const int page = int(raw32 >> 30);
      if (page != page_) {
        page_ = page;
        knobs_.setBank(size_t(page_));
        macroPage_.store(page_, std::memory_order_relaxed);
        for (int k = 0; k < 8; ++k) macroPicked_[size_t(page_ * 8 + k)].store(false, std::memory_order_relaxed);
      }
      break;
    }
    case 101: part.rpnMsb[size_t(ch)] = int(raw32 >> 25); break;
    case 100: part.rpnLsb[size_t(ch)] = int(raw32 >> 25); break;
    case 99:
    case 98:
      part.rpnMsb[size_t(ch)] = part.rpnLsb[size_t(ch)] = 127;  // NRPN: not ours
      break;
    case 6: {
      // MIDI 1.0 data entry MSB for the selected RPN, expressed as a MIDI 2.0 value.
      uint32_t v = (raw32 >> 25) << 25;
      if (part.rpnMsb[size_t(ch)] != 127)
        registeredController(part, address, part.rpnMsb[size_t(ch)], part.rpnLsb[size_t(ch)], v);
      break;
    }
    case 120:
      allNotesOff(part, true, true);
      seqs_[size_t(part.index)]->gen.clearKeys();
      break;
    case 121:
      part.chBend.fill(0);
      part.chPressure.fill(0);
      part.chTimbreSet.fill(false);
      part.global.modWheel = part.global.breath = 0;
      part.global.expression = 1;
      setSustain(part, false);
      break;
    case 123:
      allNotesOff(part, false, true);
      seqs_[size_t(part.index)]->gen.clearKeys();
      break;
    default: break;
  }
  if (slot == 0) part.global.sustain = part.sustain ? 1.f : 0.f;
}

bool Engine::registeredController(Part& part, MidiAddress address, int bank, int index, uint32_t& v, bool relative) {
  if (bank == 0 && index == 0) {  // pitch bend sensitivity: semitones (7 bits) + cents (7 bits)
    uint32_t* raw = &part.bendRangeValue;
    float* range = &part.bendRange;
    if (address.isClip()) {
      ClipChannel& channel = part.clipChannels[address.clipSlot()];
      raw = &channel.bendRangeValue;
      range = &channel.bendRange;
    } else if (part.mpe() && address.channel != 0) {
      raw = &part.mpeBendRangeValue;
      range = &part.mpeBendRange;
    }
    *raw = v = relative ? applyRelativeController(*raw, v) : v;
    *range = float(v >> 25) + float((v >> 18) & 0x7F) / 100.f;
    return true;
  }
  if (part.allChannels && !address.isClip() && address.channel == 0 && bank == 0 && index == 6) {
    part.mpeConfigValue = v = relative ? applyRelativeController(part.mpeConfigValue, v) : v;
    const bool enabled = (v >> 25) != 0;
    if (!relative || enabled != part.mpe()) {
      if (part.index == 0) {
        if (enabled != part.mpeOn) events_.push(EngineEvent{EventType::MpeConfiguration, 0, enabled ? 1 : 0});
        mpeView_.store(enabled, std::memory_order_relaxed);
      }
      part.mpeOn = enabled;
      part.chBend.fill(0);
      part.chPressure.fill(0);
    }
    return true;
  }
  return false;
}

void Engine::setBendRange(Part& part, float range) {
  part.bendRange = range;
  const auto cents = uint32_t(std::round(range * 100.f));
  part.bendRangeValue = ((cents / 100) << 25) | ((cents % 100) << 18);
}

bool Engine::assignableController(int& bank, int& index, uint32_t& value, bool relative) {
  if (bank == 0 && index == 8 && macroCcs_) {
    if (relative) value = applyRelativeController(pageControlValue_, value);
    controlChange(parts_[0], {}, 24, unit32(value), value);
    return true;
  }
  if (bank == 0 && index < 8 && macroCcs_) {
    if (!relative) {
      controlChange(parts_[0], {}, 16 + index, unit32(value), value);
      return true;
    }
    // A detented encoder adjusts the selected macro from its actual value.
    bank = 1;
    index += page_ * 8;
  }
  if (bank != 1 || index >= kMacroCount) return false;
  uint32_t& raw = macroValues_[size_t(index)];
  raw = value = relative ? applyRelativeController(raw, value) : value;
  macros_[size_t(index)] = unit32(raw);
  knobsDirty_ = true;
  return true;
}

void Engine::recordController(const Ump& p, int bank, int index, uint32_t value, uint32_t take) {
  if (!take) return;
  const bool registered = umpStatus(p) == kOpRegCtrl || umpStatus(p) == kOpRelRegCtrl;
  Ump absolute = p;
  absolute.w[0] = m2Head(umpGroup(p), registered ? kOpRegCtrl : kOpAsgCtrl, umpChannel(p), uint8_t(bank), uint8_t(index));
  absolute.w[1] = value;
  recordedControllers_.push(RecordedController{absolute, take});
}

}  // namespace alembic
