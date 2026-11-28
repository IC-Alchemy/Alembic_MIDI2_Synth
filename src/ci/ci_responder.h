#pragma once
// Alembic's MIDI-CI Responder (MIDI-CI 1.2, M2-101-UM; Property Exchange
// M2-103-UM). One MUID for the whole instrument, one function block.
//
//  - Management: Discovery, Inquiry: Endpoint (product instance id),
//    Invalidate MUID (our MUID is replaced on collision), NAK for everything
//    addressed to us that we do not implement.
//  - Profile Configuration: a fixed set of profiles, each switchable on/off
//    through the delegate; Profile Enabled/Disabled reports are broadcast.
//  - Property Exchange: Capabilities, Get, Set (full and partial), Subscribe
//    and our notifications. Requests and replies are chunked against the
//    peer's declared maximum SysEx size; multi-chunk inquiries are
//    reassembled. Only the ASCII mutual encoding is offered.
//
// Messages are parsed with Microsoft's vendored MidiCiMessage.h and built with
// its builders. Not real-time and not thread-safe: feed it from one thread
// (Alembic's control thread). Transport is the caller's: payloads start at 7E
// and exclude F0/F7, so the same object serves UMP SysEx7 and MIDI 1.0 SysEx.

#include <cstddef>
#include <cstdint>
#include <chrono>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/json.h"

namespace WindowsMidiServicesCapabilityInquiry {
struct ParsedMessage;
}

namespace alembic::ci {

class Initiator;

struct Identity {
  uint8_t manufacturer[3] = {0x7D, 0x00, 0x00};  // 0x7D: SysEx ID for non-commercial / educational use
  uint16_t family = 0x0002;
  uint16_t model = 0x0001;
  uint8_t softwareRevision[4] = {0x00, 0x01, 0x00, 0x00};
  uint32_t maxSysEx = 4096;  // Receivable Maximum SysEx Message Size we declare
  std::string productInstanceId = "Alembic";  // printable ASCII, <= 42 bytes
  std::string manufacturerName = "IC Alchemy (non-commercial ID 7D)";
  std::string familyName = "Alembic";
  std::string modelName = "Alembic Modular Synth";
  std::string versionName = "0.1.0";
};

struct Profile {
  uint8_t id[5] = {};
  std::string name;
};

// Property Exchange reply from the delegate.
struct PeReply {
  int status = 200;
  std::string body;     // JSON text (ASCII), empty for none
  std::string message;  // goes into the reply header as "message" when not empty
  Json extraHeader;     // optional additional header fields (object)
};

class Delegate {
 public:
  virtual ~Delegate() = default;
  virtual std::vector<Profile> profiles() = 0;
  virtual bool profileEnabled(size_t index) = 0;
  // Returns the resulting state (a profile may refuse).
  virtual bool setProfile(size_t index, bool on) = 0;

  // `header` is the parsed request header. Resource names are case sensitive.
  virtual PeReply get(const std::string& resource, const Json& header) = 0;
  virtual PeReply set(const std::string& resource, const Json& header, const std::string& body) = 0;
  // Whether subscriptions to `resource` are accepted.
  virtual bool canSubscribe(const std::string& resource) = 0;
};

// What the log shows.
struct LogEntry {
  bool outgoing = false;
  uint16_t source = 0;
  uint8_t subId2 = 0;
  uint32_t peerMuid = 0;
  std::string text;
};

class Responder {
 public:
  // Sends one payload (7E .. without F0/F7) to endpoint `source` on `group`.
  using SendFn = std::function<void(uint16_t source, uint8_t group, const uint8_t* payload, size_t size)>;
  using LogFn = std::function<void(const LogEntry&)>;

  // muid = 0 picks a random usable MUID.
  Responder(Identity identity, Delegate& delegate, SendFn send, uint32_t muid = 0);

  void setLog(LogFn log) { log_ = std::move(log); }
  // Replies addressed to us, and subscription updates from devices we
  // subscribed to, go to this Initiator (which shares our MUID).
  void setInitiator(Initiator* i) { initiator_ = i; }

  // One complete MIDI-CI payload received from `source` on `group`.
  void receive(uint16_t source, uint8_t group, const uint8_t* payload, size_t size);

  // Sends a subscription update to every subscriber of `resource`.
  // command: "full" (body is the whole resource), "partial" (body holds the
  // changed members as JSON pointers), or "notify" (no body; peer re-reads).
  void notify(const std::string& resource, const std::string& command, const std::string& body);
  // Broadcasts a Profile Enabled/Disabled report (call when a profile changes
  // for a reason other than a Set Profile message).
  void reportProfile(size_t index, bool on);

  // A peer went away (endpoint closed): forget its subscriptions and partials.
  void forgetSource(uint16_t source);

  void tick();

  uint32_t muid() const { return muid_; }
  size_t subscriberCount(const std::string& resource) const;
  size_t peerCount() const { return peers_.size(); }
  uint64_t received() const { return received_; }
  uint64_t rejected() const { return rejected_; }

 private:
  struct Peer {
    uint16_t source = 0;
    uint8_t group = 0;
    uint32_t maxSysEx = 512;
  };
  struct Subscription {
    std::string id;
    std::string resource;
    uint32_t peerMuid = 0;
  };
  struct PendingInquiry {
    uint8_t type = 0;
    std::vector<uint8_t> header;
    std::vector<uint8_t> data;
    uint16_t nextChunk = 1;
    uint16_t chunkCount = 0;
    std::chrono::steady_clock::time_point lastChunk{};
  };

  void send(uint16_t source, uint8_t group, const uint8_t* bytes, size_t size, uint8_t subId2, uint32_t peer,
            const std::string& text);
  void sendNak(uint16_t source, uint8_t group, uint8_t deviceId, uint32_t peer, uint8_t originalType,
               uint8_t status, const uint8_t details[5], const std::string& text);
  void handleDiscovery(uint16_t source, uint8_t group, const uint8_t* payload, size_t size, uint32_t peer,
                       uint8_t version, uint8_t outputPathId);
  void handleProfile(uint16_t source, uint8_t group, const ::WindowsMidiServicesCapabilityInquiry::ParsedMessage& m);
  void handlePeChunk(uint16_t source, uint8_t group, const ::WindowsMidiServicesCapabilityInquiry::ParsedMessage& m, const uint8_t* payload);
  void handlePeRequest(uint16_t source, uint8_t group, uint32_t peer, uint8_t type, uint8_t requestId,
                       const std::string& header, const std::string& body);
  void sendPe(uint16_t source, uint8_t group, uint32_t peer, uint8_t type, uint8_t requestId, const Json& header,
              const std::string& body);
  void newMuid();
  Peer& peer(uint32_t muid, uint16_t source, uint8_t group);

  Identity id_;
  Delegate& delegate_;
  SendFn send_;
  LogFn log_;
  Initiator* initiator_ = nullptr;
  uint32_t muid_ = 0;
  uint32_t rng_ = 0;
  std::map<uint32_t, Peer> peers_;
  std::map<std::pair<uint32_t, uint8_t>, PendingInquiry> pending_;  // (peer muid, request id)
  std::vector<Subscription> subs_;
  uint32_t nextSubId_ = 1;
  uint8_t nextRequestId_ = 0;
  uint64_t received_ = 0, rejected_ = 0;
};

// Helpers shared with tests and the UI.
std::string subIdName(uint8_t subId2);
std::string profileIdText(const uint8_t id[5]);

}  // namespace alembic::ci
