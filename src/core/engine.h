#pragma once
// The engine: runs a compiled patch on the audio thread and turns MIDI 2.0
// (and up-converted MIDI 1.0) into voice lanes.
//
// Threads:
//  - control thread (UI / MIDI-CI): loadPatch, setParam, setPortAmount, readouts, events, collectGarbage.
//  - any thread: sendUmp, command (lock-free queues).
//  - audio thread: process.
//
// A patch compiles into a Plan: nodes in processing order, each holding a
// shared Instance (the module's DSP objects and output buffers). Instances are
// reused across recompiles when the module id, type, rate and part slice are
// unchanged, so editing cables or adding a module never resets what is already
// sounding. Feedback cables are allowed: a node that reads an output not yet
// computed this block gets the previous block's (one-block delay).

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/module.h"
#include "core/patch.h"
#include "core/queue.h"
#include "core/step_sequencer.h"
#include "core/ump.h"
#include "rpdspx86/knob_bank.h"
#include "rpdspx86/parameter_smoother.h"
#include "rpdspx86/perf_meter.h"

namespace alembic {

class MidiClipPlayer;

struct Instance;
struct Plan;

enum class CommandType : uint8_t {
  SetMacro,       // index, value
  SetMacroPage,   // index = page
  Panic,          // all notes off, reset every module
  TransportPlay,  // internal clock
  TransportStop,
  SetMasterGain,  // value (linear)
  SetMpe,         // index = 0/1
  SetTempo,       // value (BPM, internal clock)
  SetGlide,       // value (s)
  SetBendRange,   // value (semitones)
  SetMacroCcs,    // index = 0/1: CC 16-24 drive the macros (hardware knob profile)
  SetClockFollow, // index = 0/1: follow incoming MIDI clock/start/stop
};

struct Command {
  CommandType type = CommandType::Panic;
  int index = 0;
  float value = 0;
};

// Things the audio thread tells the control thread.
enum class EventType : uint8_t { ProgramChange, MpeConfiguration };
struct RecordedController {
  Ump packet;
  uint32_t take = 0;
};
struct EngineEvent {
  EventType type = EventType::ProgramChange;
  int channel = 0;
  int value = 0;    // program, or note
  int bank = -1;    // program change bank (MSB << 7 | LSB) or -1
};

class Engine {
 public:
  Engine();
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Control thread, audio stopped.
  void prepare(float sampleRate, int maxFrames);
  float sampleRate() const { return sampleRate_; }

  // Control thread. Compiles and publishes; the audio thread picks it up at its next block.
  void loadPatch(const Patch& patch);
  const Patch& patch() const { return patch_; }
  // Structural edits: change patch() via edit() then call commit().
  Patch& edit() { return patch_; }
  void commit();
  // Parameter change. Note In configuration recompiles the plan.
  bool setParam(const std::string& moduleId, const std::string& key, float value);
  float param(const std::string& moduleId, const std::string& key) const;
  // Bipolar amount for a non-audio port, without recompiling.
  bool setPortAmount(const std::string& moduleId, const std::string& key, bool input, float amount);
  // UI readout of a module (meters, tuner). 0 if unknown.
  float readout(const std::string& moduleId, int index) const;
  StereoPeaks mixerPeaks(const std::string& moduleId, int channel) const;
  // The stereo bus after the patch's own output processing. These controls
  // belong to the engine and carry across patch loads.
  void setMasterGain(float linear);
  void setMasterPan(float pan);
  void setMasterMuted(bool muted) { masterMuted_.store(muted, std::memory_order_relaxed); }
  float masterGain() const { return masterGain_.load(std::memory_order_relaxed); }
  float masterPan() const { return masterPan_.load(std::memory_order_relaxed); }
  bool masterMuted() const { return masterMuted_.load(std::memory_order_relaxed); }
  StereoPeaks masterPeaks() const { return masterMeter_.peaks(); }
  // Releases plans the audio thread no longer uses. Call regularly.
  void collectGarbage();
  bool popEvent(EngineEvent& e) { return events_.pop(e); }

  // Control thread. The pitch, in 12-EDO semitones, that each MIDI note plays
  // when no pitch attribute or per-note pitch says otherwise (the tuning;
  // core/intonation.h fills it). Starts as the identity. The audio thread picks
  // it up at its next block; held notes move with it.
  void setNoteTable(const std::array<float, 128>& semis);
  const std::array<float, 128>& noteTable() const { return tuneWanted_; }

  // Control thread. The MIDI inputs now open: display name and Ump::source.
  // A Note In whose `source` names an input not in this list never matches
  // (silent) until a later call lists it. Call whenever inputs open or close.
  // Control thread. A part's step sequencer and arpeggiator, by Note In id: kept in
  // patch() and handed to the audio thread without recompiling the plan.
  void setSequencer(const std::string& noteInId, const seq::Settings& settings);
  // Control thread. How scale degrees become note numbers for every part's sequencer.
  void setSequencerScale(const seq::ScaleMap& map);
  // Control thread. The part index (engine order) of a Note In in patch(), or -1.
  int partIndexOf(const std::string& noteInId) const;
  // Any thread. The step each lane of a part's sequencer is on (-1 while it is off),
  // and the grid step it last played.
  int seqCursor(int part, int lane) const;
  int64_t seqStep(int part) const;

  void setInputSources(const std::vector<std::pair<std::string, uint16_t>>& connected);
  // Control thread. True when that Note In names a source not in the last
  // setInputSources list.
  bool noteInSourceMissing(const std::string& noteInId) const;

  // Any thread.
  bool sendUmp(const Ump& p, uint32_t take = 0) { return umpIn_.push(RecordedController{p, take}); }
  bool popRecordedController(RecordedController& event) { return recordedControllers_.pop(event); }
  bool command(const Command& c) { return commands_.push(c); }

  // Audio thread. Writes `frames` samples to left/right (overwrites).
  void process(float* left, float* right, int frames, MidiClipPlayer* clip = nullptr);

  // Status, any thread.
  int activeVoices() const { return activeVoices_.load(std::memory_order_relaxed); }
  float cpuLoad() const { return cpuLoad_.load(std::memory_order_relaxed); }      // 0..1+ of the callback budget
  float cpuPeak() const { return cpuPeak_.load(std::memory_order_relaxed); }
  uint32_t overruns() const { return overruns_.load(std::memory_order_relaxed); }
  float macro(int i) const { return (i >= 0 && i < kMacroCount) ? macroView_[size_t(i)].load(std::memory_order_relaxed) : 0.f; }
  bool macroPickedUp(int i) const { return (i >= 0 && i < kMacroCount) ? macroPicked_[size_t(i)].load(std::memory_order_relaxed) : true; }
  int macroPage() const { return macroPage_.load(std::memory_order_relaxed); }
  float tempo() const { return tempoView_.load(std::memory_order_relaxed); }
  bool externalClock() const { return externalClockView_.load(std::memory_order_relaxed); }
  bool running() const { return runningView_.load(std::memory_order_relaxed); }
  double beatPosition() const { return beatView_.load(std::memory_order_relaxed); }
  bool mpe() const { return mpeView_.load(std::memory_order_relaxed); }
  bool macroCcs() const { return macroCcsView_.load(std::memory_order_relaxed); }
  bool clockFollow() const { return clockFollowView_.load(std::memory_order_relaxed); }
  // Bitmask of MIDI notes currently gated (for the on-screen keyboard), 128 bits.
  bool noteHeld(int note) const;
  uint64_t blocksProcessed() const { return blocks_.load(std::memory_order_relaxed); }

  // Live views for the UI (control thread; values the audio thread refreshes every few blocks).
  // "Focus" is the newest gated voice, else the newest sounding one.
  int focusLane() const { return focusLaneView_.load(std::memory_order_relaxed); }
  uint32_t gatedLanes() const { return gatedLanesView_.load(std::memory_order_relaxed); }
  uint32_t activeLanes() const { return activeLanesView_.load(std::memory_order_relaxed); }
  // Block mean / peak of an output on the module's part focus (or its global instance).
  float outputMean(const std::string& moduleId, int port) const;
  float outputPeak(const std::string& moduleId, int port) const;
  // Block mean of an output on an absolute voice lane (global modules ignore the lane).
  float laneOutput(const std::string& moduleId, int port, int lane) const;
  // Effective normalised value on the module's part focus, or NaN when unmodulated.
  float paramModulated(const std::string& moduleId, int paramIndex) const;
  // True when the module runs on that lane (a global module runs on every lane).
  bool laneOwnedBy(const std::string& moduleId, int lane) const;
  // Whether `part` has received this per-note controller (perNoteSlot, or
  // kPerNoteBendSlot) since the part was made.
  bool perNoteReceived(int part, int slot) const;
  // The module's "cutoff" parameter on a lane, modulation included, in its own
  // units (Hz for the filters). NaN when it has none or doesn't run on that lane.
  float laneCutoff(const std::string& moduleId, int lane) const;

  // Per-lane voice state for the MIDI monitor, any thread (refreshed with the other views).
  struct VoiceView {
    bool active = false, gate = false;
    int note = 0, channel = 0, part = 0;
    float velocity = 0, pressure = 0;
  };
  VoiceView voiceView(int lane) const;
  // The newest `n` samples of the master output (mono), oldest first, for a
  // scope. Any thread; a copy taken while the audio thread writes may tear
  // across one block, which a scope doesn't mind. Returns the count copied.
  static constexpr size_t kScopeSize = 4096;
  size_t copyScope(float* out, size_t n) const;

  // Lane introspection for tests (audio thread data, read only when audio is not running).
  struct LaneView {
    bool active, gate;
    int note;
    float pitchVoct, pressure, timbre, velocity;
  };
  LaneView laneView(int lane) const;

 private:
  friend class MidiClipPlayer;
  struct MidiAddress {
    int channel = 0;
    int clipGroup = -1;  // live input keeps its channel-only addressing
    bool liveInput = false;  // hardware note origin, independent of channel matching
    bool isClip() const { return clipGroup >= 0; }
    size_t clipSlot() const { return size_t(clipGroup * 16 + channel); }
    bool operator==(const MidiAddress& other) const {
      return channel == other.channel && clipGroup == other.clipGroup;
    }
    bool operator!=(const MidiAddress& other) const { return !(*this == other); }
  };
  struct StackNote {
    MidiAddress address;
    int note = 0;
    float velocity = 0, pitchOverride = -1;
    std::array<float, 5> seq{0.5f, 0, 0, 0, 0};  // sequencer values, restored with the note
  };
  struct ClipChannel {
    float bend = 0, bendRange = -1, pressure = 0, timbre = 0.5f;
    uint32_t bendRangeValue = 0;
    float volume = 1, expression = 1;
    bool sustain = false;
  };
  // A per-note controller that came before its note. The next note on takes it.
  struct EarlyPerNote {
    MidiAddress address;
    int note = -1;  // -1 = empty
    bool registered = true;
    int index = 0;
    uint32_t value = 0;
    uint64_t block = 0;
  };
  struct Part {
    int index = 0, firstLane = 0, laneEnd = 1;
    VoiceMode mode = VoiceMode::Poly;
    bool allChannels = true, sustain = false, mpeOn = false;
    bool firmPressure = false;  // Note In "Pressure curve": Firm squares the pressure
    bool mpe() const { return allChannels && mpeOn; }
    std::array<StackNote, 16> noteStack{};
    int noteStackSize = 0;
    std::array<float, 16> chBend{}, chPressure{}, chTimbre{};
    std::array<bool, 16> chTimbreSet{};
    std::array<int, 16> rpnMsb{}, rpnLsb{}, bankMsb{}, bankLsb{};
    std::array<ClipChannel, 16 * 16> clipChannels{};
    float glide = 0.f, bendRange = 2.f, mpeBendRange = 48.f;
    uint32_t bendRangeValue = 2u << 25, mpeBendRangeValue = 48u << 25, mpeConfigValue = 0;
    GlobalInfo global;
    float lastPitchVoct = 0, lastVelocity = 0;
    std::array<float, kBlock> anyGate{}, lastPitch{};
    int focusLane = -1;
    std::array<EarlyPerNote, 32> early{};
    // The sequencer values the next started note takes (neutral for notes from keys).
    std::array<float, seq::kValues> seqStamp{0.5f, 0, 0, 0, 0};
  };
  struct Lane;
  // A part's sequencer on the audio thread, and the mailbox that brings it new settings.
  struct SeqState {
    seq::Generator gen;
    std::array<seq::NoteEvent, 192> events{};
    uint64_t id = 0;
    uint64_t version = 0;  // newest edit applied; an older letter or plan never undoes it
    bool captures = false;
  };
  struct SeqMail {
    std::atomic<bool> ready{false};
    uint64_t id = 0, version = 0, patchLoad = 0;
    seq::Settings settings;
  };
  static constexpr int kGeneratorGroup = -2;  // MidiAddress::clipGroup of sequencer notes
  void flushSequencers();
  void applySequencer(int part, const seq::Settings& settings, uint64_t version);
  void runSequencer(Part& part, int index, bool viewTick);
  bool captureKey(Part& part, MidiAddress address, int note, float velocity, bool on);
  void releaseKeyVoices(Part& part);
  int resolveInputSource(const std::string& name) const;
  void publish(std::shared_ptr<Plan> plan);
  std::shared_ptr<Plan> compile(const Patch& p, const Plan* previous);
  const Instance* viewInstance(const std::string& moduleId) const;

  // Audio thread.
  void processBlock(Plan& plan, float* left, float* right, int frames, MidiClipPlayer* clip);
  void activatePlan(Plan& plan);
  void handleUmp(const Ump& p, uint32_t take = 0);
  bool handleChannelVoice(Part& part, const Ump& p, uint32_t take);
  void handleCommand(const Command& c);
  void noteOn(Part& part, MidiAddress address, int note, float vel, int attrType, uint16_t attr);
  void noteOff(Part& part, MidiAddress address, int note, float relVel);
  void queueLaneRelease(Lane& l, float relVel);
  void releaseLane(Lane& l, float relVel);
  void startLane(Lane& l, MidiAddress address, int note, float vel, bool retrigger, bool glide,
                 float pitchOverride);
  void restoreMonoNote(Lane& l);
  int allocateLane(const Part& part, MidiAddress address, int note);
  float lanePitchSemis(const Lane& l) const;
  static float& channelPressure(Part& part, MidiAddress address);
  // Firm needs a harder press for the top of the range; 0 and 1 stay put.
  static float shapePressure(const Part& part, float x) { return part.firmPressure ? x * x : x; }
  static float channelTimbre(const Part& part, MidiAddress address);
  static float& channelBend(Part& part, MidiAddress address);
  void controlChange(Part& part, MidiAddress address, int cc, float v01, uint32_t raw32);
  void clipControlChange(Part& part, MidiAddress address, int cc, float value);
  bool registeredController(Part& part, MidiAddress address, int bank, int index, uint32_t& value,
                            bool relative = false);
  bool assignableController(int& bank, int& index, uint32_t& value, bool relative);
  void recordController(const Ump& event, int bank, int index, uint32_t value, uint32_t take);
  // Controller indexes above the MIDI range, for the messages that have their own opcode.
  static constexpr int kPolyPressureIndex = 0x100, kPerNoteBendIndex = 0x101;
  static void applyPerNote(Lane& l, bool registered, int index, uint32_t v);
  void holdEarlyPerNote(Part& part, MidiAddress address, int note, bool registered, int index, uint32_t v);
  void takeEarlyPerNote(Part& part, Lane& l);
  void perNoteController(Part& part, MidiAddress address, int note, bool registered, int index, uint32_t v);
  void releaseLiveInput(Part& part);
  void allNotesOff(Part& part, bool hard, bool liveOnly = false);
  void silenceClipVoices(Part& part, const MidiAddress* channel, bool hard);
  void resetClipVoices(bool hard = true);
  void setSustain(Part& part, bool on);
  void setClipSustain(Part& part, MidiAddress address, bool on);
  static void setBendRange(Part& part, float range);
  void syncKnobBank();
  void updateClock(int frames);
  void prepareLanes(Part& part, int frames);
  void finishLanes(Plan& plan, const std::array<float, kMaxLanes>& tapPeaks);
  void resetLaneDsp(Plan& plan, int lane);
  void resetAllDsp(Plan& plan);
  static float blockMeanOf(const float* x, int n);

  // Control-thread state.
  float sampleRate_ = 48000;
  int maxFrames_ = 4096;
  Patch patch_;
  std::vector<std::pair<std::string, uint16_t>> inputSources_;
  uint64_t patchLoad_ = 0;
  uint64_t nextSerial_ = 1;
  std::deque<std::shared_ptr<Plan>> plans_;  // newest at back

  // Hand-over.
  std::atomic<Plan*> pending_{nullptr};
  // The note table: the control thread writes tuneMail_ only while tuneReady_
  // is false; the audio thread copies it out and clears tuneReady_.
  std::array<float, 128> tuneWanted_{}, tuneMail_{};
  bool tunePending_ = false;
  std::atomic<bool> tuneReady_{false};
  void flushNoteTable();
  std::atomic<uint64_t> activeSerial_{0};
  MpscQueue<RecordedController, 2048> umpIn_;
  SpscQueue<RecordedController, 2048> recordedControllers_;
  MpscQueue<Command, 256> commands_;
  SpscQueue<EngineEvent, 256> events_;

  // Audio-thread state.
  Plan* cur_ = nullptr;
  std::vector<std::unique_ptr<Lane>> lanes_;
  int laneCount_ = 1;
  int partCount_ = 1;
  std::array<Part, Patch::kMaxNoteIns> parts_{};
  uint64_t startCounter_ = 0;
  uint32_t noteSerial_ = 0;
  bool mpeProfileOn_ = false;
  bool macroCcs_ = true;
  bool clockFollow_ = true;
  float perNoteBendRange_ = 48.f;
  std::array<float, 128> tune_{};  // note -> semitones (audio thread)
  std::atomic<float> masterGain_{1.f}, masterPan_{0.f};
  std::atomic<bool> masterMuted_{false};
  StereoPeakMeter masterMeter_;
  int masterMeterFrames_ = 0;
  float channelVolume_ = 1.f;
  float gainSmoothedL_ = 1.f, gainSmoothedR_ = 1.f;
  uint64_t blockIndex_ = 0;
  std::array<float, kMacroCount> macros_{};
  std::array<uint32_t, kMacroCount> macroValues_{};
  uint32_t pageControlValue_ = 0;
  rpdspx86::KnobBank<kMacroPages, 8> knobs_;
  int page_ = 0;
  std::atomic<int> focusLaneView_{-1};
  std::atomic<uint32_t> gatedLanesView_{0}, activeLanesView_{0};
  bool knobsDirty_ = false;
  rpdspx86::CallbackPerformanceMeter perf_;
  uint32_t perfBudget_ = 0;

  // Clock.
  bool internalRunning_ = true;
  double internalBeat_ = 0;
  double extBeat_ = 0;
  uint64_t extClocks_ = 0;
  double samplesSinceClock_ = 0;
  double extBpm_ = 120;
  double samplesTotal_ = 0;
  bool extRunning_ = false;
  bool extActive_ = false;
  double extLastSeen_ = -1e9;

  // Step sequencers (audio thread) and their mailboxes (control thread writes when not ready).
  std::array<std::unique_ptr<SeqState>, Patch::kMaxNoteIns> seqs_;
  std::array<std::unique_ptr<SeqMail>, Patch::kMaxNoteIns> seqMail_;
  std::map<std::string, std::pair<seq::Settings, uint64_t>> seqWanted_;  // control thread: waiting for a mailbox
  uint64_t seqVersion_ = 0;  // control thread: counts sequencer edits
  seq::ScaleMap scaleWanted_, scaleMail_;
  bool scalePending_ = false;
  std::atomic<bool> scaleReady_{false};
  double genFrom_ = 0, genTo_ = 0;  // this block's span of the transport, in beats
  bool genRunning_ = false;
  std::array<std::array<std::atomic<int>, seq::kLanes>, Patch::kMaxNoteIns> seqCursorView_{};
  std::array<std::atomic<int64_t>, Patch::kMaxNoteIns> seqStepView_{};

  // Shared constant buffers.
  std::array<float, kBlock> zeros_{}, ones_{};

  // Views.
  std::atomic<int> activeVoices_{0};
  std::atomic<float> cpuLoad_{0}, cpuPeak_{0};
  std::atomic<uint32_t> overruns_{0};
  std::array<std::atomic<float>, kMacroCount> macroView_{};
  std::array<std::atomic<bool>, kMacroCount> macroPicked_{};
  std::atomic<int> macroPage_{0};
  std::atomic<float> tempoView_{120};
  std::atomic<bool> externalClockView_{false}, runningView_{true}, mpeView_{false};
  std::atomic<bool> macroCcsView_{true}, clockFollowView_{true};
  std::atomic<double> beatView_{0};
  std::array<std::atomic<uint64_t>, 2> heldNotes_{};
  struct VoiceSlot {
    std::atomic<uint32_t> bits{0};  // active | gate << 1 | note << 8 | channel << 16 | part << 20
    std::atomic<float> velocity{0}, pressure{0};
  };
  std::array<VoiceSlot, kMaxLanes> voiceViews_{};
  // One bit per slot received, for the UI.
  std::array<std::array<std::atomic<uint64_t>, kPerNoteBendSlot / 64 + 1>, Patch::kMaxNoteIns> perNoteReceived_{};
  std::array<std::atomic<float>, kScopeSize> scope_{};
  std::atomic<uint32_t> scopeWrite_{0};
  std::atomic<uint64_t> blocks_{0};
};

}  // namespace alembic
