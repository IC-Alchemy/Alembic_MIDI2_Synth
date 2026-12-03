// Module suggestions for a wire dropped on empty canvas (host/module_suggest).
// Set ALEMBIC_SUGGEST_DUMP=1 to print the top suggestions for a few drags.

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

#include "host/module_suggest.h"
#include "host/presets.h"
#include "test_main.h"

using namespace alembic;

namespace {

bool inTop(const std::vector<ModuleSuggestion>& s, size_t n, bool (*pred)(const ModuleDef&)) {
  for (size_t i = 0; i < s.size() && i < n; ++i)
    if (pred(*s[i].def)) return true;
  return false;
}

bool isFilter(const ModuleDef& d) { return d.category == "Filters"; }
bool isSource(const ModuleDef& d) { return d.category == "Sources"; }

// The VCA, looked up by its registry name.
const ModuleDef* vcaDef() {
  for (const auto& d : moduleRegistry())
    if (d.category == "Utility" && d.name == "VCA") return &d;
  return nullptr;
}

std::string list(const std::vector<ModuleSuggestion>& s, size_t n) {
  std::string r;
  for (size_t i = 0; i < s.size() && i < n; ++i) r += (i ? ", " : "") + s[i].def->type + "." + s[i].port;
  return r;
}

void dump(const char* type, const char* port, bool fromOutput) {
  const auto s = suggestModules(type, port, fromOutput);
  std::printf("  %s.%s (%s), %d suggested of %zu:\n", type, port, fromOutput ? "output" : "input",
              suggestedCount(s), s.size());
  for (size_t i = 0; i < s.size() && i < 8; ++i)
    std::printf("    %-14s %-7s %.4f %4d\n", s[i].def->type.c_str(), s[i].port.c_str(), s[i].score, s[i].seen);
}

}  // namespace

TEST(suggest_source_audio_out_puts_vca_and_filter_on_top) {
  const ModuleDef* vca = vcaDef();
  CHECK(vca != nullptr);
  if (!vca) return;
  int checked = 0;
  for (const auto& d : moduleRegistry()) {
    if (d.category != "Sources") continue;
    for (const auto& p : d.outputs) {
      if (p.kind != PortKind::Audio) continue;
      ++checked;
      const auto s = suggestModules(d.type, p.key, true);
      bool hasVca = false;
      for (size_t i = 0; i < s.size() && i < 3; ++i) hasVca |= s[i].def == vca;
      CHECK_MSG(hasVca && inTop(s, 3, isFilter), "%s.%s top 3: %s", d.type.c_str(), p.key.c_str(),
                list(s, 3).c_str());
    }
  }
  CHECK(checked > 10);
}

TEST(suggest_ports_exist_are_compatible_and_unique) {
  for (const auto& src : moduleRegistry()) {
    for (int dir = 0; dir < 2; ++dir) {
      const bool fromOutput = dir == 0;
      for (const auto& sp : fromOutput ? src.outputs : src.inputs) {
        const auto s = suggestModules(src.type, sp.key, fromOutput);
        std::set<std::string> types;
        float prev = 1e30f;
        for (const auto& g : s) {
          CHECK(g.def != nullptr);
          CHECK_MSG(types.insert(g.def->type).second, "%s.%s lists %s twice", src.type.c_str(), sp.key.c_str(),
                    g.def->type.c_str());
          const int idx = fromOutput ? g.def->inputIndex(g.port) : g.def->outputIndex(g.port);
          CHECK_MSG(idx >= 0, "%s.%s -> %s has no %s %s", src.type.c_str(), sp.key.c_str(), g.def->type.c_str(),
                    fromOutput ? "input" : "output", g.port.c_str());
          if (idx < 0) continue;
          const PortKind k = (fromOutput ? g.def->inputs : g.def->outputs)[size_t(idx)].kind;
          CHECK(fromOutput ? kindsCompatible(sp.kind, k) : kindsCompatible(k, sp.kind));
          CHECK(g.score >= 0 && g.score <= prev);
          CHECK((g.score > 0) == (g.seen > 0));
          prev = g.score;
        }
        // Every type with a compatible port is listed; no other.
        for (const auto& d : moduleRegistry()) {
          bool any = false;
          for (const auto& p : fromOutput ? d.inputs : d.outputs)
            any |= fromOutput ? kindsCompatible(sp.kind, p.kind) : kindsCompatible(p.kind, sp.kind);
          CHECK_MSG(any == (types.count(d.type) > 0), "%s.%s: %s listed=%d compatible=%d", src.type.c_str(),
                    sp.key.c_str(), d.type.c_str(), int(types.count(d.type)), int(any));
        }
        // The suggested section is the head of the list.
        const int n = suggestedCount(s);
        for (int i = 0; i < int(s.size()); ++i) CHECK((i < n) == (s[size_t(i)].score > 0));
      }
    }
  }
  CHECK(suggestModules("no.such", "out", true).empty());
  CHECK(suggestModules("osc.basic", "nope", true).empty());
}

TEST(suggest_from_filter_input_offers_sources) {
  for (const auto& d : moduleRegistry()) {
    if (d.category != "Filters") continue;
    const int in = d.inputIndex("in");
    if (in < 0 || d.inputs[size_t(in)].kind != PortKind::Audio) continue;
    const auto s = suggestModules(d.type, "in", false);
    // Top 6: the presets put a ladder ahead of the one-pole tone filters, so
    // filt.onepole.in rightly offers the ladder and the VCA/mixer before an oscillator.
    CHECK_MSG(inTop(s, 6, isSource), "%s.in top 6: %s", d.type.c_str(), list(s, 6).c_str());
    // The oscillator is offered through its audio output.
    for (const auto& g : s)
      if (g.def->category == "Sources" && g.score > 0)
        CHECK(g.def->outputs[size_t(g.def->outputIndex(g.port))].kind == PortKind::Audio);
  }
}

TEST(suggest_note_gate_offers_envelopes) {
  const auto s = suggestModules("io.note", "gate", true);
  CHECK_MSG(!s.empty() && s[0].def->category == "Envelopes" && s[0].port == "gate", "%s", list(s, 3).c_str());
}

// Modulation routes in the presets count as cables into parameter sockets.
bool isModulator(const ModuleDef& d) {
  return d.category == "Envelopes" || d.category == "Modulation" || d.type == "io.macros";
}

TEST(suggest_filter_cutoff_socket_offers_modulators) {
  int checked = 0;
  for (const auto& d : moduleRegistry()) {
    if (d.category != "Filters" || d.paramIndex("cutoff") < 0) continue;
    ++checked;
    const std::string port = paramPortKey("cutoff");
    const auto s = suggestModules(d.type, port, false);
    CHECK_MSG(inTop(s, 3, isModulator), "%s.%s top 3: %s", d.type.c_str(), port.c_str(), list(s, 3).c_str());
  }
  CHECK(checked > 2);
}

TEST(suggest_macro_output_patches_parameters) {
  // The factory knobs mostly ride mixer levels, envelope times and effect
  // amounts; Velvet Orbit's Silk moves a ladder's cutoff.
  const auto s = suggestModules("io.macros", "m1", true);
  CHECK_MSG(s.size() >= 2, "%s", list(s, 2).c_str());
  for (size_t i = 0; i < s.size() && i < 2; ++i) {
    const int in = s[i].def->inputIndex(s[i].port);
    CHECK_MSG(in >= 0 && s[i].def->inputs[size_t(in)].paramIndex >= 0, "%s", list(s, 2).c_str());
  }
  CHECK_MSG(inTop(s, 5, isFilter), "%s", list(s, 5).c_str());
  for (size_t i = 0; i < s.size() && i < 5; ++i)
    if (isFilter(*s[i].def)) CHECK_MSG(s[i].port == paramPortKey("cutoff"), "%s", list(s, 5).c_str());
}

TEST(suggest_lfo_output_offers_what_the_presets_modulate) {
  // In the factory set, LFOs pan voices (Icebound Signal, Paper Satellites),
  // sweep a pulse width (Velvet Orbit) and swing a sync ratio (Paper Satellites).
  const auto s = suggestModules("mod.lfo", "out", true);
  CHECK_MSG(!s.empty() && s[0].def->type == "io.voice" && s[0].port == "pan", "%s", list(s, 3).c_str());
  CHECK_MSG(inTop(s, 3, isSource), "%s", list(s, 3).c_str());
  // Filters are still offered, from what other modulators do in the presets.
  bool filter = false;
  for (int i = 0; i < suggestedCount(s); ++i) filter |= isFilter(*s[size_t(i)].def);
  CHECK_MSG(filter, "%s", list(s, size_t(suggestedCount(s))).c_str());
}

TEST(suggest_leaves_out_singletons_in_patch) {
  Patch p;
  p.modules.push_back({"note", "io.note"});
  p.modules.push_back({"out", "io.out"});
  p.modules.push_back({"final", "io.final", 0, 0, true, {}});
  auto has = [](const std::vector<ModuleSuggestion>& s, const char* t) {
    for (const auto& g : s)
      if (g.def->type == t) return true;
    return false;
  };
  // Without a patch, Output and Note In are offered.
  CHECK(has(suggestModules("fx.room", "l", true), "io.out"));
  CHECK(has(suggestModules("env.adsr", "gate", false), "io.note"));
  CHECK(has(suggestModules("fx.room", "l", true, &p), "io.out"));
  CHECK(has(suggestModules("fx.room", "l", true), "io.final"));
  CHECK(!has(suggestModules("fx.room", "l", true, &p), "io.final"));
  CHECK(has(suggestModules("env.adsr", "gate", false, &p), "io.note"));
  for (int i = 1; i < Patch::kMaxNoteIns; ++i) CHECK(!p.addNoteIn(0, 0).empty());
  CHECK(!has(suggestModules("env.adsr", "gate", false, &p), "io.note"));
  // Non-singletons stay.
  CHECK(has(suggestModules("osc.basic", "out", true, &p), "util.vca"));
  CHECK(has(suggestModules("fx.room", "l", true, &p), "fx.dark"));
}

TEST(suggest_is_deterministic) {
  for (const auto& d : moduleRegistry()) {
    for (const auto& p : d.outputs) {
      const auto a = suggestModules(d.type, p.key, true), b = suggestModules(d.type, p.key, true);
      CHECK(a.size() == b.size());
      for (size_t i = 0; i < a.size() && i < b.size(); ++i)
        CHECK(a[i].def == b[i].def && a[i].port == b[i].port && a[i].score == b[i].score && a[i].seen == b[i].seen);
    }
  }
}

TEST(suggest_dump) {
  if (!std::getenv("ALEMBIC_SUGGEST_DUMP")) return;
  dump("osc.basic", "out", true);
  dump("osc.fbfm", "out", true);
  dump("env.adsr", "env", true);
  dump("mod.lfo", "out", true);
  dump("filt.svf", "in", false);
  dump("io.note", "gate", true);
  dump("io.macros", "m1", true);
  dump("filt.svf", "param:cutoff", false);
  dump("filt.ladder", "param:cutoff", false);
}

TEST(suggest_dump_sources) {
  if (!std::getenv("ALEMBIC_SUGGEST_DUMP")) return;
  for (const auto& d : moduleRegistry())
    if (d.category == "Sources")
      for (const auto& p : d.outputs)
        std::printf("  %-12s %-6s %s\n", d.type.c_str(), p.key.c_str(),
                    list(suggestModules(d.type, p.key, true), 3).c_str());
}
