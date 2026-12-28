#pragma once
// Internal to the factory preset files (presets*.cpp): a terse way to write a
// patch. m() adds a module, c() a cable ("id.port"), r() a modulation route
// ("id.port" -> "id.param"), knob() a macro that is centred on the patch.

#include <algorithm>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "core/patch.h"
#include "host/presets.h"

namespace alembic::presetdetail {

// What sanitize() dropped while building the factory set (tests check it is empty).
std::vector<std::string>& problemLog();

// Oversampling for the factory presets' filt.moog ladders (0 = 2x, 1 = 4x, 2 = 8x).
inline constexpr float kMoogQuality = 1;
// Factory reverbs and delays are written at full strength and eased back by
// done(): less wet, shorter tails, fewer repeats.
constexpr float kSpaceMix = 0.75f;
constexpr float kSpaceTail = 0.85f;  // delay feedback and reverb decay

// Factory patches play with the Note In's Firm pressure curve (pressure
// squared). A pad that stays silent below a quarter of the physical pressure
// therefore starts at 1/16 of the curved value.
constexpr float kPadStart = 0.25f * 0.25f;
constexpr float kPadScale = 1.f / (1.f - kPadStart);
constexpr float kPadOffset = -kPadStart * kPadScale;

class B {
 public:
  B(const char* name, const char* category) {
    p_.name = name;
    p_.category = category;
  }
  B& poly(int n) { p_.polyphony = n; return *this; }
  B& mode(VoiceMode m) { p_.voiceMode = m; return *this; }
  B& glide(float s) { p_.glide = s; return *this; }
  B& tempo(float bpm) { p_.tempo = bpm; return *this; }
  B& bend(float semis) { p_.bendRange = semis; return *this; }
  B& m(const char* id, const char* type, std::initializer_list<std::pair<const char*, float>> params = {},
       bool global = false) {
    PatchModule pm;
    pm.id = id;
    pm.type = type;
    pm.global = global;
    for (const auto& kv : params) pm.params[kv.first] = kv.second;
    p_.modules.push_back(std::move(pm));
    return *this;
  }
  B& c(const char* from, const char* to) {
    p_.cables.push_back(Cable{ref(from), ref(to)});
    return *this;
  }
  B& r(const char* from, const char* to, float depth) {
    p_.mods.push_back(ModRoute{ref(from), ref(to), depth});
    return *this;
  }
  // The part's step sequencer or arpeggiator (by its Note In's id).
  B& sequencer(const char* noteIn, const seq::Settings& s) {
    p_.sequencers[noteIn] = s;
    return *this;
  }
  B& macro(int i, float value, const char* name) {
    p_.macros[size_t(i)] = value;
    p_.macroNames[size_t(i)] = name;
    return *this;
  }
  // A macro (0-based, page A) that starts at `value` and moves each target by
  // `depth` (normalised) per unit. The targets' patch values are shifted so
  // the sound at `value` is exactly the one written in m(): turning the knob
  // either way from there goes darker/brighter, less/more. Adds the Macros
  // module the first time.
  B& knob(int i, const char* name, float value, std::initializer_list<std::pair<const char*, float>> targets) {
    if (!p_.find("mac")) m("mac", "io.macros", {}, true);
    macro(i, value, name);
    const std::string src = "mac.m" + std::to_string(i + 1);
    for (const auto& t : targets) {
      r(src.c_str(), t.first, t.second);
      centred_.push_back(Centre{ref(t.first), t.second * value});
    }
    return *this;
  }
  // The usual ending: voice module -> fx chain -> io.out.
  B& out(const char* voiceId, std::initializer_list<const char*> fx, float vol = -3) {
    m("out", "io.out", {{"vol", vol}});
    std::string prev = voiceId;
    for (const char* f : fx) {
      c((prev + ".l").c_str(), (std::string(f) + ".l").c_str());
      c((prev + ".r").c_str(), (std::string(f) + ".r").c_str());
      prev = f;
    }
    c((prev + ".l").c_str(), "out.l");
    c((prev + ".r").c_str(), "out.r");
    return *this;
  }
  Patch done() {
    easeSpace();
    for (const auto& ce : centred_) centre(ce);
    p_.wireAllNoteInputs();  // MIDI reaches modules only through visible cables
    for (auto& m : p_.modules)
      if (m.type == "io.note") m.params["pcurve"] = 1.f;
    for (const auto& s : p_.sanitize()) problemLog().push_back(p_.name + ": " + s);
    p_.enableConnectedAmounts();
    autoLayout(p_);
    return p_;
  }

 private:
  struct Centre {
    PortRef target;
    float offset;  // normalised amount the macro adds at its starting value
  };
  // How much a reverb or delay parameter is eased back; 1 for everything else.
  float spaceTrim(const std::string& moduleId, const std::string& key) const {
    const PatchModule* pm = p_.find(moduleId);
    if (!pm) return 1.f;
    const bool reverb = pm->type == "fx.dark" || pm->type == "fx.room";
    bool delay = pm->type == "fx.delay" || pm->type == "fx.bbd";
    if (pm->type == "fx.tape") {  // a very short tape is a wow effect, not an echo
      const auto ms = pm->params.find("ms");
      delay = ms == pm->params.end() || ms->second >= 100.f;
    }
    if ((reverb || delay) && key == "mix") return kSpaceMix;
    if (delay && key == "fb") return kSpaceTail;
    if (pm->type == "fx.dark" && key == "decay") return kSpaceTail;
    return 1.f;
  }
  void easeSpace() {
    for (auto& pm : p_.modules) {
      const ModuleDef* d = findModule(pm.type);
      if (!d) continue;
      for (const char* key : {"mix", "fb", "decay"}) {
        const float trim = spaceTrim(pm.id, key);
        const int i = d->paramIndex(key);
        if (trim != 1.f && i >= 0) pm.params[key] = d->params[size_t(i)].clampValue(pm.param(*d, i) * trim);
      }
    }
    // Modulation into a wet level or feedback shrinks with it (decay is
    // exponential, so its routes are left alone).
    auto depthTrim = [&](const PortRef& to) { return to.port == "decay" ? 1.f : spaceTrim(to.module, to.port); };
    for (auto& route : p_.mods) route.depth *= depthTrim(route.to);
    for (auto& ce : centred_) ce.offset *= depthTrim(ce.target);
  }
  void centre(const Centre& ce) {
    PatchModule* pm = p_.find(ce.target.module);
    const ModuleDef* d = pm ? findModule(pm->type) : nullptr;
    const int i = d ? d->paramIndex(ce.target.port) : -1;
    if (i < 0) return;  // sanitize() reports the bad route
    const ParamSpec& spec = d->params[size_t(i)];
    if (spec.curve != Curve::Linear && spec.curve != Curve::Exp) return;
    const float n = spec.toNorm(pm->param(*d, i)) - ce.offset;
    if (n < -1e-4f || n > 1.0001f)  // the knob's start would not land on the written value
      problemLog().push_back(p_.name + ": knob cannot centre on " + ce.target.module + "." + ce.target.port);
    pm->params[spec.key] = spec.fromNorm(std::clamp(n, 0.f, 1.f));
  }
  static PortRef ref(const char* s) {
    const std::string t = s;
    const auto dot = t.find('.');
    return PortRef{t.substr(0, dot), dot == std::string::npos ? "" : t.substr(dot + 1)};
  }
  Patch p_;
  std::vector<Centre> centred_;
};

// Shared by the multipart groups (presets_multi.cpp).
// Renames module `from` to `to` everywhere, first moving aside a module already called `to`.
void renameModule(Patch& p, std::string from, const std::string& to);
// The first module of `type` in part `role`, or null.
const PatchModule* partModule(const Patch& p, const char* type, const char* role);

// Shared by the pressure groups (presets_pressure.cpp). A pad whose voice is
// silent until a note's pressure passes a quarter, then opens with it: Note In
// press -> util.cv "pressure" (0 below 25%, 0..1 above) -> util.vca "amp",
// `source` -> amp -> io.voice "voice", with an ADSR "env" on the voice level.
B pressurePad(const char* name, const char* source, float attack, float release,
              float level, float spread, bool squared = false);
// The strongest held note's pressure opens the shared "delay": more feedback and wet level.
B& pressureEcho(B& b, float feedbackDepth, float wetDepth);

// The original preset groups (all archived except the pressure pads), in
// their old program order after the first presets in presets.cpp.
void addPico2SeqPresets(std::vector<Patch>& v);
void addLibraryPresets(std::vector<Patch>& v);
void addMultiPresets(std::vector<Patch>& v);
void addPressurePresets(std::vector<Patch>& v);
void addFutureBassPresets(std::vector<Patch>& v);

// The default list, in this order: the Dual presets (presets_dual.cpp), the
// Moog mono leads and the dry keys and poly synths (presets_default.cpp),
// then the pads and the Sequencer group (presets_sequencer.cpp).
void addDualPresets(std::vector<Patch>& v);
void addMonoLeadPresets(std::vector<Patch>& v);
void addKeysPresets(std::vector<Patch>& v);
void addBareBonesPresets(std::vector<Patch>& v);
void addBaroquePresets(std::vector<Patch>& v);
void addDspRecipePresets(std::vector<Patch>& v);
// Gives every preset in the default list its key (cycling through
// kDefaultScales) and its Launchpad settings: heavy pressure smoothing and
// response everywhere, two-stage velocity with the hard curve on everything
// but the pads, and the split turned off on the single-part presets.
void finishDefaultList(std::vector<Patch>& v);
// True for the categories the default list treats as pads.
bool isPadCategory(const std::string& category);
bool isSplitCategory(const std::string& category);
void addSequencerPresets(std::vector<Patch>& v);

}  // namespace alembic::presetdetail
