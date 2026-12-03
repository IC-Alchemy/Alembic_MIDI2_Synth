#pragma once
// The patch: modules, cables between their ports, and modulation routes onto
// parameters, plus the voice settings. Plain data, edited on the control
// thread and compiled into an engine plan. Serialised as JSON
// ("format": "alembic.patch").

#include <map>
#include <string>
#include <vector>

#include "core/json.h"
#include "core/module.h"
#include "core/step_sequencer.h"

namespace alembic {

enum class VoiceMode { Poly, Mono, Legato, Drone };
const char* voiceModeName(VoiceMode m);
VoiceMode voiceModeFromName(const std::string& s);

struct PatchModule {
  std::string id;    // unique within the patch, e.g. "osc1"
  std::string type;  // ModuleDef::type
  float x = 0, y = 0;
  bool global = false;  // for rateSelectable types: run once instead of per voice
  std::map<std::string, float> params;  // missing keys use the default
  std::map<std::string, float> inputAmounts{}, outputAmounts{};  // missing keys use zero
  // Note In only: the MIDI input's display name. Empty = any input.
  std::string source{};
  // Every other module: the id of the Note In (part) it belongs to. Empty = the first Note In.
  std::string part{};

  float param(const ModuleDef& d, int index) const;
  float portAmount(const std::string& key, bool input) const;
};

float clampPortAmount(float amount);

struct PortRef {
  std::string module;
  std::string port;
  bool operator==(const PortRef& o) const { return module == o.module && port == o.port; }
};

struct Cable {
  PortRef from;  // an output
  PortRef to;    // an input
};

// Adds `depth` (in the parameter's normalised 0..1 range) times the source's
// block value to a parameter. Depth may be negative.
struct ModRoute {
  PortRef from;   // an output
  PortRef to;     // module + param key
  float depth = 0.25f;
};

// Control-thread description of a part's MIDI filter and allocated lanes.
struct PatchPart {
  const PatchModule* noteIn = nullptr;
  int firstLane = 0, lanes = 0;
  int group = 0, channel = 0;
  VoiceMode mode = VoiceMode::Poly;
};

// A stereo feed to the sound card or to an occupied Final Output input.
struct PatchMixerChannel {
  std::string module;
  int input = -1;  // Direct Output uses -1, Final Output uses a 0-based input pair.
  std::string left, right;  // The modules feeding this pair, when wired to Final Output.
};

// What Patch::addPreset did.
struct PresetMerge {
  bool ok = false;
  std::string error;                  // why nothing changed, when !ok
  std::string firstNoteIn;            // the added preset's first Note In ("" if none)
  int channel = 0;                    // that Note In's channel 1..16 (0 = All or none)
  int finalChannel = -1;              // 0-based Final Output channel its Output feeds (-1 none)
  std::vector<std::string> problems;  // what sanitize() dropped
};

struct Patch {
  std::string name = "Init";
  std::string category = "User";
  int polyphony = 8;  // 1..kMaxLanes (Poly mode)
  VoiceMode voiceMode = VoiceMode::Poly;
  float glide = 0;        // seconds
  float bendRange = 2;    // semitones, channel pitch bend
  float tempo = 120;      // internal clock, BPM
  std::array<float, kMacroCount> macros{};  // initial macro values 0..1
  std::array<std::string, kMacroCount> macroNames{};
  std::vector<PatchModule> modules;
  std::vector<Cable> cables;
  std::vector<ModRoute> mods;
  // Settings for a linked Launchpad, pushed when the patch loads: an object of
  // resource name to members, e.g. {"X-PlayOptions": {"pressureThreshold": "instant"}}.
  // Null when the patch leaves the device alone.
  Json launchpad;
  // The key the patch is played in: a tonic (0..11, semitones above C) and a
  // scale index (core/intonation.h, numbered as the Launchpad firmware numbers
  // them). Loading the patch sets Alembic's intonation to it, which a linked
  // Launchpad follows. -1: the patch leaves the key alone.
  int keyTonic = -1;
  int keyScale = -1;
  // Each part's step sequencer and arpeggiator, by Note In id. A part with no
  // entry has its sequencer off.
  std::map<std::string, seq::Settings> sequencers;

  // Number of voice lanes the engine runs for this patch.
  int lanes() const;

  PatchModule* find(const std::string& id);
  const PatchModule* find(const std::string& id) const;
  // Effective rate of a module in this patch.
  Rate rateOf(const PatchModule& m) const;
  std::string uniqueId(const std::string& stem) const;

  // Note In modules ("parts"), in patch order. Part 0 is the first.
  static constexpr int kMaxNoteIns = 8;
  std::array<PatchPart, kMaxNoteIns> partLayout() const;
  std::vector<std::string> noteIns() const;
  // The Note In id a module belongs to: itself for a Note In, its `part` (or the
  // first Note In) otherwise; empty when the patch has no Note In.
  std::string partOf(const PatchModule& m) const;
  // Adds a Note In set up for a new part and returns its id ("" when there are
  // already kMaxNoteIns). The second one moves the first from All to channel 1.
  // A new one takes the lowest channel free for its source and group, and copies
  // source and group from the last Note In.
  // When the patch then has two or more Note Ins it also calls ensureFinalOutput().
  std::string addNoteIn(float x, float y);

  // Final Output ("io.final"): the one mixer that feeds the sound card when present.
  static constexpr int kFinalChannels = 8;
  const PatchModule* finalOutput() const;
  PatchModule* finalOutput();
  std::vector<PatchMixerChannel> mixerChannels() const;
  // The 0-based Final Output channel whose lK input is cabled from that module's
  // "l" output, else -1.
  int finalChannelOf(const std::string& outputId) const;
  // Adds a Final Output if missing, then cables every Output (io.out) whose "l"
  // goes nowhere into the lowest free channel. Idempotent. Returns its id.
  std::string ensureFinalOutput();
  // Merges another patch (a preset) into this one as extra parts: ids renamed,
  // Note Ins on the next free channels, modules placed below, Outputs into the
  // Final Output. Changes nothing when it fails.
  PresetMerge addPreset(const Patch& other);

  // Cables each unconnected input that wants the note (pitch, gate, velocity)
  // from Note In, or from Last Note for a global module, adding either module if
  // it isn't there yet. The cables are ordinary cables: visible and removable.
  // Returns how many cables were added.
  int wireNoteInputs(const std::string& moduleId);
  int wireAllNoteInputs();
  // Enable unconfigured modulation endpoints for prewired or migrated connections.
  void enableCableAmounts(const Cable& cable);
  void enableModRouteAmounts(const ModRoute& route);
  void enableConnectedAmounts();
  // Version 1 used hidden note normals. Version 3 adds socket amounts and
  // positions for the larger module cards. Version 4 defaults amounts to zero.
  static constexpr int kFormatVersion = 4;

  // Drops anything invalid (unknown types, ports, duplicate singletons, cables into
  // an already-connected input, out-of-range values) and returns what was dropped.
  std::vector<std::string> sanitize();

  Json toJson() const;
  static Patch fromJson(const Json& j, std::vector<std::string>* problems = nullptr);
};

}  // namespace alembic
