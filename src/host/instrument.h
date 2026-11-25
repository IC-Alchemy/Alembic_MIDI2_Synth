#pragma once
// The instrument: everything above the audio callback and below the UI.
// Owns the engine, the preset bank and the MIDI-CI responder, and is what
// MIDI input, the UI and Property Exchange all talk to.
//
// Threads:
//  - MIDI callbacks: receiveUmp / receiveSysEx (any thread, never blocks long).
//  - control thread (UI timer, CLI loop): everything else, tick() regularly.
//  - audio thread: engine().process().

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ci/ci_responder.h"
#include "ci/sysex7.h"
#include "core/engine.h"
#include "host/presets.h"
#include "host/remote_devices.h"

namespace alembic {

class Instrument : public ci::Delegate {
 public:
  // Payload (7E .. without F0/F7) for endpoint `source` on `group`. The
  // transport decides whether that becomes UMP SysEx7 or MIDI 1.0 SysEx.
  using CiSendFn = std::function<void(uint16_t source, uint8_t group, const uint8_t* payload, size_t size)>;

  explicit Instrument(ci::Identity identity = {}, uint32_t muid = 0);
  ~Instrument() override;

  void prepare(float sampleRate, int maxFrames);
  Engine& engine() { return engine_; }
  PresetBank& presets() { return presets_; }
  ci::Responder& ci() { return *ci_; }
  // MIDI-CI devices we drive as an Initiator (the Launchpad page).
  RemoteDevices& devices() { return *devices_; }
  void setCiSend(CiSendFn fn);

  // --- MIDI in, any thread ---
  // Channel voice and system messages go straight to the engine; SysEx7 is
  // reassembled and queued for MIDI-CI.
  void receiveUmp(const Ump& p);
  // A complete MIDI 1.0 SysEx (F0 .. F7 or without them) from a byte stream.
  void receiveSysEx(uint16_t source, uint8_t group, const uint8_t* data, size_t size);
  // A MIDI endpoint closed or the selection changed.
  void forgetSource(uint16_t source);

  // --- control thread ---
  // Drains MIDI-CI, engine events (program change) and plan garbage; sends
  // subscription updates. Call every 10-50 ms.
  void tick();
  bool loadProgram(int index);
  void loadPatch(const Patch& p);
  int program() const { return program_; }
  // Call after editing engine().edit() (structure) so subscribers hear of it.
  void commitEdit();
  bool setParam(const std::string& moduleId, const std::string& key, float value);
  void setMacro(int index, float value);

  // Profiles (MIDI-CI and the UI share these).
  enum ProfileIndex : size_t { kProfileMpe = 0, kProfileMacroKnobs = 1, kProfileClock = 2, kProfileCount = 3 };
  bool profileOn(size_t i) const { return i < kProfileCount && profileState_[i]; }
  void setProfileFromUi(size_t i, bool on);

  // A bounded log of MIDI-CI traffic for the UI.
  std::vector<ci::LogEntry> ciLog() const;

  // ci::Delegate
  std::vector<ci::Profile> profiles() override;
  bool profileEnabled(size_t index) override;
  bool setProfile(size_t index, bool on) override;
  ci::PeReply get(const std::string& resource, const Json& header) override;
  ci::PeReply set(const std::string& resource, const Json& header, const std::string& body) override;
  bool canSubscribe(const std::string& resource) override;

  // Resource bodies, exposed for tests and the UI.
  Json resourceList() const;
  Json deviceInfo() const;
  Json channelList() const;
  Json programList() const;
  Json controllerList() const;
  Json moduleCatalog() const;
  Json paramValues() const;

 private:
  struct Inbound {
    uint16_t source;
    uint8_t group;
    std::vector<uint8_t> payload;
  };
  void load(const Patch& p, int program);
  void applyProfile(size_t i, bool on);
  void notifyChanges(bool force);

  ci::Identity identity_;
  Engine engine_;
  PresetBank presets_;
  std::unique_ptr<ci::Responder> ci_;
  std::unique_ptr<RemoteDevices> devices_;
  CiSendFn ciSend_;
  int program_ = -1;
  std::array<bool, kProfileCount> profileState_{false, true, true};

  // MIDI-CI inbox (MIDI threads -> control thread).
  std::mutex inboxMutex_;
  ci::SysEx7Assembler assembler_;
  std::deque<Inbound> inbox_;

  // Subscription bookkeeping.
  std::string lastPatchJson_;
  std::map<std::string, float> lastParams_;
  std::chrono::steady_clock::time_point lastNotify_{};
  bool channelDirty_ = false;

  mutable std::mutex logMutex_;
  std::deque<ci::LogEntry> log_;
};

}  // namespace alembic
