#include "ci/ci_initiator.h"

#include <algorithm>
#include <cstdio>

#include "ci/ci_responder.h"
#include "ci/ms_midici.h"

namespace alembic::ci {

namespace {

constexpr size_t kMaxReplyBytes = 1 << 20;

uint8_t u8(ms::MessageType t) { return static_cast<uint8_t>(t); }

std::string hex(uint32_t v, int digits) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "%0*X", digits, unsigned(v));
  return buf;
}

bool isUpdateCommand(const std::string& c) { return c == "full" || c == "partial" || c == "notify"; }

}  // namespace

Initiator::Initiator(SendFn send, std::function<uint32_t()> muid, uint32_t maxSysEx)
    : send_(std::move(send)), muid_(std::move(muid)), maxSysEx_(std::clamp<uint32_t>(maxSysEx, 512, 1u << 20)) {}

const RemoteDevice* Initiator::device(uint32_t muid) const {
  auto it = devices_.find(muid);
  return it == devices_.end() ? nullptr : &it->second;
}

size_t Initiator::pendingRequests() const {
  size_t n = 0;
  for (const auto& kv : peers_) n += kv.second.queue.size();
  return n;
}

uint8_t Initiator::nextRequestId() {
  requestId_ = uint8_t((requestId_ + 1) & 0x7F);
  return requestId_;
}

void Initiator::sendRaw(uint16_t source, uint8_t group, const uint8_t* bytes, size_t size, uint8_t subId2, uint32_t peer,
                        const std::string& text) {
  if (size == 0) return;
  if (send_) send_(source, group, bytes, size);
  if (log_) log_(true, source, subId2, peer, text);
}

void Initiator::discover(uint16_t source, uint8_t group) {
  ms::DiscoveryReplyFields f{};
  f.SourceMuid = muid_();
  // Identify as Alembic: the same identity the Responder answers with.
  const Identity id;
  std::copy(id.manufacturer, id.manufacturer + 3, f.ManufacturerSysExId);
  f.DeviceFamily = id.family;
  f.DeviceFamilyModelNumber = id.model;
  std::copy(id.softwareRevision, id.softwareRevision + 4, f.SoftwareRevisionLevel);
  f.CapabilityCategories = ms::CategoryProfileConfiguration | ms::CategoryPropertyExchange;
  f.ReceivableMaximumSysExSize = maxSysEx_;
  f.OutputPathId = 0;
  f.MessageVersion = ms::MessageVersionCurrent;
  uint8_t buf[64];
  const size_t n = ms::BuildDiscovery(f, buf, sizeof buf);
  sendRaw(source, group, buf, n, u8(ms::MessageType::Discovery), ms::MuidBroadcast, "Discovery (looking for devices)");
}

void Initiator::handleDiscoveryReply(uint16_t source, uint8_t group, const uint8_t* p, size_t size, uint32_t from) {
  // header(13) manufacturer(3) family(2) model(2) revision(4) categories(1) max SysEx(4)
  constexpr size_t h = ms::CommonHeaderByteCount;
  if (size < h + 16) return;
  const bool known = devices_.count(from) != 0;
  RemoteDevice& d = devices_[from];
  d.muid = from;
  d.source = source;
  d.group = group;
  for (int i = 0; i < 3; ++i) d.manufacturer[i] = p[h + size_t(i)] & 0x7F;
  d.family = uint16_t((p[h + 3] & 0x7F) | ((p[h + 4] & 0x7F) << 7));
  d.model = uint16_t((p[h + 5] & 0x7F) | ((p[h + 6] & 0x7F) << 7));
  for (int i = 0; i < 4; ++i) d.revision[i] = p[h + 7 + size_t(i)] & 0x7F;
  d.categories = p[h + 11] & 0x7F;
  const uint32_t declared = ms::ReadTwentyEightBitValue(p + h + 12);
  d.maxSysEx = declared == 0 ? 512u : std::clamp<uint32_t>(declared, 128u, 1u << 20);
  if (log_)
    log_(false, source, u8(ms::MessageType::DiscoveryReply), from,
         "Discovery Reply from " + hex(from, 7) + (d.isLaunchpadProMidi2() ? " (Launchpad Pro MIDI 2.0)" : "") +
             ", max SysEx " + std::to_string(d.maxSysEx));

  Peer& peer = peers_[from];
  if ((d.categories & ms::CategoryPropertyExchange) && !d.propertyExchange && !peer.capsAsked) {
    // PE Capabilities Inquiry: same layout as the reply, sub-ID 2 0x30.
    uint8_t buf[32];
    const size_t n = ms::BuildPropertyExchangeCapabilitiesReply(muid_(), from, 1, buf, sizeof buf);
    if (n > 3) buf[3] = u8(ms::MessageType::PropertyExchangeCapabilitiesInquiry);
    peer.capsAsked = true;
    peer.capsAskedAt = Clock::now();
    sendRaw(source, group, buf, n, u8(ms::MessageType::PropertyExchangeCapabilitiesInquiry), from, "PE Capabilities");
  }
  if (!known && onDevice_) onDevice_(d, DeviceEvent::Found);
}

bool Initiator::receive(uint16_t source, uint8_t group, const ms::ParsedMessage& m, const uint8_t* payload, size_t size) {
  const uint32_t from = m.SourceMuid;
  switch (m.Type) {
    case ms::MessageType::DiscoveryReply:
      handleDiscoveryReply(source, group, payload, size, from);
      return true;
    case ms::MessageType::PropertyExchangeCapabilitiesReply: {
      auto it = devices_.find(from);
      if (it == devices_.end()) return false;
      RemoteDevice& d = it->second;
      const bool first = !d.propertyExchange;
      d.simultaneousRequests = size > ms::CommonHeaderByteCount ? std::max(1, int(payload[ms::CommonHeaderByteCount] & 0x7F)) : 1;
      d.propertyExchange = true;
      if (log_)
        log_(false, source, u8(m.Type), from, "PE Capabilities Reply: " + std::to_string(d.simultaneousRequests) + " at a time");
      if (first && onDevice_) onDevice_(d, DeviceEvent::Ready);
      pump(from);
      return true;
    }
    case ms::MessageType::PropertyGetDataReply:
    case ms::MessageType::PropertySetDataReply:
    case ms::MessageType::PropertySubscriptionReply:
      return handleReply(m, payload);
    case ms::MessageType::PropertySubscriptionInquiry:
      return handleUpdate(source, group, m, payload);
    case ms::MessageType::Ack: {
      const auto& ack = m.Acknowledgment;
      auto pit = peers_.find(from);
      if (pit == peers_.end() || !m.HasAcknowledgmentFields || ack.StatusCode != 0x10) return false;
      for (auto& r : pit->second.queue) {
        if (r.sent && r.type == ack.OriginalMessageType && r.requestId == ack.Details[0]) {
          r.deadline += std::chrono::milliseconds(100 * ack.StatusData);
          return true;
        }
      }
      return false;
    }
    case ms::MessageType::Nak: {
      auto pit = peers_.find(from);
      if (pit == peers_.end() || !m.HasAcknowledgmentFields) return false;
      for (auto& r : pit->second.queue) {
        if (r.sent && r.type == m.Acknowledgment.OriginalMessageType &&
            r.requestId == m.Acknowledgment.Details[0]) {
          PeResult res;
          res.status = 0;
          res.header = Json::object();
          res.header.set("message", "NAK");
          finish(from, r, std::move(res));
          return true;
        }
      }
      // A NAK to the PE Capabilities Inquiry: assume one request at a time.
      if (m.Acknowledgment.OriginalMessageType == u8(ms::MessageType::PropertyExchangeCapabilitiesInquiry)) {
        auto it = devices_.find(from);
        if (it != devices_.end() && !it->second.propertyExchange) {
          it->second.propertyExchange = true;
          if (onDevice_) onDevice_(it->second, DeviceEvent::Ready);
          pump(from);
        }
        return true;
      }
      return false;
    }
    default:
      return false;
  }
}

bool Initiator::handleReply(const ms::ParsedMessage& m, const uint8_t* payload) {
  if (!m.HasPropertyExchangeFields) return false;
  const auto& pe = m.PropertyExchange;
  auto pit = peers_.find(m.SourceMuid);
  if (pit == peers_.end()) return false;
  auto& q = pit->second.queue;
  auto it = std::find_if(q.begin(), q.end(), [&](const Request& r) {
    return r.sent && r.requestId == pe.RequestId && uint8_t(r.type + 1) == u8(m.Type);
  });
  if (it == q.end()) return false;
  Request& r = *it;
  if (pe.ChunkNumber == 1 && r.nextChunk == 1) {
    r.chunkCount = pe.ChunkCount;
    r.replyHeader.assign(reinterpret_cast<const char*>(payload + pe.HeaderOffset), pe.HeaderByteCount);
    r.replyBody.clear();
    r.nextChunk = 1;
  } else if (pe.ChunkNumber == 0 || pe.ChunkNumber != r.nextChunk || pe.HeaderByteCount != 0 ||
             (pe.ChunkCount != r.chunkCount && !(r.chunkCount == 0 && pe.ChunkCount == pe.ChunkNumber))) {
    PeResult res;
    res.header = Json::object();
    res.header.set("message", "reply chunks out of order");
    finish(m.SourceMuid, r, std::move(res));
    return true;
  }
  if (r.replyBody.size() + pe.DataByteCount > kMaxReplyBytes) {
    PeResult res;
    res.header = Json::object();
    res.header.set("message", "reply too large");
    finish(m.SourceMuid, r, std::move(res));
    return true;
  }
  r.replyBody.append(reinterpret_cast<const char*>(payload + pe.DataOffset), pe.DataByteCount);
  r.nextChunk = uint16_t(pe.ChunkNumber + 1);
  r.deadline = Clock::now() + timeout_;
  if (pe.ChunkCount == 0 || pe.ChunkNumber < pe.ChunkCount) return true;

  PeResult res;
  std::string err;
  res.header = Json::parse(r.replyHeader, &err);
  if (!err.empty() || !res.header.isObject()) res.header = Json::object();
  res.status = res.header["status"].asInt(0);
  res.body = std::move(r.replyBody);
  if (log_)
    log_(false, device(m.SourceMuid) ? device(m.SourceMuid)->source : uint16_t(0), u8(m.Type), m.SourceMuid,
         subIdName(u8(m.Type)) + " " + r.resource + ": " + std::to_string(res.status) +
             (res.body.empty() ? "" : " +" + std::to_string(res.body.size()) + " bytes"));

  // A subscription reply carries the subscribeId we need to recognise updates.
  if (r.type == u8(ms::MessageType::PropertySubscriptionInquiry)) {
    std::string e2;
    const Json h = Json::parse(r.header, &e2);
    const std::string command = h["command"].asString("");
    if (command == "start") {
      auto sit = std::find_if(subs_.begin(), subs_.end(),
                              [&](const Sub& s) { return s.muid == m.SourceMuid && s.resource == r.resource; });
      if (res.status == 200 && sit != subs_.end()) {
        sit->id = res.header["subscribeId"].asString("");
      } else if (sit != subs_.end()) {
        subs_.erase(sit);
      }
    }
  }
  finish(m.SourceMuid, r, std::move(res));
  return true;
}

bool Initiator::handleUpdate(uint16_t source, uint8_t group, const ms::ParsedMessage& m, const uint8_t* payload) {
  if (!m.HasPropertyExchangeFields) return false;
  const auto& pe = m.PropertyExchange;
  const auto key = std::make_pair(m.SourceMuid, pe.RequestId);
  if (pe.ChunkNumber <= 1) {
    const std::string header(reinterpret_cast<const char*>(payload + pe.HeaderOffset), pe.HeaderByteCount);
    std::string err;
    const Json h = Json::parse(header, &err);
    const std::string command = h["command"].asString("");
    const bool responderEnd = command == "end" && h["endedBy"].asString() == "responder";
    if (!err.empty() || (!isUpdateCommand(command) && !responderEnd)) return false;
    Incoming in;
    in.header = header;
    in.source = source;
    in.group = group;
    incoming_[key] = std::move(in);
  }
  auto it = incoming_.find(key);
  if (it == incoming_.end()) return false;
  Incoming& in = it->second;
  if (pe.ChunkNumber > 1 && pe.ChunkNumber != in.nextChunk) {
    incoming_.erase(it);
    return true;
  }
  if (in.body.size() + pe.DataByteCount > kMaxReplyBytes) {
    incoming_.erase(it);
    return true;
  }
  in.body.append(reinterpret_cast<const char*>(payload + pe.DataOffset), pe.DataByteCount);
  in.nextChunk = uint16_t(pe.ChunkNumber + 1);
  if (pe.ChunkCount != 0 && pe.ChunkNumber < pe.ChunkCount) return true;

  std::string err;
  const Json h = Json::parse(in.header, &err);
  const std::string command = h["command"].asString("");
  const std::string sid = h["subscribeId"].asString("");
  std::string resource = h["resource"].asString("");
  int status = 200;
  auto sit = std::find_if(subs_.begin(), subs_.end(), [&](const Sub& s) {
    return s.muid == m.SourceMuid && ((!sid.empty() && s.id == sid) || (sid.empty() && s.resource == resource));
  });
  if (sit == subs_.end()) {
    status = 400;  // not a subscription of ours
  } else {
    resource = sit->resource;
    if (command == "end") subs_.erase(sit);
  }

  // Every update gets a reply (Common Rules for PE: Subscription).
  Json reply = Json::object();
  reply.set("status", status);
  const std::string rh = reply.dump();
  const RemoteDevice* d = device(m.SourceMuid);
  RemoteDevice tmp;
  if (!d) {
    tmp.muid = m.SourceMuid;
    tmp.source = in.source;
    tmp.group = in.group;
    d = &tmp;
  }
  const std::string body = std::move(in.body);
  incoming_.erase(it);
  if (log_)
    log_(false, source, u8(m.Type), m.SourceMuid,
         "PE update (" + command + ") " + (resource.empty() ? sid : resource) +
             (body.empty() ? "" : " +" + std::to_string(body.size()) + " bytes"));
  sendPe(*d, u8(ms::MessageType::PropertySubscriptionReply), pe.RequestId, rh, "");
  if (status == 200 && command != "end" && onUpdate_) onUpdate_(m.SourceMuid, resource, command, body);
  return true;
}

void Initiator::sendPe(const RemoteDevice& d, uint8_t type, uint8_t requestId, const std::string& header,
                       const std::string& body) {
  ms::PropertyReplyChunker c;
  c.Type = static_cast<ms::MessageType>(type);
  c.Resource = reinterpret_cast<const uint8_t*>(body.data());
  c.ResourceByteCount = body.size();
  c.Header = reinterpret_cast<const uint8_t*>(header.data());
  c.HeaderByteCount = uint16_t(std::min<size_t>(header.size(), 0x3FFF));
  if (!c.Plan(d.maxSysEx)) return;
  std::vector<uint8_t> buf(ms::PropertyExchangeFixedByteCount + c.HeaderByteCount + c.FirstChunkDataByteCount +
                           c.LaterChunkDataByteCount + 16);
  const std::string summary = subIdName(type) + " " + header.substr(0, 120) +
                              (body.empty() ? "" : " +" + std::to_string(body.size()) + " bytes");
  for (uint16_t i = 1; i <= c.ChunkCount; ++i) {
    const size_t n = c.BuildChunk(i, muid_(), d.muid, requestId, buf.data(), buf.size());
    sendRaw(d.source, d.group, buf.data(), n, type, d.muid, i == 1 ? summary : "");
  }
}

bool Initiator::enqueue(uint32_t muid, uint8_t type, const std::string& resource, Json header, std::string body,
                        DoneFn done) {
  if (!devices_.count(muid)) return false;
  Request r;
  r.type = type;
  r.resource = resource;
  r.header = header.dump();
  r.body = std::move(body);
  r.done = std::move(done);
  peers_[muid].queue.push_back(std::move(r));
  pump(muid);
  return true;
}

void Initiator::pump(uint32_t muid) {
  auto dit = devices_.find(muid);
  auto pit = peers_.find(muid);
  if (dit == devices_.end() || pit == peers_.end()) return;
  const RemoteDevice& d = dit->second;
  if (!d.propertyExchange) return;  // wait for PE Capabilities (or its timeout)
  int inFlight = 0;
  for (const auto& r : pit->second.queue) inFlight += r.sent ? 1 : 0;
  for (auto& r : pit->second.queue) {
    if (inFlight >= d.simultaneousRequests) break;
    if (r.sent) continue;
    do {
      r.requestId = nextRequestId();
    } while (std::any_of(pit->second.queue.begin(), pit->second.queue.end(), [&](const Request& other) {
      return other.sent && other.requestId == r.requestId;
    }));
    r.sent = true;
    r.deadline = Clock::now() + timeout_;
    ++inFlight;
    sendPe(d, r.type, r.requestId, r.header, r.body);
  }
}

void Initiator::finish(uint32_t muid, Request& r, PeResult res) {
  auto pit = peers_.find(muid);
  if (pit == peers_.end()) return;
  DoneFn done = std::move(r.done);
  auto& q = pit->second.queue;
  for (auto it = q.begin(); it != q.end(); ++it)
    if (&*it == &r) {
      q.erase(it);
      break;
    }
  if (done) done(res);
  pump(muid);
}

bool Initiator::get(uint32_t muid, const std::string& resource, DoneFn done) {
  Json h = Json::object();
  h.set("resource", resource);
  return enqueue(muid, u8(ms::MessageType::PropertyGetDataInquiry), resource, std::move(h), "", std::move(done));
}

bool Initiator::set(uint32_t muid, const std::string& resource, const std::string& jsonBody, DoneFn done, bool partial) {
  Json h = Json::object();
  h.set("resource", resource);
  if (partial) h.set("setPartial", true);
  return enqueue(muid, u8(ms::MessageType::PropertySetDataInquiry), resource, std::move(h), jsonBody, std::move(done));
}

bool Initiator::subscribe(uint32_t muid, const std::string& resource, DoneFn done) {
  if (!devices_.count(muid)) return false;
  if (!subscribed(muid, resource)) subs_.push_back(Sub{muid, resource, ""});
  Json h = Json::object();
  h.set("command", "start");
  h.set("resource", resource);
  return enqueue(muid, u8(ms::MessageType::PropertySubscriptionInquiry), resource, std::move(h), "", std::move(done));
}

bool Initiator::unsubscribe(uint32_t muid, const std::string& resource) {
  auto sit = std::find_if(subs_.begin(), subs_.end(), [&](const Sub& s) { return s.muid == muid && s.resource == resource; });
  if (sit == subs_.end()) return false;
  Json h = Json::object();
  h.set("command", "end");
  h.set("endedBy", "initiator");
  h.set("resource", resource);
  if (!sit->id.empty()) h.set("subscribeId", sit->id);
  subs_.erase(sit);
  return enqueue(muid, u8(ms::MessageType::PropertySubscriptionInquiry), resource, std::move(h), "", nullptr);
}

bool Initiator::subscribed(uint32_t muid, const std::string& resource) const {
  return std::any_of(subs_.begin(), subs_.end(), [&](const Sub& s) { return s.muid == muid && s.resource == resource; });
}

void Initiator::tick(Clock::time_point now) {
  std::vector<uint32_t> ready;
  for (auto& kv : peers_) {
    auto dit = devices_.find(kv.first);
    if (dit == devices_.end()) continue;
    // A device that never answers PE Capabilities: assume one request at a time.
    if (kv.second.capsAsked && !dit->second.propertyExchange && now - kv.second.capsAskedAt > timeout_ / 3) {
      dit->second.propertyExchange = true;
      if (onDevice_) onDevice_(dit->second, DeviceEvent::Ready);
      ready.push_back(kv.first);
    }
    for (auto& r : kv.second.queue) {
      if (r.sent && now > r.deadline) {
        if (log_) log_(false, dit->second.source, r.type, kv.first, subIdName(r.type) + " " + r.resource + ": no reply");
        PeResult res;
        res.header = Json::object();
        res.header.set("message", "no reply");
        finish(kv.first, r, std::move(res));
        break;  // finish() changed the queue; the rest wait for the next tick
      }
    }
  }
  for (uint32_t m : ready) pump(m);
}

void Initiator::dropDevice(uint32_t muid) {
  auto dit = devices_.find(muid);
  if (dit == devices_.end()) return;
  const RemoteDevice gone = dit->second;
  devices_.erase(dit);
  auto pit = peers_.find(muid);
  if (pit != peers_.end()) {
    std::deque<Request> q = std::move(pit->second.queue);
    peers_.erase(pit);
    for (auto& r : q)
      if (r.done) {
        PeResult res;
        res.header = Json::object();
        res.header.set("message", "device went away");
        r.done(res);
      }
  }
  subs_.erase(std::remove_if(subs_.begin(), subs_.end(), [&](const Sub& s) { return s.muid == muid; }), subs_.end());
  for (auto it = incoming_.begin(); it != incoming_.end();) it = it->first.first == muid ? incoming_.erase(it) : std::next(it);
  if (log_) log_(false, gone.source, 0, muid, "Device " + hex(muid, 7) + " gone");
  if (onDevice_) onDevice_(gone, DeviceEvent::Gone);
}

void Initiator::reset() {
  while (!devices_.empty()) dropDevice(devices_.begin()->first);
  incoming_.clear();
  subs_.clear();
}

void Initiator::invalidate(uint32_t muid) { dropDevice(muid); }

void Initiator::forgetSource(uint16_t source) {
  std::vector<uint32_t> gone;
  for (const auto& kv : devices_)
    if (kv.second.source == source) gone.push_back(kv.first);
  for (uint32_t m : gone) dropDevice(m);
}

}  // namespace alembic::ci
