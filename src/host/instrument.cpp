#include "host/instrument.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace alembic {

namespace {

constexpr size_t kLogLimit = 400;
constexpr auto kNotifyInterval = std::chrono::milliseconds(100);
constexpr char kProgramCollectionId[] = "presets";

const char* kindName(PortKind k) {
  switch (k) {
    case PortKind::Cv: return "cv";
    case PortKind::Gate: return "gate";
    case PortKind::Pitch: return "pitch";
    default: return "audio";
  }
}

const char* curveName(Curve c) {
  switch (c) {
    case Curve::Exp: return "exp";
    case Curve::Int: return "int";
    case Curve::Enum: return "enum";
    case Curve::Toggle: return "toggle";
    default: return "linear";
  }
}

Json bytesArray(std::initializer_list<int> v) {
  Json a = Json::array();
  for (int b : v) a.push(b & 0x7F);
  return a;
}

// Applies offset/limit to an array, the way M2-103 paginates a list.
Json paginate(const Json& all, const Json& header, Json& extra) {
  const int total = int(all.size());
  const int offset = std::clamp(header["offset"].asInt(0), 0, total);
  const int limit = header.has("limit") ? std::max(0, header["limit"].asInt(total)) : total;
  Json page = Json::array();
  for (int i = offset; i < total && i < offset + limit; ++i) page.push(all[size_t(i)]);
  extra = Json::object();
  extra.set("totalCount", total);
  return page;
}

// "/osc.cutoff" (a JSON pointer) or "osc.cutoff" -> "osc.cutoff".
std::string pointerKey(const std::string& k) {
  std::string s = (!k.empty() && k[0] == '/') ? k.substr(1) : k;
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '~' && i + 1 < s.size() && (s[i + 1] == '0' || s[i + 1] == '1')) {
      out += s[i + 1] == '0' ? '~' : '/';
      ++i;
    } else {
      out += s[i];
    }
  }
  return out;
}

std::string pointerOf(const std::string& k) {
  std::string out = "/";
  for (char c : k) {
    if (c == '~') out += "~0";
    else if (c == '/') out += "~1";
    else out += c;
  }
  return out;
}

int macroIndexOf(const std::string& key) {
  if (key.rfind("macro.", 0) != 0) return -1;
  const std::string n = key.substr(6);
  if (n.empty() || n.size() > 2 || !std::all_of(n.begin(), n.end(), ::isdigit)) return -1;
  const int i = std::stoi(n) - 1;
  return i >= 0 && i < kMacroCount ? i : -1;
}

}  // namespace

namespace {
// The Launchpad numbers its scales in its own list (X-ScaleList), which can
// differ from Alembic's: they are matched by name. Firmware that sends no list
// shares Alembic's numbering. -1: the other side has no scale of that name.
int scaleToDevice(const RemoteView& v, int scale) {
  if (v.scaleNames.empty()) return scale;
  const std::string name = intonation::scale(scale).name;
  for (size_t i = 0; i < v.scaleNames.size(); ++i)
    if (v.scaleNames[i] == name) return int(i);
  return -1;
}
int scaleFromDevice(const RemoteView& v, int index) {
  if (v.scaleNames.empty()) return index;
  if (index < 0 || size_t(index) >= v.scaleNames.size()) return -1;
  for (int i = 0; i < intonation::kScaleCount; ++i)
    if (v.scaleNames[size_t(index)] == intonation::scale(i).name) return i;
  return -1;
}
}  // namespace

Instrument::Instrument(ci::Identity identity, uint32_t muid)
    : identity_(std::move(identity)), clock_([] {
        return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count());
      }) {
  ci_ = std::make_unique<ci::Responder>(
      identity_, *this,
      [this](uint16_t source, uint8_t group, const uint8_t* payload, size_t size) {
        if (ciSend_) ciSend_(source, group, payload, size);
      },
      muid);
  ci_->setLog([this](const ci::LogEntry& e) {
    std::lock_guard<std::mutex> lock(logMutex_);
    if (e.text.empty()) return;  // continuation chunks
    log_.push_back(e);
    while (log_.size() > kLogLimit) log_.pop_front();
  });
  devices_ = std::make_unique<RemoteDevices>(
      [this](uint16_t source, uint8_t group, const uint8_t* payload, size_t size) {
        if (ciSend_) ciSend_(source, group, payload, size);
      },
      [this] { return ci_->muid(); }, identity_.maxSysEx);
  devices_->initiator().setLog([this](bool out, uint16_t source, uint8_t subId2, uint32_t peer, const std::string& text) {
    if (text.empty()) return;
    std::lock_guard<std::mutex> lock(logMutex_);
    log_.push_back(ci::LogEntry{out, source, subId2, peer, "[initiator] " + text});
    while (log_.size() > kLogLimit) log_.pop_front();
  });
  ci_->setInitiator(&devices_->initiator());
  engine_.setSequencerScale(seq::scaleMap(intonation_));
}

Instrument::~Instrument() = default;

void Instrument::prepare(float sampleRate, int maxFrames) {
  engine_.prepare(sampleRate, maxFrames);
  for (size_t i = 0; i < kProfileCount; ++i) applyProfile(i, profileState_[i]);
  if (program_ < 0 && presets_.size() > 0) loadProgram(0);
}

void Instrument::setShowArchivedPresets(bool on) {
  if (on == presets_.showArchived()) return;
  const std::string name = program_ >= 0 && program_ < presets_.size() ? presets_.at(program_).patch.name : "";
  presets_.setShowArchived(on);
  program_ = name.empty() ? -1 : presets_.find(name);
  channelDirty_ = true;
  notifyChanges(true);
}

void Instrument::setCiSend(CiSendFn fn) { ciSend_ = std::move(fn); }

void Instrument::setClock(ClockFn fn) {
  if (fn) clock_ = std::move(fn);
}

void Instrument::toEngine(const Ump& p, uint32_t take) {
  if (engine_.sendUmp(p, take))
    engineSent_.fetch_add(1, std::memory_order_relaxed);
  else
    engineDropped_.fetch_add(1, std::memory_order_relaxed);
}

void Instrument::playChannelVoice(const Ump& in, const Ump& stamped) {
  const uint32_t take = recorder_.activeTake();
  if (take && isChannelParameterController(stamped)) {
    toEngine(stamped, take);
  } else {
    toEngine(in);
    if (take) recorder_.capture(stamped, stamped.timeMicros);
  }
}

void Instrument::releaseUmp(const Ump& in) {
  Ump p = in;
  if (!p.timeMicros) p.timeMicros = clockMicros();
  playChannelVoice(in, p);
}

void Instrument::receiveUmp(const Ump& in) {
  // Stamp packets that arrive without a time (the on-screen keyboard) so the
  // monitor and the recorder see one clock.
  Ump p = in;
  if (!p.timeMicros) p.timeMicros = clockMicros();
  observe(p);
  switch (umpMt(p)) {
    case 0x1:
      toEngine(in);
      break;
    case 0x2:
    case 0x4:
      playChannelVoice(in, p);
      break;
    case 0x3: {
      std::vector<uint8_t> payload;
      std::lock_guard<std::mutex> lock(inboxMutex_);
      if (assembler_.feed(p, payload)) inbox_.push_back(Inbound{p.source, umpGroup(p), std::move(payload)});
      break;
    }
    default:
      break;  // utility, stream, flex data, data messages: not used
  }
}

void Instrument::receiveSysEx(uint16_t source, uint8_t group, const uint8_t* data, size_t size) {
  if (size && data[0] == 0xF0) {
    ++data;
    --size;
  }
  if (size && data[size - 1] == 0xF7) --size;
  if (!size) return;
  {
    // The monitor and the log show MIDI 1.0 SysEx as the SysEx7 packets it would be in UMP.
    Midi1ToUmp toUmp;
    const uint64_t now = clockMicros();
    auto emit = [&](const Ump& u) {
      Ump t = u;
      t.timeMicros = now;
      observe(t);
    };
    toUmp.feed(0xF0, group, source, emit);
    for (size_t i = 0; i < size; ++i) toUmp.feed(uint8_t(data[i] & 0x7F), group, source, emit);
    toUmp.feed(0xF7, group, source, emit);
  }
  std::lock_guard<std::mutex> lock(inboxMutex_);
  inbox_.push_back(Inbound{source, group, std::vector<uint8_t>(data, data + size)});
}

void Instrument::forgetSource(uint16_t source) {
  {
    std::lock_guard<std::mutex> lock(inboxMutex_);
    assembler_.reset();
  }
  ci_->forgetSource(source);
  devices_->forgetSource(source);
}

void Instrument::drainRecordedControllers() {
  RecordedController event;
  const uint32_t take = recorder_.activeTake();
  while (engine_.popRecordedController(event)) {
    if (take && event.take == take) recorder_.capture(event.packet, event.packet.timeMicros);
  }
}

std::shared_ptr<MidiClip> Instrument::stopRecording() {
  drainRecordedControllers();
  return recorder_.stop(clockMicros());
}

void Instrument::tick() {
  drainRecordedControllers();
  std::deque<Inbound> work;
  {
    std::lock_guard<std::mutex> lock(inboxMutex_);
    work.swap(inbox_);
  }
  ci_->tick();
  for (const auto& m : work) ci_->receive(m.source, m.group, m.payload.data(), m.payload.size());
  devices_->tick();
  syncIntonation();
  syncLaunchpad();

  EngineEvent e;
  while (engine_.popEvent(e)) {
    if (e.type == EventType::MpeConfiguration && profileState_[kProfileMpe] != (e.value != 0)) {
      profileState_[kProfileMpe] = e.value != 0;
      channelDirty_ = true;
      ci_->reportProfile(kProfileMpe, profileState_[kProfileMpe]);
    } else if (e.type == EventType::ProgramChange) {
      const int index = std::max(0, e.bank) * 128 + e.value;
      if (index < presets_.size()) loadProgram(index);
    }
  }
  engine_.collectGarbage();
  notifyChanges(false);
}

void Instrument::applyIntonation(const intonation::Setting& s) {
  const intonation::Setting next = intonation::sanitize(s);
  if (next == intonation_) return;
  intonation_ = next;
  ++intonationRevision_;
  std::array<float, 128> table;
  intonation::fillTable(intonation_, table);
  engine_.setNoteTable(table);
  engine_.setSequencerScale(seq::scaleMap(intonation_));
}

void Instrument::setIntonation(const intonation::Setting& s) {
  const intonation::Setting before = intonation_;
  applyIntonation(s);
  if (intonation_ != before) pushPending_ = true;
  rememberKey();
}

void Instrument::rememberKey() {
  // A key set here (by a patch or by hand) replaces the patch's key in the
  // Launchpad settings, so sending them again never undoes it. A key taken
  // from the Launchpad doesn't come through here.
  if (!launchpad_.has(RemoteDevices::kScale)) return;
  Json scale = Json::object();
  scale.set("tuning", Json(intonation_.tuningId));
  scale.set("root", Json(intonation_.tonic));
  scale.set("scale", Json(intonation_.scale));
  launchpad_.set(RemoteDevices::kScale, std::move(scale));
}

void Instrument::setIntonationLink(bool on) {
  if (on == link_) return;
  link_ = on;
  haveRemote_ = false;
  pushOnLink_ = on;
  ++intonationRevision_;
  syncIntonation();
  launchpadPending_ = on;
  syncLaunchpad();
}

void Instrument::syncIntonation() {
  const RemoteView* v = link_ ? devices_->firstLaunchpad() : nullptr;
  const Link before = linkState_;
  if (!v) {
    linkState_ = link_ ? Link::NoDevice : Link::Off;
    linkMuid_ = 0;
    haveRemote_ = false;
  } else if (!v->scale.isObject()) {
    linkState_ = Link::Waiting;
  } else if (!v->scale["tuning"].isNumber()) {
    linkState_ = Link::OldFirmware;  // firmware from before intonation: nothing to share
    linkMuid_ = v->muid;
  } else {
    intonation::Setting remote;
    remote.tuningId = v->scale["tuning"].asInt(0);
    remote.tonic = v->scale["root"].asInt(0);
    remote.a4Tenths = v->scale["a4Tenths"].asInt(intonation::kA4Default);
    // A scale Alembic doesn't have leaves Alembic's own in place.
    const int remoteScale = scaleFromDevice(*v, v->scale["scale"].asInt(0));
    remote.scale = remoteScale >= 0 ? remoteScale : intonation_.scale;
    const bool fresh = !haveRemote_ || v->muid != linkMuid_;
    linkState_ = Link::Linked;
    linkMuid_ = v->muid;
    auto push = [&] {
      Json m = Json::object();
      m.set("tuning", Json(intonation_.tuningId));
      m.set("root", Json(intonation_.tonic));
      m.set("a4Tenths", Json(intonation_.a4Tenths));
      // A scale the Launchpad doesn't have: it keeps its own.
      const int deviceScale = scaleToDevice(*v, intonation_.scale);
      if (deviceScale >= 0) m.set("scale", Json(deviceScale));
      // The cached copy shows the new values at once, so the next pass sees
      // them as the device's and doesn't adopt anything.
      devices_->changeMembers(v->muid, RemoteDevices::kScale, m);
      lastRemote_ = intonation_;
      // With its scale left alone, the Launchpad reports the one it had: that
      // is no change to adopt.
      if (deviceScale < 0) lastRemote_.scale = remote.scale;
    };
    if (fresh) {
      haveRemote_ = true;
      lastRemote_ = remote;
      if (pushOnLink_) {
        if (remote != intonation_) push();
      } else {
        applyIntonation(remote);
      }
      pushOnLink_ = pushPending_ = false;
    } else if (pushPending_) {
      pushPending_ = false;
      if (remote != intonation_) push();
    } else if (remote != lastRemote_) {
      lastRemote_ = remote;
      applyIntonation(remote);
    }
  }
  if (linkState_ != before) ++intonationRevision_;
}

void Instrument::syncLaunchpad() {
  if (!link_ || !launchpad_.isObject()) return;
  const RemoteView* v = devices_->firstLaunchpad();
  if (!v || !v->ready) return;
  if (!launchpadPending_ && v->muid == launchpadMuid_) return;
  launchpadPending_ = false;
  launchpadMuid_ = v->muid;
  // The surface first, so the split and its channels exist before the
  // per-side play options; the key between them. Older firmware takes Set
  // bodies up to 256 bytes, so the members go in small batches.
  constexpr size_t kBatch = 180;
  bool sent = false;
  for (const char* resource : {"X-SurfaceSettings", RemoteDevices::kScale, RemoteDevices::kPlay}) {
    const RemoteResource* rr = v->resource(resource);
    if (!rr || !rr->canSetPartial) continue;
    const Json& props = rr->schema["properties"];
    Json batch = Json::object();
    auto flush = [&] {
      if (batch.size() == 0) return;
      sent = devices_->changeMembers(v->muid, resource, batch) || sent;
      batch = Json::object();
    };
    for (const auto& kv : launchpad_[resource].members()) {
      if (!props.has(kv.first)) continue;  // older firmware: no such member
      if (resource == std::string(RemoteDevices::kScale) && kv.first == "scale") {
        // In the Launchpad's own numbering; a scale it doesn't have is left as it is.
        const int deviceScale = scaleToDevice(*v, kv.second.asInt(0));
        if (deviceScale >= 0) batch.set(kv.first, Json(deviceScale));
        if (batch.dump().size() > kBatch) flush();
        continue;
      }
      const auto names = v->enumOf(resource, kv.first);
      if (!names.empty() && std::find(names.begin(), names.end(), kv.second.asString("")) == names.end()) continue;
      batch.set(kv.first, kv.second);
      if (batch.dump().size() > kBatch) flush();
    }
    flush();
  }
  if (sent) ++launchpadPushes_;
}

bool Instrument::loadProgram(int index) {
  if (index < 0 || index >= presets_.size()) return false;
  load(presets_.at(index).patch, index);
  return true;
}

PresetMerge Instrument::addPreset(int index) {
  if (index < 0 || index >= presets_.size()) {
    PresetMerge result;
    result.error = "No such preset";
    return result;
  }

  auto& patch = engine_.edit();
  const bool wasEmpty = patch.modules.empty();
  const auto& def = *findModule("io.macros");
  const int pageParam = def.paramIndex("page");
  const auto usedPages = [&](const Patch& p) {
    std::array<bool, kMacroPages> pages{};
    for (const auto& m : p.modules)
      if (m.type == "io.macros") pages[size_t(m.param(def, pageParam))] = true;
    return pages;
  };
  const auto before = usedPages(patch);
  auto result = patch.addPreset(presets_.at(index).patch);
  if (!result.ok) return result;
  if (wasEmpty) {
    // The patch became a copy of the preset: load it fresh so its tempo and macros apply.
    const Patch copy = patch;
    load(copy, program_);
    return result;
  }

  engine_.commit();
  const auto after = usedPages(patch);
  for (int page = 0; page < kMacroPages; ++page) {
    if (!wasEmpty && (before[size_t(page)] || !after[size_t(page)])) continue;
    for (int i = page * 8; i < (page + 1) * 8; ++i) setMacro(i, patch.macros[size_t(i)]);
  }
  channelDirty_ = true;
  notifyChanges(true);
  return result;
}

void Instrument::loadPatch(const Patch& p) { load(p, -1); }

void Instrument::load(const Patch& p, int program) {
  engine_.loadPatch(p);
  if (p.keyScale >= 0) {
    // The patch's key. A tuning that doesn't offer its scale gives way to
    // 12-EDO, so the scale always arrives. A linked Launchpad follows.
    intonation::Setting key = intonation_;
    if (!intonation::offers(key.tuningId, p.keyScale)) key.tuningId = intonation::Setting{}.tuningId;
    key.tonic = std::clamp(p.keyTonic, 0, 11);
    key.scale = p.keyScale;
    setIntonation(key);
  }
  launchpad_ = p.launchpad;
  if (p.keyScale >= 0) {
    // The key travels with the patch's Launchpad settings too, so it is sent
    // again whenever they are: when the link turns on or a Launchpad appears
    // (the patch's key wins over the one the Launchpad had).
    if (!launchpad_.isObject()) launchpad_ = Json::object();
    launchpad_.set(RemoteDevices::kScale, Json::object());
    rememberKey();
  }
  launchpadPending_ = launchpad_.isObject();
  syncLaunchpad();
  program_ = program;
  ++patchLoadRevision_;
  channelDirty_ = true;
  notifyChanges(true);
}

void Instrument::commitEdit() {
  engine_.commit();
  channelDirty_ = true;
  notifyChanges(true);
}

bool Instrument::setParam(const std::string& moduleIdRef, const std::string& key, float value) {
  // Callers often pass a module's own id (m.id) from the patch. A Note In change
  // commits, which rebuilds the patch's module list and frees that string, so
  // keep a copy for the lookup after it.
  const std::string moduleId = moduleIdRef;
  if (!engine_.setParam(moduleId, key, value)) return false;
  const auto* module = engine_.patch().find(moduleId);
  if (key == "channel" && module && module->type == "io.note") channelDirty_ = true;
  return true;
}

void Instrument::setMacro(int index, float value) {
  if (index < 0 || index >= kMacroCount || !std::isfinite(value)) return;
  value = std::clamp(value, 0.f, 1.f);
  engine_.edit().macros[size_t(index)] = value;  // saved with the patch
  engine_.command(Command{CommandType::SetMacro, index, value});
}

bool Instrument::applyProfile(size_t i, bool on) {
  static constexpr CommandType commands[] = {
      CommandType::SetMpe, CommandType::SetMacroCcs, CommandType::SetClockFollow};
  if (i >= kProfileCount || !engine_.command(Command{commands[i], on ? 1 : 0, 0})) return false;
  profileState_[i] = on;
  channelDirty_ = true;
  return true;
}

void Instrument::setProfileFromUi(size_t i, bool on) {
  if (i < kProfileCount && profileState_[i] != on && applyProfile(i, on)) ci_->reportProfile(i, on);
}

std::vector<ci::LogEntry> Instrument::ciLog() const {
  std::lock_guard<std::mutex> lock(logMutex_);
  return {log_.begin(), log_.end()};
}

// ---------------------------------------------------------------- profiles

std::vector<ci::Profile> Instrument::profiles() {
  std::vector<ci::Profile> v(kProfileCount);
  const char* names[kProfileCount] = {"Alembic MPE zone (lower zone, 15 member channels)",
                                      "Alembic hardware macro knobs (CC 16-23, page on CC 24)",
                                      "Alembic follows MIDI clock and transport"};
  for (size_t i = 0; i < kProfileCount; ++i) {
    std::copy(identity_.manufacturer, identity_.manufacturer + 3, v[i].id);
    v[i].id[3] = 0x41;  // 'A'
    v[i].id[4] = uint8_t(i + 1);
    v[i].name = names[i];
  }
  return v;
}

bool Instrument::profileEnabled(size_t index) { return profileOn(index); }

bool Instrument::setProfile(size_t index, bool on) {
  if (index >= kProfileCount) return false;
  applyProfile(index, on);
  return profileState_[index];
}

// ---------------------------------------------------------------- resources

Json Instrument::resourceList() const {
  Json a = Json::array();
  auto add = [&](const char* name, bool paginate, const char* canSet, bool subscribe,
                 const char* schema = nullptr, bool requireResId = false) {
    Json r = Json::object();
    r.set("resource", name);
    if (paginate) r.set("canPaginate", true);
    if (canSet) r.set("canSet", canSet);
    if (subscribe) r.set("canSubscribe", true);
    if (requireResId) r.set("requireResId", true);
    if (schema) r.set("schema", Json::parse(schema));
    a.push(std::move(r));
  };
  add("DeviceInfo", false, nullptr, false);
  add("ChannelList", false, nullptr, true);
  add("ProgramList", true, nullptr, false, nullptr, true);
  add("ChCtrlList", false, nullptr, false);
  add("X-MacroFocus", false, nullptr, false,
      R"j({"type":"object","properties":{"macro":{"type":"integer","minimum":0,"maximum":32}},"required":["macro"]})j");
  add("X-ModuleList", true, nullptr, false, R"j({"type":"array","title":"Alembic module types"})j");
  add("X-Patch", false, "full", true, R"j({"type":"object","title":"Alembic patch (alembic.patch)"})j");
  add("X-ParamValues", false, "partial", true,
      R"j({"type":"object","title":"Every parameter as module.param, and macro.1-macro.32"})j");
  return a;
}

Json Instrument::deviceInfo() const {
  Json j = Json::object();
  j.set("manufacturerId", bytesArray({identity_.manufacturer[0], identity_.manufacturer[1], identity_.manufacturer[2]}));
  j.set("manufacturer", identity_.manufacturerName);
  j.set("familyId", bytesArray({identity_.family & 0x7F, identity_.family >> 7}));
  j.set("family", identity_.familyName);
  j.set("modelId", bytesArray({identity_.model & 0x7F, identity_.model >> 7}));
  j.set("model", identity_.modelName);
  j.set("versionId", bytesArray({identity_.softwareRevision[0], identity_.softwareRevision[1],
                                 identity_.softwareRevision[2], identity_.softwareRevision[3]}));
  j.set("version", identity_.versionName);
  return j;
}

Json Instrument::channelList() const {
  Json a = Json::array();
  const Patch& p = engine_.patch();
  const auto parts = p.partLayout();
  for (const auto& part : parts) {
    if (!part.lanes) break;
    Json c = Json::object();
    c.set("title", parts[1].lanes ? part.noteIn->id : "Alembic");
    c.set("channel", part.channel ? part.channel : 1);
    if (!part.channel && profileState_[kProfileMpe]) {
      // Channel 1 manages the custom MPE profile. The member channels are 2–16.
      c.set("clusterChannelStart", 2);
      c.set("clusterLength", 15);
      c.set("clusterType", "profile");
    }
    Json programs = Json::object();
    programs.set("resource", "ProgramList");
    programs.set("resId", kProgramCollectionId);
    programs.set("title", "Presets");
    Json links = Json::array();
    links.push(std::move(programs));
    c.set("links", std::move(links));
    c.set("programTitle", p.name);
    if (program_ >= 0) {
      Json b = Json::array();
      b.push((program_ / 128) >> 7);
      b.push((program_ / 128) & 0x7F);
      b.push(program_ % 128);
      c.set("bankPC", std::move(b));
    }
    a.push(std::move(c));
  }
  return a;
}

Json Instrument::programList() const {
  Json a = Json::array();
  for (int i = 0; i < presets_.size(); ++i) {
    const Preset& pr = presets_.at(i);
    Json p = Json::object();
    p.set("title", pr.patch.name);
    Json b = Json::array();
    b.push((i / 128) >> 7);
    b.push((i / 128) & 0x7F);
    b.push(i % 128);
    p.set("bankPC", std::move(b));
    Json cat = Json::array();
    cat.push(pr.patch.category);
    if (!pr.factory) cat.push("User");
    p.set("category", std::move(cat));
    a.push(std::move(p));
  }
  return a;
}

Json Instrument::controllerList() const {
  Json a = Json::array();
  auto ctrl = [&](const std::string& title, const char* type, std::initializer_list<int> index, double def = 0) {
    Json c = Json::object();
    c.set("title", title);
    c.set("ctrlType", type);
    Json idx = Json::array();
    for (int i : index) idx.push(i);
    c.set("ctrlIndex", std::move(idx));
    c.set("default", def);
    a.push(std::move(c));
  };
  ctrl("Modulation", "cc", {1});
  ctrl("Breath", "cc", {2});
  ctrl("Volume", "cc", {7}, 1.0);
  ctrl("Expression", "cc", {11}, 1.0);
  ctrl("Sustain", "cc", {64});
  ctrl("Timbre", "cc", {74}, 0.5);
  if (profileState_[kProfileMacroKnobs]) {
    for (int k = 0; k < 8; ++k) ctrl("Macro knob " + std::to_string(k + 1), "cc", {16 + k});
    ctrl("Macro page", "cc", {24});
  }
  const Patch& p = engine_.patch();
  for (int i = 0; i < kMacroCount; ++i) {
    const std::string& n = p.macroNames[size_t(i)];
    ctrl(n.empty() ? "Macro " + std::to_string(i + 1) : n, "nrpn", {1, i}, p.macros[size_t(i)]);
  }
  ctrl("Per-note pitch", "pnrc", {3});
  ctrl("Per-note volume", "pnrc", {7}, 1.0);
  ctrl("Per-note pan", "pnrc", {10}, 0.5);
  ctrl("Per-note timbre", "pnrc", {74}, 0.5);
  // Per-note controllers the patch routes, beyond the ones above.
  std::set<int> listed{perNoteSlot(true, 3), perNoteSlot(true, 7), perNoteSlot(true, 10), perNoteSlot(true, 74)};
  const ModuleDef& perNote = *findModule("io.pernote");
  for (const auto& m : p.modules) {
    if (m.type != perNote.type) continue;
    const int kind = int(std::lround(m.param(perNote, 0))), index = int(std::lround(m.param(perNote, 1)));
    if (kind == 2 || !listed.insert(perNoteSlot(kind == 0, index)).second) continue;
    const char* name = kind == 0 ? perNoteName(index) : nullptr;
    ctrl(name ? "Per-note " + std::string(name) : "Per-note controller " + std::to_string(index),
         kind == 0 ? "pnrc" : "pnac", {index}, m.param(perNote, 2) > 0.5f ? 0.5 : 0.0);
  }
  ctrl("Per-note pressure", "pPress", {});
  ctrl("Per-note bend", "pnp", {});
  return a;
}

Json Instrument::moduleCatalog() const {
  Json a = Json::array();
  for (const auto& d : moduleRegistry()) {
    Json m = Json::object();
    m.set("type", d.type);
    m.set("name", d.name);
    m.set("category", d.category);
    m.set("wraps", d.wraps);
    m.set("help", d.help);
    m.set("rate", d.rate == Rate::Voice ? "voice" : "global");
    if (d.rateSelectable) m.set("rateSelectable", true);
    if (d.singleton) m.set("singleton", true);
    auto ports = [](const std::vector<PortSpec>& v) {
      Json ps = Json::array();
      for (const auto& p : v) {
        Json o = Json::object();
        o.set("key", p.key);
        o.set("name", p.name);
        o.set("kind", kindName(p.kind));
        ps.push(std::move(o));
      }
      return ps;
    };
    m.set("inputs", ports(d.inputs));
    m.set("outputs", ports(d.outputs));
    Json ps = Json::array();
    for (const auto& p : d.params) {
      Json o = Json::object();
      o.set("key", p.key);
      o.set("name", p.name);
      o.set("min", p.min);
      o.set("max", p.max);
      o.set("default", p.def);
      o.set("curve", curveName(p.curve));
      if (!p.unit.empty()) o.set("unit", p.unit);
      if (!p.labels.empty()) {
        Json l = Json::array();
        for (const auto& s : p.labels) l.push(s);
        o.set("labels", std::move(l));
      }
      ps.push(std::move(o));
    }
    m.set("params", std::move(ps));
    a.push(std::move(m));
  }
  return a;
}

Json Instrument::paramValues() const {
  Json j = Json::object();
  const Patch& p = engine_.patch();
  for (const auto& m : p.modules) {
    const ModuleDef* d = findModule(m.type);
    if (!d) continue;
    for (size_t i = 0; i < d->params.size(); ++i) j.set(m.id + "." + d->params[i].key, m.param(*d, int(i)));
  }
  // Once audio runs, the engine's view includes hardware knob moves.
  const bool live = engine_.blocksProcessed() > 0;
  for (int i = 0; i < kMacroCount; ++i)
    j.set("macro." + std::to_string(i + 1), live ? engine_.macro(i) : p.macros[size_t(i)]);
  return j;
}

ci::PeReply Instrument::get(const std::string& resource, const Json& header) {
  ci::PeReply r;
  if (resource == "ResourceList") r.body = resourceList().dump();
  else if (resource == "DeviceInfo") r.body = deviceInfo().dump();
  else if (resource == "ChannelList") r.body = channelList().dump();
  else if (resource == "ProgramList") {
    // Older editors queried the only collection without a resId.
    if (header.has("resId") && header["resId"].asString() != kProgramCollectionId)
      return ci::PeReply{404, "", "unknown program collection", {}};
    r.body = paginate(programList(), header, r.extraHeader).dump();
  } else if (resource == "ChCtrlList") r.body = controllerList().dump();
  else if (resource == "X-MacroFocus") {
    Json focus = Json::object();
    focus.set("macro", selectedMacro() + 1);
    r.body = focus.dump();
  }
  else if ((resource == "X-ModuleList" || resource == "X-ModuleCatalog")) r.body = paginate(moduleCatalog(), header, r.extraHeader).dump();
  else if (resource == "X-Patch") r.body = engine_.patch().toJson().dump();
  else if (resource == "X-ParamValues") r.body = paramValues().dump();
  else return ci::PeReply{404, "", "unknown resource " + resource, {}};
  return r;
}

ci::PeReply Instrument::set(const std::string& resource, const Json& header, const std::string& body) {
  const bool partial = header["setPartial"].asBool();
  std::string err;
  if (resource == "X-Patch") {
    if (partial) return ci::PeReply{405, "", "partial Set is not supported", {}};
    const Json j = Json::parse(body, &err);
    if (!err.empty() || !j.isObject()) return ci::PeReply{400, "", "body is not a JSON object", {}};
    std::vector<std::string> problems;
    Patch p = Patch::fromJson(j, &problems);
    if (p.modules.empty()) return ci::PeReply{400, "", "patch has no usable modules", {}};
    loadPatch(p);
    ci::PeReply r;
    if (!problems.empty()) {
      r.message = std::to_string(problems.size()) + " item(s) dropped: " + problems.front();
    }
    return r;
  }
  if (resource == "X-ParamValues") {
    const Json j = Json::parse(body, &err);
    if (!err.empty() || !j.isObject()) return ci::PeReply{400, "", "body is not a JSON object", {}};
    // Validate everything first, then apply: a set is all or nothing.
    struct Change {
      std::string module, key;
      int macro;
      float value;
    };
    std::vector<Change> changes;
    for (const auto& kv : j.members()) {
      if (partial && (kv.first.empty() || kv.first.front() != '/'))
        return ci::PeReply{400, "", "partial Set requires JSON Pointers", {}};
      const std::string key = pointerKey(kv.first);
      if (!kv.second.isNumber() && !kv.second.isBool()) return ci::PeReply{400, "", "value of " + key + " is not a number", {}};
      const float v = float(kv.second.asNumber());
      if (!std::isfinite(v)) return ci::PeReply{400, "", "value of " + key + " is not finite", {}};
      const int mi = macroIndexOf(key);
      if (mi >= 0) {
        changes.push_back(Change{"", "", mi, v});
        continue;
      }
      const auto dot = key.rfind('.');
      const PatchModule* m = dot == std::string::npos ? nullptr : engine_.patch().find(key.substr(0, dot));
      const ModuleDef* d = m ? findModule(m->type) : nullptr;
      if (!d || d->paramIndex(key.substr(dot + 1)) < 0) return ci::PeReply{400, "", "no parameter " + key, {}};
      changes.push_back(Change{key.substr(0, dot), key.substr(dot + 1), -1, v});
    }
    for (const auto& c : changes) {
      if (c.macro >= 0) setMacro(c.macro, c.value);
      else setParam(c.module, c.key, c.value);
    }
    return ci::PeReply{};
  }
  if (resource == "ResourceList" || resource == "DeviceInfo" || resource == "ChannelList" || resource == "ProgramList" ||
      resource == "ChCtrlList" || (resource == "X-ModuleList" || resource == "X-ModuleCatalog"))
    return ci::PeReply{405, "", resource + " is read-only", {}};
  return ci::PeReply{404, "", "unknown resource " + resource, {}};
}

bool Instrument::canSubscribe(const std::string& resource) {
  return resource == "X-Patch" || resource == "X-ParamValues" || resource == "ChannelList";
}

void Instrument::notifyChanges(bool force) {
  // A new X-ParamValues subscriber: take the baseline now, so the first change
  // after subscribing is reported even inside the throttle window.
  if (lastParams_.empty() && ci_->subscriberCount("X-ParamValues")) {
    const Json values = paramValues();
    for (const auto& kv : values.members()) lastParams_[kv.first] = float(kv.second.asNumber());
  }
  const auto now = std::chrono::steady_clock::now();
  if (!force && now - lastNotify_ < kNotifyInterval) return;
  lastNotify_ = now;

  if (channelDirty_) {
    channelDirty_ = false;
    if (ci_->subscriberCount("ChannelList")) ci_->notify("ChannelList", "full", channelList().dump());
  }

  // Structure: the patch without parameter values.
  Json shape = engine_.patch().toJson();
  Json mods = Json::array();
  for (const auto& m : shape["modules"].items()) {
    Json copy = Json::object();
    for (const auto& kv : m.members())
      if (kv.first != "params") copy.set(kv.first, kv.second);
    mods.push(std::move(copy));
  }
  shape.set("modules", std::move(mods));
  shape.set("macros", Json::array());
  const std::string shapeText = shape.dump();
  const bool structural = shapeText != lastPatchJson_;
  lastPatchJson_ = shapeText;
  if (structural && ci_->subscriberCount("X-Patch")) ci_->notify("X-Patch", "full", engine_.patch().toJson().dump());

  if (!ci_->subscriberCount("X-ParamValues")) {
    lastParams_.clear();
    return;
  }
  const Json values = paramValues();
  std::map<std::string, float> current;
  for (const auto& kv : values.members()) current[kv.first] = float(kv.second.asNumber());
  if (lastParams_.empty()) {
    lastParams_ = std::move(current);  // a new subscriber reads the whole resource itself
    return;
  }
  if (structural) {
    ci_->notify("X-ParamValues", "full", values.dump());
  } else {
    Json changed = Json::object();
    for (const auto& kv : current) {
      const auto it = lastParams_.find(kv.first);
      if (it == lastParams_.end() || it->second != kv.second) changed.set(pointerOf(kv.first), kv.second);
    }
    if (changed.size()) ci_->notify("X-ParamValues", "partial", changed.dump());
  }
  lastParams_ = std::move(current);
}

}  // namespace alembic
