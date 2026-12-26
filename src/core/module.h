#pragma once
// Module system. A module type (ModuleDef) wraps one or more rpDSPx86 classes or
// recipes behind named ports and parameters. The engine instantiates a type
// once per voice lane (Rate::Voice) or once for the whole instrument
// (Rate::Global) and calls process() on fixed 32-sample blocks.
//
// Signals are plain floats. Pitch inputs use 1.0 per octave with 0.0 = C4
// (261.63 Hz), like a modular's V/oct. Gates are > 0.5 high. Audio is nominal +/-1.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/per_note.h"
#include "core/stereo_peaks.h"

namespace alembic {

inline constexpr int kBlock = 32;
inline constexpr int kMaxLanes = 16;
inline constexpr int kMaxPorts = 16;
inline constexpr int kMaxParams = 32;
inline constexpr int kMacroPages = 4;
inline constexpr int kMacroCount = kMacroPages * 8;  // four pages of eight (rpdspx86::KnobBank<4, 8>)
inline constexpr float kC4Hz = 261.625565f;

enum class Rate : uint8_t { Voice, Global };

enum class Curve : uint8_t {
  Linear,  // min..max
  Exp,     // log-scaled (frequencies, times); min must be > 0
  Int,     // integer steps
  Enum,    // integer index into labels
  Toggle,  // 0 / 1
};

struct ParamSpec {
  std::string key;
  std::string name;
  float min = 0, max = 1, def = 0;
  Curve curve = Curve::Linear;
  std::string unit;
  std::vector<std::string> labels;  // Enum
  bool modulatable = true;

  float clampValue(float v) const;
  float toNorm(float v) const;    // natural -> 0..1
  float fromNorm(float n) const;  // 0..1 -> natural (quantised for Int/Enum/Toggle)
  std::string format(float v) const;
};

enum class PortKind : uint8_t { Audio, Cv, Gate, Pitch };

// What an unconnected input reads: Zero or One. Pitch, Gate and Velocity read
// zero too; they only say which Note In output the input usually wants, so the
// patch can cable it visibly when the module is added (Patch::wireNoteInputs).
// Nothing reaches a module from MIDI unless a cable or a mod route shows it.
enum class Normal : uint8_t { Zero, Pitch, Gate, Velocity, One };

struct PortSpec {
  std::string key;
  std::string name;
  PortKind kind = PortKind::Audio;
  Normal normal = Normal::Zero;
  int paramIndex = -1;  // virtual input routed to params instead of ProcessArgs::in
};

// What a voice lane knows about the note it plays. Filled by the engine.
struct LaneInfo {
  int index = 0;
  bool gate = false;
  bool triggered = false;      // a new note started at the start of this block
  float pitchVoct = 0;         // smoothed, includes per-note and channel bend
  float velocity = 0;          // 0..1 (16-bit MIDI 2.0 velocity)
  float releaseVelocity = 0;   // 0..1
  float pressure = 0;          // 0..1 smoothed per-note pressure
  float timbre = 0;            // 0..1 smoothed per-note timbre (APNC 74 / CC74)
  float perNoteMod = 0;        // 0..1 registered per-note controller #1
  float perNoteVolume = 1;     // registered per-note controller #7
  float perNotePan = 0;        // -1..1 registered per-note controller #10
  const PerNoteValues* perNote = nullptr;  // every per-note controller the note received
  float noteBend = 0;          // semitones moved since the note started, by per-note messages
  float random = 0;            // -1..1 fixed per note
  int note = 60;
  uint32_t noteSerial = 0;
  // The step sequencer's values for this note: Filter (0.5 = none), Mod A..D.
  // Neutral unless the part's sequencer or arpeggiator started the note.
  std::array<float, 5> seq{0.5f, 0, 0, 0, 0};
  // Per-sample smoothed streams for this block (written by the engine).
  const float* pitchBlock = nullptr;
  const float* pressureBlock = nullptr;
  const float* timbreBlock = nullptr;
};

// Part state and shared transport and macros for this block.
struct GlobalInfo {
  float sampleRate = 48000;
  uint64_t blockIndex = 0;
  float modWheel = 0, breath = 0, expression = 1, sustain = 0;
  float channelPressure = 0;
  float pitchBendSemis = 0;
  std::array<float, kMacroCount> macros{};
  float tempoBpm = 120;
  bool running = false;     // transport (MIDI Start/Stop, or the internal clock)
  double beatPosition = 0;  // quarter notes since start, at block start
  int activeVoices = 0;
  // The most recent note (for global modules, via Last Note).
  const float* lastPitchBlock = nullptr;  // V/oct, per sample
  const float* anyGateBlock = nullptr;    // 1 while any voice is gated
  float lastVelocity = 0;
  float maxPressure = 0;                  // highest per-note pressure among gated voices
  // The part's step sequencer lanes as they step (Filter, Mod A..D), neutral when it is off.
  std::array<float, 5> seqLive{0.5f, 0, 0, 0, 0};
};

struct ProcessArgs {
  float sampleRate = 48000;
  int frames = kBlock;
  const float* in[kMaxPorts] = {};     // never null: unconnected inputs read zeros
  bool connected[kMaxPorts] = {};
  float* out[kMaxPorts] = {};
  const float* p = nullptr;            // effective (modulated) parameter values, natural units
  const LaneInfo* lane = nullptr;      // null for global modules
  const GlobalInfo* global = nullptr;
  // Gate-driven parameters can split a block into spans. These retain the
  // original control-rate window; ordinary standalone calls need not set them.
  int blockFrames = 0;
  int blockOffset = 0;
  const float* blockIn[kMaxPorts] = {};
  int fullFrames() const { return blockFrames > 0 ? blockFrames : frames; }
  bool firstSpan() const { return blockOffset == 0; }
  bool lastSpan() const { return blockOffset + frames == fullFrames(); }
  const float* fullInput(int port) const { return blockIn[port] ? blockIn[port] : in[port]; }
};

class ModuleDsp {
 public:
  virtual ~ModuleDsp() = default;
  virtual void prepare(float sampleRate) = 0;
  virtual void reset() {}
  virtual void process(ProcessArgs& a) = 0;
  // Optional readout for the UI (meters, tuner). Written on the audio thread, read anywhere.
  virtual float readout(int /*index*/) const { return 0; }
  // Stereo peak after the channel controls, before any output soft clipping.
  virtual StereoPeaks mixerPeaks(int /*channel*/) const { return {}; }
};

struct ModuleDef {
  std::string type;      // stable id used in patches, e.g. "osc.bspline"
  std::string name;      // UI title
  std::string category;  // Sources, Physical, Filters, Shapers, Envelopes, Modulation, Utility, Effects, Sequencing, I/O
  std::string wraps;     // the rpDSPx86 classes / recipes inside
  std::string help;      // one line for the UI
  Rate rate = Rate::Voice;
  std::vector<PortSpec> inputs;
  std::vector<PortSpec> outputs;
  std::vector<ParamSpec> params;
  int readouts = 0;
  bool singleton = false;  // at most one per patch (e.g. Output)
  bool rateSelectable = false;  // a patch may run it per voice or once (modulators, utilities)
  std::function<std::unique_ptr<ModuleDsp>()> make;

  int inputIndex(const std::string& key) const;
  int dspInputCount() const;
  int outputIndex(const std::string& key) const;
  int paramIndex(const std::string& key) const;
};

// The registry is built once on first use and never changes.
const std::vector<ModuleDef>& moduleRegistry();
const ModuleDef* findModule(const std::string& type);
std::string paramPortKey(const std::string& key);

// Helpers shared by the module implementations.
float voctToHz(float voct);
float hzToVoct(float hz);

}  // namespace alembic
