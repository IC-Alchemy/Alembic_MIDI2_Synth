#pragma once
// Alembic's MIDI-CI Initiator: finds MIDI-CI devices on the open endpoints and
// talks Property Exchange to them (Get, Set, Subscribe, and the updates a
// subscription brings). Alembic uses it to drive a Launchpad Pro MIDI 2.0's
// scale and play settings, but nothing here is Launchpad specific.
//
// It shares the Responder's MUID (one MUID per device, M2-101-UM 3.4): the
// Responder hands it every reply addressed to us and every subscription update
// a device sends us (Responder::setInitiator). Requests go out one at a time
// per device unless the device's PE Capabilities reply allows more; chunked
// replies and updates are reassembled; a request that gets no reply in a few
// seconds completes with status 0.
//
// Not real-time and not thread-safe: control thread only, like the Responder.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/json.h"

namespace WindowsMidiServicesCapabilityInquiry {
struct ParsedMessage;
}

namespace alembic::ci {

struct RemoteDevice {
  uint32_t muid = 0;
  uint16_t source = 0;  // endpoint
  uint8_t group = 0;
  uint8_t manufacturer[3] = {};
  uint16_t family = 0, model = 0;
  uint8_t revision[4] = {};
  uint8_t categories = 0;
  uint32_t maxSysEx = 512;
  bool propertyExchange = false;  // PE Capabilities settled (reply or timeout)
  int simultaneousRequests = 1;
  bool isLaunchpadProMidi2() const {
    return manufacturer[0] == 0x00 && manufacturer[1] == 0x20 && manufacturer[2] == 0x29 && family == 0x0051;
  }
};

struct PeResult {
  int status = 0;  // 200 OK; 0 = no reply (timeout) or the device went away
  Json header;     // the reply header (object), or null
  std::string body;
};

class Initiator {
 public:
  using SendFn = std::function<void(uint16_t source, uint8_t group, const uint8_t* payload, size_t size)>;
  using DoneFn = std::function<void(const PeResult&)>;
  // A device we subscribe to sent an update: command is "full", "partial" or "notify".
  using UpdateFn = std::function<void(uint32_t muid, const std::string& resource, const std::string& command,
                                      const std::string& body)>;
  enum class DeviceEvent { Found, Ready, Gone };  // Ready: Property Exchange can start
  using DeviceFn = std::function<void(const RemoteDevice&, DeviceEvent)>;
  using LogFn = std::function<void(bool outgoing, uint16_t source, uint8_t subId2, uint32_t peer, const std::string& text)>;
  using Clock = std::chrono::steady_clock;

  // `muid` reads our current MUID (the Responder's: it can change on collision).
  Initiator(SendFn send, std::function<uint32_t()> muid, uint32_t maxSysEx = 4096);

  void setLog(LogFn f) { log_ = std::move(f); }
  void onDevice(DeviceFn f) { onDevice_ = std::move(f); }
  void onUpdate(UpdateFn f) { onUpdate_ = std::move(f); }
  void setTimeout(Clock::duration d) { timeout_ = d; }

  // Broadcasts a Discovery on an endpoint. Devices answer with Discovery Reply.
  void discover(uint16_t source, uint8_t group);

  // Property Exchange. False if the device is unknown. `done` runs on the
  // control thread from receive() or tick().
  bool get(uint32_t muid, const std::string& resource, DoneFn done);
  bool set(uint32_t muid, const std::string& resource, const std::string& jsonBody, DoneFn done, bool partial = false);
  bool subscribe(uint32_t muid, const std::string& resource, DoneFn done);
  bool unsubscribe(uint32_t muid, const std::string& resource);
  bool subscribed(uint32_t muid, const std::string& resource) const;

  // From the Responder: one parsed message addressed to us. Returns true when
  // it was ours (a reply, or an update for a subscription of ours).
  bool receive(uint16_t source, uint8_t group, const ::WindowsMidiServicesCapabilityInquiry::ParsedMessage& m,
               const uint8_t* payload, size_t size);
  // A MUID was invalidated (Invalidate MUID from anyone).
  void invalidate(uint32_t muid);
  void reset();
  // An endpoint went away.
  void forgetSource(uint16_t source);

  // Timeouts and the request queue. Call regularly (UI timer).
  void tick(Clock::time_point now = Clock::now());

  const std::map<uint32_t, RemoteDevice>& devices() const { return devices_; }
  const RemoteDevice* device(uint32_t muid) const;
  size_t pendingRequests() const;

 private:
  struct Request {
    uint8_t type = 0;  // inquiry sub-ID 2
    std::string resource;
    std::string header;  // JSON text
    std::string body;
    DoneFn done;
    uint8_t requestId = 0;
    bool sent = false;
    Clock::time_point deadline{};
    // reply reassembly
    std::string replyHeader, replyBody;
    uint16_t chunkCount = 0;
    uint16_t nextChunk = 1;
  };
  struct Incoming {  // an update (subscription inquiry) arriving in chunks
    std::string header, body;
    uint16_t nextChunk = 1;
    uint16_t source = 0;
    uint8_t group = 0;
  };
  struct Sub {
    uint32_t muid = 0;
    std::string resource;
    std::string id;  // subscribeId the device gave us ("" until the reply)
  };
  struct Peer {
    std::deque<Request> queue;
    Clock::time_point capsAskedAt{};
    bool capsAsked = false;
  };

  bool enqueue(uint32_t muid, uint8_t type, const std::string& resource, Json header, std::string body, DoneFn done);
  void pump(uint32_t muid);
  void sendPe(const RemoteDevice& d, uint8_t type, uint8_t requestId, const std::string& header, const std::string& body);
  void sendRaw(uint16_t source, uint8_t group, const uint8_t* bytes, size_t size, uint8_t subId2, uint32_t peer,
               const std::string& text);
  void handleDiscoveryReply(uint16_t source, uint8_t group, const uint8_t* payload, size_t size, uint32_t from);
  bool handleReply(const ::WindowsMidiServicesCapabilityInquiry::ParsedMessage& m, const uint8_t* payload);
  bool handleUpdate(uint16_t source, uint8_t group, const ::WindowsMidiServicesCapabilityInquiry::ParsedMessage& m,
                    const uint8_t* payload);
  void finish(uint32_t muid, Request& r, PeResult res);
  void dropDevice(uint32_t muid);
  uint8_t nextRequestId();

  SendFn send_;
  std::function<uint32_t()> muid_;
  uint32_t maxSysEx_;
  LogFn log_;
  DeviceFn onDevice_;
  UpdateFn onUpdate_;
  Clock::duration timeout_ = std::chrono::seconds(3);
  std::map<uint32_t, RemoteDevice> devices_;
  std::map<uint32_t, Peer> peers_;
  std::map<std::pair<uint32_t, uint8_t>, Incoming> incoming_;
  std::vector<Sub> subs_;
  uint8_t requestId_ = 0;
};

}  // namespace alembic::ci
