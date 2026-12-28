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
#include <atomic>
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
#include "core/intonation.h"
#include "core/midi_log.h"
#include "core/midi_monitor.h"
#include "core/midi_recorder.h"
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
  // Shows or hides the archived factory presets in the bank. The loaded patch
  // stays; its program number follows it, or becomes -1 if its preset is hidden.
  void setShowArchivedPresets(bool on);
  ci::Responder& ci() { return *ci_; }
  // MIDI-CI devices we drive as an Initiator (the Launchpad page).
  RemoteDevices& devices() { return *devices_; }
  void setCiSend(CiSendFn fn);

  // Host clock in microseconds, on the same base as Ump::timeMicros from the
  // MIDI backends (Windows: QPC). Defaults to steady_clock. Set before MIDI opens.
  using ClockFn = std::function<uint64_t()>;
  void setClock(ClockFn fn);
  uint64_t clockMicros() const { return clock_(); }
  // Records what receiveUmp sees (hardware input and the on-screen keyboard).
  MidiRecorder& recorder() { return recorder_; }
  std::shared_ptr<MidiClip> stopRecording();

  // --- MIDI in, any thread ---
  // Channel voice and system messages go straight to the engine; SysEx7 is
  // reassembled and queued for MIDI-CI.
  void receiveUmp(const Ump& p);
  // A complete MIDI 1.0 SysEx (F0 .. F7 or without them) from a byte stream.
  void receiveSysEx(uint16_t source, uint8_t group, const uint8_t* data, size_t size);
  // Ends what a lost input was holding (HeldNotes::release). Goes to the engine
  // and a running recording; the monitor and the log only show what devices sent.
  void releaseUmp(const Ump& p);
  // A MIDI endpoint closed or the selection changed.
  void forgetSource(uint16_t source);

  // The MIDI monitor's feed: every packet receiveUmp and receiveSysEx see
  // (SysEx as SysEx7 UMP), timestamped. Lock-free; the control thread drains it.
  monitor::Tap& monitorTap() { return *monitorTap_; }
  // The CSV log of the same packets (start / stop from the control thread).
  MidiLog& midiLog() { return *midiLog_; }
  // Packets handed to the engine's input queue, and those it had no room for.
  uint64_t engineEventsSent() const { return engineSent_.load(std::memory_order_relaxed); }
  uint64_t engineEventsDropped() const { return engineDropped_.load(std::memory_order_relaxed); }

  // --- control thread ---
  // The MIDI inputs now open: display name (UTF-8) and Ump::source. Each Note In
  // that names a source listens only to that input; one not listed is silent.
  void setInputSources(const std::vector<std::pair<std::string, uint16_t>>& connected) {
    engine_.setInputSources(connected);
  }
  // True when that Note In names a source that is not connected (the UI warns).
  bool noteInSourceMissing(const std::string& noteInId) const { return engine_.noteInSourceMissing(noteInId); }
  // Drains MIDI-CI, engine events (program change) and plan garbage; sends
  // subscription updates. Call every 10-50 ms.
  void tick();
  bool loadProgram(int index);
  void loadPatch(const Patch& p);
  // Adds preset `index` to the current patch (Patch::addPreset) and commits it.
  PresetMerge addPreset(int index);
  int program() const { return program_; }
  uint64_t patchLoadRevision() const { return patchLoadRevision_; }
  // Call after editing engine().edit() (structure) so subscribers hear of it.
  void commitEdit();
  bool setParam(const std::string& moduleId, const std::string& key, float value);
  void setMacro(int index, float value);
  /** Select a macro knob in the UI. Pass -1 to clear the selection. */
  void selectMacroFromUi(int index) { selectedMacro_ = index >= 0 && index < kMacroCount ? index : -1; }
  int selectedMacro() const { return selectedMacro_; }

  // --- intonation (core/intonation.h), control thread ---
  // The tuning, tonic, A4 and scale Alembic plays in. Plain MIDI notes play
  // the setting's pitches; a note with a MIDI 2.0 pitch attribute keeps its
  // own. Invalid fields are coerced (an unoffered scale becomes the tuning's
  // default).
  const intonation::Setting& intonation() const { return intonation_; }
  void setIntonation(const intonation::Setting& s);
  // Linked (the default): Alembic and the first Launchpad with intonation
  // share one setting over MIDI-CI. A change on either side shows on the
  // other. When a Launchpad appears, Alembic takes its setting; turning the
  // link on sends Alembic's setting to it.
  enum class Link { Off, NoDevice, Waiting, OldFirmware, Linked };
  bool intonationLinked() const { return link_; }
  void setIntonationLink(bool on);
  Link linkState() const { return linkState_; }
  uint32_t linkedDevice() const { return linkMuid_; }
  // Bumps whenever the setting changes, from either side.
  uint64_t intonationRevision() const { return intonationRevision_; }
  // While linked, a patch with Launchpad settings (Patch::launchpad) or a key
  // (Patch::keyScale) sends them to the linked Launchpad when it loads, when
  // the link is turned on and when a Launchpad appears. Members the device doesn't list are skipped. Bumps
  // each time settings go out.
  uint64_t launchpadPushes() const { return launchpadPushes_; }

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
  bool applyProfile(size_t i, bool on);
  void notifyChanges(bool force);
  void drainRecordedControllers();
  void applyIntonation(const intonation::Setting& s);
  void syncIntonation();
  void syncLaunchpad();
  void rememberKey();

  void toEngine(const Ump& p, uint32_t take = 0);
  void playChannelVoice(const Ump& in, const Ump& stamped);
  void observe(const Ump& p) {
    monitorTap_->push(p);
    midiLog_->log(p);
  }

  ci::Identity identity_;
  Engine engine_;
  std::unique_ptr<monitor::Tap> monitorTap_ = std::make_unique<monitor::Tap>();
  std::unique_ptr<MidiLog> midiLog_ = std::make_unique<MidiLog>();
  std::atomic<uint64_t> engineSent_{0}, engineDropped_{0};
  PresetBank presets_;
  std::unique_ptr<ci::Responder> ci_;
  std::unique_ptr<RemoteDevices> devices_;
  CiSendFn ciSend_;
  ClockFn clock_;
  MidiRecorder recorder_;
  int program_ = -1;
  uint64_t patchLoadRevision_ = 0;
  std::array<bool, kProfileCount> profileState_{false, true, true};

  // MIDI-CI inbox (MIDI threads -> control thread).
  std::mutex inboxMutex_;
  ci::SysEx7Assembler assembler_;
  std::deque<Inbound> inbox_;

  // Subscription bookkeeping.
  std::string lastPatchJson_;
  std::map<std::string, float> lastParams_;
  int selectedMacro_ = -1;  // UI state, independent of MIDI edits to macro values
  std::chrono::steady_clock::time_point lastNotify_{};
  bool channelDirty_ = false;

  // Intonation and the Launchpad link.
  intonation::Setting intonation_;
  uint64_t intonationRevision_ = 1;
  bool link_ = true;
  Link linkState_ = Link::NoDevice;
  uint32_t linkMuid_ = 0;
  bool haveRemote_ = false;       // lastRemote_ holds the linked device's setting
  intonation::Setting lastRemote_;
  bool pushPending_ = false;      // a local change to send
  bool pushOnLink_ = false;       // the link was just turned on: Alembic's setting wins
  Json launchpad_;                // the loaded patch's Launchpad settings
  bool launchpadPending_ = false; // send them to the linked device
  uint32_t launchpadMuid_ = 0;    // the device they last went to
  uint64_t launchpadPushes_ = 0;

  mutable std::mutex logMutex_;
  std::deque<ci::LogEntry> log_;
};

}  // namespace alembic
