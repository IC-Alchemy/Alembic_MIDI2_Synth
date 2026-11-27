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

  // Number of voice lanes the engine runs for this patch.
  int lanes() const;

  PatchModule* find(const std::string& id);
  const PatchModule* find(const std::string& id) const;
  // Effective rate of a module in this patch.
  Rate rateOf(const PatchModule& m) const;
  std::string uniqueId(const std::string& stem) const;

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
