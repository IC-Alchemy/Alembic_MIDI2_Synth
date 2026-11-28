#include "ci/ci_responder.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>

#include "ci/ci_initiator.h"
#include "ci/ms_midici.h"

namespace alembic::ci {

namespace {

constexpr size_t kMaxInquiryBytes = 1 << 20;
constexpr uint8_t kSimultaneousRequests = 4;

uint8_t u8(ms::MessageType t) { return static_cast<uint8_t>(t); }

std::string hex(uint32_t v, int digits) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "%0*X", digits, unsigned(v));
  return buf;
}

std::string asciiOnly(const std::string& s, size_t limit) {
  std::string out;
  for (char c : s) {
    if (out.size() >= limit) break;
    const auto u = static_cast<unsigned char>(c);
    out += (u >= 0x20 && u < 0x7F) ? c : '?';
  }
  return out;
}

}  // namespace

std::string subIdName(uint8_t s) {
  switch (static_cast<ms::MessageType>(s)) {
    case ms::MessageType::ProfileInquiry: return "Profile Inquiry";
    case ms::MessageType::ProfileInquiryReply: return "Profile Inquiry Reply";
    case ms::MessageType::SetProfileOn: return "Set Profile On";
    case ms::MessageType::SetProfileOff: return "Set Profile Off";
    case ms::MessageType::ProfileEnabledReport: return "Profile Enabled Report";
    case ms::MessageType::ProfileDisabledReport: return "Profile Disabled Report";
    case ms::MessageType::ProfileDetailsInquiry: return "Profile Details Inquiry";
    case ms::MessageType::ProfileSpecificData: return "Profile Specific Data";
    case ms::MessageType::PropertyExchangeCapabilitiesInquiry: return "PE Capabilities";
    case ms::MessageType::PropertyExchangeCapabilitiesReply: return "PE Capabilities Reply";
    case ms::MessageType::PropertyGetDataInquiry: return "PE Get";
    case ms::MessageType::PropertyGetDataReply: return "PE Get Reply";
    case ms::MessageType::PropertySetDataInquiry: return "PE Set";
    case ms::MessageType::PropertySetDataReply: return "PE Set Reply";
    case ms::MessageType::PropertySubscriptionInquiry: return "PE Subscription";
    case ms::MessageType::PropertySubscriptionReply: return "PE Subscription Reply";
    case ms::MessageType::PropertyNotify: return "PE Notify";
    case ms::MessageType::ProcessInquiryCapabilities: return "Process Inquiry";
    case ms::MessageType::Discovery: return "Discovery";
    case ms::MessageType::DiscoveryReply: return "Discovery Reply";
    case ms::MessageType::EndpointInquiry: return "Endpoint Inquiry";
    case ms::MessageType::EndpointReply: return "Endpoint Reply";
    case ms::MessageType::Ack: return "ACK";
    case ms::MessageType::InvalidateMuid: return "Invalidate MUID";
    case ms::MessageType::Nak: return "NAK";
    default: return "Sub-ID 0x" + hex(s, 2);
  }
}

std::string profileIdText(const uint8_t id[5]) {
  std::string s;
  for (int i = 0; i < 5; ++i) {
    if (i) s += ' ';
    s += hex(id[i], 2);
  }
  return s;
}

Responder::Responder(Identity identity, Delegate& delegate, SendFn send, uint32_t muid)
    : id_(std::move(identity)), delegate_(delegate), send_(std::move(send)) {
  std::random_device rd;
  rng_ = rd() ^ uint32_t(std::chrono::steady_clock::now().time_since_epoch().count());
  if (rng_ == 0) rng_ = 0x1234567;
  if (muid != 0 && ms::MuidIsUsable(muid))
    muid_ = muid;
  else
    newMuid();
}

void Responder::newMuid() {
  uint32_t m = 0;
  do {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    m = rng_ & 0x0FFFFFFF;
  } while (!ms::MuidIsUsable(m) || m == muid_);
  muid_ = m;
}

Responder::Peer& Responder::peer(uint32_t muid, uint16_t source, uint8_t group) {
  Peer& p = peers_[muid];
  p.source = source;
  p.group = group;
  return p;
}

size_t Responder::subscriberCount(const std::string& resource) const {
  return size_t(std::count_if(subs_.begin(), subs_.end(), [&](const Subscription& s) { return s.resource == resource; }));
}

void Responder::send(uint16_t source, uint8_t group, const uint8_t* bytes, size_t size, uint8_t subId2, uint32_t peerMuid,
                     const std::string& text) {
  if (size == 0) return;
  if (send_) send_(source, group, bytes, size);
  if (log_) log_(LogEntry{true, source, subId2, peerMuid, text});
}

void Responder::sendNak(uint16_t source, uint8_t group, uint8_t deviceId, uint32_t peerMuid, uint8_t originalType,
                        uint8_t status, const uint8_t details[5], const std::string& text) {
  ms::AcknowledgmentFields f{};
  f.OriginalMessageType = originalType;
  f.StatusCode = status;
  f.StatusData = 0;
  if (details)
    for (int i = 0; i < 5; ++i) f.Details[i] = details[i] & 0x7F;
  const std::string msg = asciiOnly(text, 512);
  std::vector<uint8_t> buf(ms::AcknowledgmentFixedByteCount + msg.size());
  const size_t n = ms::BuildAcknowledgment(ms::MessageType::Nak, deviceId, muid_, peerMuid, f,
                                           reinterpret_cast<const uint8_t*>(msg.data()), uint16_t(msg.size()),
                                           buf.data(), buf.size());
  ++rejected_;
  send(source, group, buf.data(), n, u8(ms::MessageType::Nak), peerMuid,
       "NAK " + subIdName(originalType) + (msg.empty() ? "" : ": " + msg));
}

void Responder::receive(uint16_t source, uint8_t group, const uint8_t* payload, size_t size) {
  ms::ParsedMessage m;
  if (size < ms::CommonHeaderByteCount) return;
  const auto parsed = ms::Parse(payload, size, m);
  if (!ms::MuidIsUsable(m.SourceMuid) || (m.DeviceId > 0x0F && m.DeviceId < 0x7E)) return;
  ++received_;
  const uint8_t type = u8(m.Type);
  const uint32_t from = m.SourceMuid;
  const bool toUs = m.DestinationMuid == muid_;
  const bool broadcast = m.DestinationMuid == ms::MuidBroadcast;

  const bool management = m.Type == ms::MessageType::Discovery || m.Type == ms::MessageType::InvalidateMuid;
  if (management ? !broadcast || m.DeviceId != ms::DeviceIdFunctionBlock : !toUs) return;
  const bool request = m.Type == ms::MessageType::Discovery || ms::MessageTypeExpectsAResponderAnswer(m.Type);
  if (!m.VersionFormat || (m.VersionFormat & 0x70)) {
    if (request && from != muid_) sendNak(source, group, m.DeviceId, from, type, 0x02, nullptr, "unsupported format");
    return;
  }
  if (parsed != ms::ParseStatus::Ok ||
      (m.VersionFormat >= ms::MessageVersion12 &&
       (m.Type == ms::MessageType::SetProfileOn || m.Type == ms::MessageType::SetProfileOff) &&
       !m.Profile.HasChannelCount)) {
    if (request && from != muid_)
      sendNak(source, group, m.DeviceId, from, type, ms::NakStatusMessageMalformed, nullptr, "malformed inquiry");
    return;
  }

  if (m.Type == ms::MessageType::InvalidateMuid) {
    if (log_) log_(LogEntry{false, source, type, from, "Invalidate MUID " + hex(m.TargetMuid, 7)});
    if (m.TargetMuid == muid_) {
      newMuid();
      pending_.clear();
      subs_.clear();
      if (initiator_) initiator_->reset();
    } else {
      if (initiator_) initiator_->invalidate(m.TargetMuid);
      peers_.erase(m.TargetMuid);
      subs_.erase(std::remove_if(subs_.begin(), subs_.end(), [&](const Subscription& s) { return s.peerMuid == m.TargetMuid; }),
                  subs_.end());
      for (auto it = pending_.begin(); it != pending_.end();)
        it = it->first.first == m.TargetMuid ? pending_.erase(it) : std::next(it);
    }
    return;
  }

  if (m.Type == ms::MessageType::Discovery) {
    if (from == muid_) newMuid();  // someone else has our MUID
    handleDiscovery(source, group, payload, size, from, m.VersionFormat, m.OutputPathId);
    return;
  }

  if (from == muid_) return;
  if (m.Type == ms::MessageType::Nak && m.HasAcknowledgmentFields) {
    const auto& nak = m.Acknowledgment;
    if ((nak.StatusCode == 0x20 && nak.StatusData == 1) || nak.StatusCode == 0x42) {
      const auto it = pending_.find({from, nak.Details[0]});
      if (it != pending_.end() && it->second.type == nak.OriginalMessageType) pending_.erase(it);
      if (nak.StatusCode == 0x20) return;
    }
  }
  if (initiator_ && initiator_->receive(source, group, m, payload, size)) return;
  if (log_) log_(LogEntry{false, source, type, from, subIdName(type)});
  peer(from, source, group);
  if ((m.Type == ms::MessageType::EndpointInquiry || ms::MessageTypeCarriesPropertyExchangeData(m.Type) ||
       m.Type == ms::MessageType::PropertyExchangeCapabilitiesInquiry) &&
      m.DeviceId != ms::DeviceIdFunctionBlock) {
    if (request) sendNak(source, group, m.DeviceId, from, type, 0x03, nullptr, "Function Block address required");
    return;
  }

  switch (m.Type) {
    case ms::MessageType::EndpointInquiry: {
      if (!m.HasEndpointFields || m.Endpoint.Status != ms::EndpointStatusProductInstanceId) {
        sendNak(source, group, m.DeviceId, from, type, ms::NakStatusMessageNotSupported, nullptr, "status not supported");
        return;
      }
      const std::string pid = asciiOnly(id_.productInstanceId, ms::ProductInstanceIdMaximumByteCount);
      std::vector<uint8_t> buf(ms::EndpointReplyFixedByteCount + pid.size());
      const size_t n = ms::BuildEndpointReply(muid_, from, ms::EndpointStatusProductInstanceId,
                                              reinterpret_cast<const uint8_t*>(pid.data()), uint16_t(pid.size()),
                                              buf.data(), buf.size());
      send(source, group, buf.data(), n, u8(ms::MessageType::EndpointReply), from, "Endpoint Reply \"" + pid + "\"");
      return;
    }
    case ms::MessageType::ProfileInquiry:
    case ms::MessageType::SetProfileOn:
    case ms::MessageType::SetProfileOff:
    case ms::MessageType::ProfileDetailsInquiry:
      handleProfile(source, group, m);
      return;
    case ms::MessageType::PropertyExchangeCapabilitiesInquiry: {
      uint8_t buf[64];
      const size_t n = ms::BuildPropertyExchangeCapabilitiesReply(
          muid_, from, kSimultaneousRequests, buf, sizeof buf);
      send(source, group, buf, n, u8(ms::MessageType::PropertyExchangeCapabilitiesReply), from, "PE Capabilities Reply");
      return;
    }
    case ms::MessageType::PropertyGetDataInquiry:
    case ms::MessageType::PropertySetDataInquiry:
    case ms::MessageType::PropertySubscriptionInquiry:
      handlePeChunk(source, group, m, payload);
      return;
    // Replies and reports addressed to us need no answer.
    case ms::MessageType::DiscoveryReply:
    case ms::MessageType::EndpointReply:
    case ms::MessageType::Ack:
    case ms::MessageType::Nak:
    case ms::MessageType::ProfileInquiryReply:
    case ms::MessageType::ProfileEnabledReport:
    case ms::MessageType::ProfileDisabledReport:
    case ms::MessageType::ProfileAddedReport:
    case ms::MessageType::ProfileRemovedReport:
    case ms::MessageType::ProfileDetailsInquiryReply:
    case ms::MessageType::PropertyExchangeCapabilitiesReply:
    case ms::MessageType::PropertyGetDataReply:
    case ms::MessageType::PropertySetDataReply:
    case ms::MessageType::PropertySubscriptionReply:
    case ms::MessageType::PropertyNotify:
    case ms::MessageType::ProcessInquiryCapabilitiesReply:
    case ms::MessageType::MidiMessageReportReply:
    case ms::MessageType::MidiMessageReportEnd:
      return;
    default:
      if (toUs) {
        uint8_t details[5] = {};
        if (m.HasProfileFields && m.Profile.HasProfileId) std::copy(m.Profile.ProfileId, m.Profile.ProfileId + 5, details);
        sendNak(source, group, m.DeviceId, from, type, ms::NakStatusMessageNotSupported, details, "not supported");
      }
      return;
  }
}

void Responder::handleDiscovery(uint16_t source, uint8_t group, const uint8_t* payload, size_t size, uint32_t from,
                                uint8_t version, uint8_t outputPathId) {
  Peer& p = peer(from, source, group);
  // Discovery: header(13) manufacturer(3) family(2) model(2) revision(4) categories(1) max SysEx(4)
  constexpr size_t kMaxSysExOffset = ms::CommonHeaderByteCount + 3 + 2 + 2 + 4 + 1;
  if (size >= kMaxSysExOffset + 4) {
    const uint32_t declared = ms::ReadTwentyEightBitValue(payload + kMaxSysExOffset);
    p.maxSysEx = declared == 0 ? 512u : std::clamp<uint32_t>(declared, 128u, 1u << 20);
  }
  if (log_)
    log_(LogEntry{false, source, u8(ms::MessageType::Discovery), from,
                  "Discovery (max SysEx " + std::to_string(p.maxSysEx) + ", v" + std::to_string(int(version)) + ")"});

  ms::DiscoveryReplyFields f{};
  f.SourceMuid = muid_;
  f.DestinationMuid = from;
  std::copy(id_.manufacturer, id_.manufacturer + 3, f.ManufacturerSysExId);
  f.DeviceFamily = id_.family;
  f.DeviceFamilyModelNumber = id_.model;
  std::copy(id_.softwareRevision, id_.softwareRevision + 4, f.SoftwareRevisionLevel);
  f.CapabilityCategories = ms::CategoryProfileConfiguration | ms::CategoryPropertyExchange;
  f.ReceivableMaximumSysExSize = id_.maxSysEx;
  f.OutputPathId = version >= ms::MessageVersion12 ? outputPathId : 0;
  f.FunctionBlockNumber = 0x7F;
  f.MessageVersion = ms::MessageVersionCurrent;
  uint8_t buf[64];
  const size_t n = ms::BuildDiscoveryReply(f, buf, sizeof buf);
  send(source, group, buf, n, u8(ms::MessageType::DiscoveryReply), from, "Discovery Reply (MUID " + hex(muid_, 7) + ")");
}

void Responder::handleProfile(uint16_t source, uint8_t group, const ms::ParsedMessage& m) {
  const auto profiles = delegate_.profiles();
  const uint32_t from = m.SourceMuid;
  // Our profiles live on the function block (device ID 7F). A channel or group
  // address has none: it gets an empty inquiry reply, or a NAK for Set.
  const bool functionBlock = m.DeviceId == ms::DeviceIdFunctionBlock;

  if (m.Type == ms::MessageType::ProfileInquiry) {
    std::vector<uint8_t> enabled, disabled;
    if (functionBlock) {
      for (size_t i = 0; i < profiles.size(); ++i) {
        auto& list = delegate_.profileEnabled(i) ? enabled : disabled;
        list.insert(list.end(), profiles[i].id, profiles[i].id + 5);
      }
    }
    std::vector<uint8_t> buf(ms::CommonHeaderByteCount + 4 + enabled.size() + disabled.size() + 8);
    const size_t n = ms::BuildProfileInquiryReply(m.DeviceId, muid_, from, enabled.data(), uint16_t(enabled.size() / 5),
                                                  disabled.data(), uint16_t(disabled.size() / 5), buf.data(), buf.size());
    send(source, group, buf.data(), n, u8(ms::MessageType::ProfileInquiryReply), from,
         "Profile Inquiry Reply (" + std::to_string(enabled.size() / 5) + " on, " + std::to_string(disabled.size() / 5) + " off)");
    return;
  }

  const bool on = m.Type == ms::MessageType::SetProfileOn;
  size_t index = profiles.size();
  if (m.HasProfileFields && m.Profile.HasProfileId)
    for (size_t i = 0; i < profiles.size(); ++i)
      if (std::equal(profiles[i].id, profiles[i].id + 5, m.Profile.ProfileId)) index = i;
  if (!functionBlock || index == profiles.size()) {
    sendNak(source, group, m.DeviceId, from, u8(m.Type), 0x04,
            m.HasProfileFields ? m.Profile.ProfileId : nullptr, "profile not supported here");
    return;
  }
  if (m.Type == ms::MessageType::ProfileDetailsInquiry) {
    sendNak(source, group, m.DeviceId, from, u8(m.Type), ms::NakStatusMessageNotSupported,
            m.Profile.ProfileId, "inquiry target not supported");
    return;
  }
  if (on && m.Profile.HasChannelCount && m.Profile.ChannelCount != 0) {
    sendNak(source, group, m.DeviceId, from, u8(m.Type), ms::NakStatusMessageMalformed,
            m.Profile.ProfileId, "Function Block channel count must be zero");
    return;
  }
  const bool state = delegate_.setProfile(index, on);
  reportProfile(index, state);
}

void Responder::reportProfile(size_t index, bool on) {
  const auto profiles = delegate_.profiles();
  if (index >= profiles.size()) return;
  ms::ProfileMessageFields f{};
  f.Type = on ? ms::MessageType::ProfileEnabledReport : ms::MessageType::ProfileDisabledReport;
  f.DeviceId = ms::DeviceIdFunctionBlock;
  f.SourceMuid = muid_;
  f.DestinationMuid = ms::MuidBroadcast;
  std::copy(profiles[index].id, profiles[index].id + 5, f.ProfileId);
  f.ChannelCount = 0;
  f.MessageVersion = ms::MessageVersionCurrent;
  uint8_t buf[64];
  const size_t n = ms::BuildProfileMessage(f, buf, sizeof buf);
  // Reports are broadcast: send to every endpoint we have heard from.
  std::map<std::pair<uint16_t, uint8_t>, bool> sent;
  for (const auto& kv : peers_) {
    if (!sent.emplace(std::make_pair(kv.second.source, kv.second.group), true).second) continue;
    send(kv.second.source, kv.second.group, buf, n, u8(f.Type), ms::MuidBroadcast,
         std::string(on ? "Profile Enabled: " : "Profile Disabled: ") + profiles[index].name);
  }
}

void Responder::handlePeChunk(uint16_t source, uint8_t group, const ms::ParsedMessage& m, const uint8_t* payload) {
  if (!m.HasPropertyExchangeFields) return;
  const auto& pe = m.PropertyExchange;
  const uint32_t from = m.SourceMuid;
  const auto key = std::make_pair(from, pe.RequestId);
  auto replyStatus = [&](int status) {
    Json h = Json::object();
    h.set("status", status);
    sendPe(source, group, from, uint8_t(u8(m.Type) + 1), pe.RequestId, h, "");
  };
  if (pe.ChunkNumber == 1) {
    if (pending_.count(key) || pending_.size() >= kSimultaneousRequests) {
      replyStatus(343);
      return;
    }
    if (pe.ChunkCount == 1) {
      handlePeRequest(source, group, from, u8(m.Type), pe.RequestId,
                      std::string(reinterpret_cast<const char*>(payload + pe.HeaderOffset), pe.HeaderByteCount),
                      std::string(reinterpret_cast<const char*>(payload + pe.DataOffset), pe.DataByteCount));
      return;
    }
    if (m.Type != ms::MessageType::PropertySetDataInquiry || !pe.HeaderByteCount || !pe.DataByteCount) {
      replyStatus(400);
      return;
    }
    // A sender requesting flow control waits for a response before sending
    // the next chunk. Decline that mode before allocating an inquiry.
    const Json header = Json::parse(std::string(reinterpret_cast<const char*>(payload + pe.HeaderOffset), pe.HeaderByteCount));
    if (header["flowControl"].asBool()) {
      replyStatus(406);
      return;
    }
    PendingInquiry fresh;
    fresh.type = u8(m.Type);
    fresh.header.assign(payload + pe.HeaderOffset, payload + pe.HeaderOffset + pe.HeaderByteCount);
    fresh.chunkCount = pe.ChunkCount;
    pending_.emplace(key, std::move(fresh));
  }
  auto it = pending_.find(key);
  if (it == pending_.end()) {
    replyStatus(342);
    return;
  }
  PendingInquiry& q = it->second;
  if (q.type != u8(m.Type) || pe.ChunkNumber != q.nextChunk ||
      (pe.ChunkNumber > 1 && pe.HeaderByteCount != 0) ||
      (pe.ChunkCount != q.chunkCount && !(q.chunkCount == 0 && pe.ChunkCount == pe.ChunkNumber))) {
    pending_.erase(it);
    replyStatus(342);
    return;
  }
  q.lastChunk = std::chrono::steady_clock::now();
  if (q.data.size() + pe.DataByteCount > kMaxInquiryBytes) {
    pending_.erase(it);
    Json h = Json::object();
    h.set("status", 413);
    h.set("message", "request too large");
    sendPe(source, group, from, uint8_t(u8(m.Type) + 1), pe.RequestId, h, "");
    return;
  }
  q.data.insert(q.data.end(), payload + pe.DataOffset, payload + pe.DataOffset + pe.DataByteCount);
  q.nextChunk = uint16_t(pe.ChunkNumber + 1);
  if (pe.ChunkCount == 0 || pe.ChunkNumber < pe.ChunkCount) return;
  const std::string header(q.header.begin(), q.header.end());
  const std::string body(q.data.begin(), q.data.end());
  const uint8_t type = q.type;
  pending_.erase(it);
  handlePeRequest(source, group, from, type, pe.RequestId, header, body);
}

void Responder::handlePeRequest(uint16_t source, uint8_t group, uint32_t from, uint8_t type, uint8_t requestId,
                                const std::string& headerText, const std::string& body) {
  const uint8_t replyType = uint8_t(type + 1);
  std::string error;
  const Json header = Json::parse(headerText, &error);
  Json reply = Json::object();
  if (!error.empty() || !header.isObject()) {
    reply.set("status", 400);
    reply.set("message", "header is not a JSON object");
    sendPe(source, group, from, replyType, requestId, reply, "");
    return;
  }
  const std::string resource = header["resource"].asString("");

  auto finish = [&](const PeReply& r, bool withBody) {
    reply.set("status", r.status);
    if (!r.message.empty()) reply.set("message", asciiOnly(r.message, 512));
    for (const auto& kv : r.extraHeader.members()) reply.set(kv.first, kv.second);
    sendPe(source, group, from, replyType, requestId, reply, withBody && r.status == 200 ? r.body : "");
  };

  if ((header.has("flowControl") && !header["flowControl"].isBool()) ||
      (header.has("setPartial") && !header["setPartial"].isBool()) ||
      (header.has("mutualEncoding") && !header["mutualEncoding"].isString()) ||
      (header.has("mediaType") && !header["mediaType"].isString()))
    return finish(PeReply{400, "", "invalid header field", {}}, false);
  if (header["flowControl"].asBool()) return finish(PeReply{406, "", "", {}}, false);
  if (header["mutualEncoding"].asString("ASCII") != "ASCII" ||
      header["mediaType"].asString("application/json") != "application/json")
    return finish(PeReply{415, "", "", {}}, false);
  if (type == u8(ms::MessageType::PropertyGetDataInquiry)) {
    if (!body.empty()) return finish(PeReply{400, "", "", {}}, false);
    if (resource.empty()) return finish(PeReply{400, "", "no resource", {}}, false);
    return finish(delegate_.get(resource, header), true);
  }
  if (type == u8(ms::MessageType::PropertySetDataInquiry)) {
    if (resource.empty()) return finish(PeReply{400, "", "no resource", {}}, false);
    return finish(delegate_.set(resource, header, body), false);
  }
  // Subscription
  const std::string command = header["command"].asString("");
  if (command == "start") {
    if (resource.empty() || !delegate_.canSubscribe(resource))
      return finish(PeReply{404, "", "resource cannot be subscribed to", {}}, false);
    Subscription s;
    s.id = "sub" + std::to_string(nextSubId_++);
    s.resource = resource;
    s.peerMuid = from;
    subs_.push_back(s);
    PeReply r;
    r.extraHeader = Json::object();
    r.extraHeader.set("subscribeId", s.id);
    return finish(r, false);
  }
  if (command == "end") {
    const std::string sid = header["subscribeId"].asString("");
    const auto before = subs_.size();
    subs_.erase(std::remove_if(subs_.begin(), subs_.end(),
                               [&](const Subscription& s) { return s.peerMuid == from && (s.id == sid || (sid.empty() && s.resource == resource)); }),
                subs_.end());
    return finish(before != subs_.size() ? PeReply{} : PeReply{400, "", "no such subscription", {}}, false);
  }
  return finish(PeReply{400, "", "unknown subscription command", {}}, false);
}

void Responder::sendPe(uint16_t source, uint8_t group, uint32_t to, uint8_t type, uint8_t requestId, const Json& header,
                       const std::string& body) {
  std::string h = header.dump();
  const auto pit = peers_.find(to);
  const uint32_t maxSysEx = pit != peers_.end() ? pit->second.maxSysEx : 512u;
  ms::PropertyReplyChunker c;
  c.Type = static_cast<ms::MessageType>(type);
  c.Resource = reinterpret_cast<const uint8_t*>(body.data());
  c.ResourceByteCount = body.size();
  c.Header = reinterpret_cast<const uint8_t*>(h.data());
  c.HeaderByteCount = uint16_t(std::min<size_t>(h.size(), 0x3FFF));
  if (!c.Plan(maxSysEx)) {
    // Never exceed the receivable SysEx size announced by the peer.
    if (type == u8(ms::MessageType::PropertySubscriptionInquiry)) return;
    h = "{\"status\":413}";
    c.Resource = nullptr;
    c.ResourceByteCount = 0;
    c.Header = reinterpret_cast<const uint8_t*>(h.data());
    c.HeaderByteCount = uint16_t(h.size());
    if (!c.Plan(maxSysEx)) return;
  }
  std::vector<uint8_t> buf(ms::PropertyExchangeFixedByteCount + c.HeaderByteCount + c.FirstChunkDataByteCount +
                           c.LaterChunkDataByteCount + 16);
  const std::string summary = subIdName(type) + " " + h.substr(0, 120) +
                              (body.empty() ? "" : " +" + std::to_string(body.size()) + " bytes") +
                              (c.ChunkCount > 1 ? " in " + std::to_string(c.ChunkCount) + " chunks" : "");
  for (uint16_t i = 1; i <= c.ChunkCount; ++i) {
    const size_t n = c.BuildChunk(i, muid_, to, requestId, buf.data(), buf.size());
    send(source, group, buf.data(), n, type, to, i == 1 ? summary : "");
  }
}

void Responder::notify(const std::string& resource, const std::string& command, const std::string& body) {
  for (const auto& s : subs_) {
    if (s.resource != resource) continue;
    const auto pit = peers_.find(s.peerMuid);
    if (pit == peers_.end()) continue;
    Json h = Json::object();
    h.set("command", command);
    h.set("subscribeId", s.id);
    h.set("resource", resource);
    const uint8_t rid = nextRequestId_;
    nextRequestId_ = uint8_t((nextRequestId_ + 1) & 0x7F);
    sendPe(pit->second.source, pit->second.group, s.peerMuid, u8(ms::MessageType::PropertySubscriptionInquiry), rid, h,
           command == "notify" ? "" : body);
  }
}

void Responder::tick() {
  const auto now = std::chrono::steady_clock::now();
  for (auto it = pending_.begin(); it != pending_.end();) {
    if (now - it->second.lastChunk >= std::chrono::seconds(3)) it = pending_.erase(it);
    else ++it;
  }
}

void Responder::forgetSource(uint16_t source) {
  for (auto it = peers_.begin(); it != peers_.end();) {
    if (it->second.source != source) {
      ++it;
      continue;
    }
    const uint32_t muid = it->first;
    subs_.erase(std::remove_if(subs_.begin(), subs_.end(), [&](const Subscription& s) { return s.peerMuid == muid; }), subs_.end());
    for (auto p = pending_.begin(); p != pending_.end();) p = p->first.first == muid ? pending_.erase(p) : std::next(p);
    it = peers_.erase(it);
  }
}

}  // namespace alembic::ci
