#include "win/front_panel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>

#include "host/instrument.h"
#include "core/intonation.h"
#include "host/remote_devices.h"
#include "win/win_common.h"

namespace alembic::win {

using namespace ui;

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kA0 = kPi * 0.75f, kA1 = kPi * 2.25f;  // knob sweep
constexpr float kCell = 66.f, kCellH = 74.f, kKnobR = 17.f;
constexpr float kCardHead = 30.f, kCardGap = 12.f, kPlotH = 56.f;

constexpr const wchar_t* kPageNames[] = {L"Play", L"Intonation", L"Launchpad", L"MIDI-CI", L"Patch"};
constexpr const wchar_t* kPageHints[] = {L"Performance controls and MIDI transport (F2)",
                                       L"Tuning, scales and pitch intervals (F6)",
                                       L"Scale and pad settings over MIDI-CI (F7)",
                                       L"MIDI-CI responder, devices and traffic (F8)",
                                       L"Edit modules and connections on the canvas (F9)"};

std::wstring W(const std::string& s) { return widen(s); }

std::wstring fmt(const wchar_t* f, double v) {
  wchar_t b[64];
  std::swprintf(b, 64, f, v);
  return b;
}

uint64_t hs(const std::string& s) { return std::hash<std::string>{}(s); }

// "inKey4ths" -> "In key 4ths", "chromaticGuitar" -> "Chromatic guitar".
std::wstring pretty(const std::string& s) {
  std::wstring out;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (i > 0 && c >= 'A' && c <= 'Z') {
      out += L' ';
      out += wchar_t(c - 'A' + 'a');
    } else if (i > 0 && c >= '0' && c <= '9' && !(s[i - 1] >= '0' && s[i - 1] <= '9')) {
      out += L' ';
      out += wchar_t(c);
    } else {
      out += wchar_t(i == 0 && c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
  }
  return out;
}

// One-line hints for the Launchpad firmware's settings.
std::wstring memberHint(const std::string& member) {
  if (member == "pressureThreshold")
    return L"How hard a pad is pressed before aftertouch starts. Instant: from the first touch.";
  if (member == "velocityMode") return L"How the pad measures velocity (peak window is the most even).";
  if (member == "pressureMode") return L"Poly sends per-pad aftertouch; channel sends the strongest pad.";
  if (member == "pressureSmoothing") return L"Smooths aftertouch; heavier is calmer but slower.";
  if (member == "absoluteRoot") return L"Keep the root on the same pad when the scale changes.";
  if (member == "dinMirror") return L"Also send the pads out of the DIN MIDI port.";
  if (member == "layout") return L"How notes are laid out across the 8x8 pads.";
  return L"";
}

const wchar_t* kNoteNames[] = {L"C", L"C#", L"D", L"D#", L"E", L"F", L"F#", L"G", L"G#", L"A", L"A#", L"B"};

bool isEnvelope(const ModuleDef& d) { return d.category == "Envelopes" && d.type != "env.follow"; }

// The keys of an envelope's stages, if it has them.
struct EnvKeys {
  int a = -1, d = -1, s = -1, r = -1;
};
EnvKeys envKeys(const ModuleDef& d) {
  EnvKeys k;
  for (size_t i = 0; i < d.params.size(); ++i) {
    const std::string& key = d.params[i].key;
    if (k.a < 0 && (key == "a" || key.rfind("att", 0) == 0)) k.a = int(i);
    if (k.d < 0 && (key == "d" || key.rfind("dec", 0) == 0)) k.d = int(i);
    if (k.s < 0 && (key == "s" || key.rfind("sus", 0) == 0)) k.s = int(i);
    if (k.r < 0 && (key == "r" || key.rfind("rel", 0) == 0)) k.r = int(i);
  }
  return k;
}

Color kindColor(PortKind k) {
  switch (k) {
    case PortKind::Audio: return th::cableAudio;
    case PortKind::Cv: return th::cableCv;
    case PortKind::Gate: return th::cableGate;
    case PortKind::Pitch: return th::cablePitch;
  }
  return th::cableAudio;
}

bool knobParam(const ParamSpec& s) { return s.curve != Curve::Enum && s.curve != Curve::Toggle; }

// Note In's focused controls lead with its MIDI input (drawn by the host).
bool hasSourceChoice(const ModuleDef& d) { return d.type == "io.note"; }

constexpr float kFocusInsetX = 9.f, kFocusInsetY = 8.f, kFocusRail = 8.f;
constexpr float kFocusHeader = 21.f, kFocusKnobW = 76.f, kFocusKnobH = 77.f;
constexpr float kFocusChoiceW = 146.f, kFocusChoiceH = 25.f, kFocusGap = 6.f;
constexpr float kFocusPlotH = 44.f;

struct FocusedControlsLayout {
  int knobCols, choiceCols;
  float knobsH, choicesH, plotH;

  float contentHeight() const { return knobsH + choicesH + plotH; }
};

FocusedControlsLayout focusedLayout(const ModuleDef& d, float width) {
  const float available = std::max(0.f, width - 2 * kFocusInsetX - kFocusRail);
  int knobs = 0, choices = hasSourceChoice(d) ? 1 : 0;
  for (const auto& s : d.params) (knobParam(s) ? knobs : choices) += 1;
  const int knobCols = std::clamp(int(available / kFocusKnobW), 1, std::clamp(knobs, 1, 5));
  const int choiceCols = std::clamp(int((available + kFocusGap) / (kFocusChoiceW + kFocusGap)), 1,
                                    std::clamp(choices, 1, 3));
  const int choiceRows = (choices + choiceCols - 1) / choiceCols;
  const float knobsH = float((knobs + knobCols - 1) / knobCols) * kFocusKnobH + (knobs && choices ? kFocusGap : 0.f);
  const float choicesH = float(choiceRows) * (kFocusChoiceH + kFocusGap);
  const float plotH = isEnvelope(d) ? kFocusPlotH + kFocusGap : 0.f;
  return {knobCols, choiceCols, knobsH, choicesH, plotH};
}

const PortSpec* endpointSpec(const ModuleDef* d, const std::string& key, bool input) {
  if (!d) return nullptr;
  const int i = input ? d->inputIndex(key) : d->outputIndex(key);
  const auto& ports = input ? d->inputs : d->outputs;
  return i >= 0 ? &ports[size_t(i)] : nullptr;
}

float endpointAmount(const Patch& p, const PortRef& ref, bool input) {
  const PatchModule* m = p.find(ref.module);
  const PortSpec* spec = endpointSpec(m ? findModule(m->type) : nullptr, ref.port, input);
  return spec && spec->kind != PortKind::Audio ? m->portAmount(ref.port, input) : 1.f;
}

float connectionGain(const Patch& p, const PortRef& from, const PortRef& to) {
  return endpointAmount(p, from, false) * endpointAmount(p, to, true);
}

float routeGain(const Patch& p, const ModRoute& route) {
  return connectionGain(p, route.from, PortRef{route.to.module, paramPortKey(route.to.port)});
}

bool isModulator(const ModuleDef& d) {
  return d.category == "Modulation" || d.category == "Sequencing" || d.type == "env.follow";
}

bool isEffect(const ModuleDef& d) {
  return d.category == "Effects" || d.category == "Dynamics" || d.type == "io.out" ||
         d.type == "io.final" || d.type == "io.analyzer";
}

bool isExpressionSource(const std::string& key) {
  return key.rfind("note:", 0) == 0 || key.rfind("ctl:", 0) == 0;
}

void scrollArea(Ui& ui, Rect r, float contentH, float& scroll) {
  if (r.h <= 0) return;
  const float maxScroll = std::max(0.f, contentH - r.h);
  if (r.contains(ui.in.mx, ui.in.my) && !ui.in.ctrl && !ui.mouseBlocked() && ui.in.wheel != 0) {
    scroll -= ui.in.wheel * 60.f;
    ui.in.wheel = 0;
  }
  scroll = std::clamp(scroll, 0.f, maxScroll);
  if (maxScroll > 0) {
    const float thumbH = std::min(r.h, std::max(26.f, r.h * r.h / contentH));
    const float y = r.y + (r.h - thumbH) * scroll / maxScroll;
    ui.g().fillRound(Rect{r.r() - 5, y, 3, thumbH}, 1.5f, th::borderHi);
  }
}

struct NoteSrc {
  const char* port;
  const wchar_t* label;
};
const NoteSrc kNoteSrcs[] = {{"vel", L"Velocity"},        {"press", L"Pressure"},       {"timbre", L"Timbre (slide)"},
                             {"mod", L"Per-note mod"},    {"relvel", L"Release velocity"}, {"rand", L"Random per note"},
                             {"pitch", L"Pitch"},         {"gate", L"Gate"}};
const NoteSrc kCtlSrcs[] = {{"mod", L"Mod wheel"},   {"breath", L"Breath"},  {"expr", L"Expression pedal"},
                            {"press", L"Channel pressure"}, {"bend", L"Pitch bend"}, {"sustain", L"Sustain pedal"},
                            {"beat", L"Beat ramp"},  {"run", L"Transport running"}};

}  // namespace

std::wstring paramText(const ModuleDef& d, const ParamSpec& spec, float value) {
  if (d.type == "io.note" && (spec.key == "voices" || spec.key == "glide" || spec.key == "bend") &&
      spec.clampValue(value) <= 0.f)
    return L"Patch";
  return W(spec.format(value));
}

// ------------------------------------------------------------------ pages
bool FrontPanel::setPageFromName(const std::wstring& name) {
  if (_wcsicmp(name.c_str(), L"expression") == 0) openPlaySection(Expression);
  else if (_wcsicmp(name.c_str(), L"mod") == 0 || _wcsicmp(name.c_str(), L"modulation") == 0)
    openPlaySection(Modulation);
  else if (_wcsicmp(name.c_str(), L"fx") == 0 || _wcsicmp(name.c_str(), L"effects") == 0) openPlaySection(Effects);
  else if (_wcsicmp(name.c_str(), L"clip") == 0 || _wcsicmp(name.c_str(), L"clip player") == 0) openPlaySection(Sound);
  else if (_wcsicmp(name.c_str(), L"ci") == 0) setPage(Ci);
  else {
    for (int p = 0; p < PageCount; ++p) {
      if (_wcsicmp(name.c_str(), kPageNames[p]) != 0) continue;
      setPage(p);
      return true;
    }
    return false;
  }
  return true;
}

bool FrontPanel::handlePageShortcut(WPARAM key) {
  switch (key) {
    case VK_F2: case VK_F10: openPlaySection(Sound); break;
    case VK_F3: openPlaySection(Expression); break;
    case VK_F4: openPlaySection(Modulation); break;
    case VK_F5: openPlaySection(Effects); break;
    case VK_F6: setPage(Intonation); break;
    case VK_F7: setPage(Launchpad); break;
    case VK_F8: setPage(Ci); break;
    case VK_F9: setPage(PatchPage); break;
    default: return false;
  }
  return true;
}

FrontPanel::FrontPanel(Ui& u, Instrument& i, FrontHost h) : ui(u), gfx(u.g()), inst(i), host(std::move(h)) {}

Engine& FrontPanel::engine() { return inst.engine(); }
const Patch& FrontPanel::patch() { return inst.engine().patch(); }

void FrontPanel::setPage(int p) {
  if (p < 0 || p >= PageCount) return;
  page_ = p;
}

void FrontPanel::openPlaySection(PlaySection section) {
  page_ = Play;
  playSection_ = section;
}

void FrontPanel::armAssignment(const std::string& key) {
  armed_ = key;
  if (page_ != PatchPage && (page_ != Play || playSection_ == Expression ||
                             (playSection_ == Modulation && showModRoutes_)))
    openPlaySection(Sound);
  host.say(L"Click a knob to assign " + sourceLabel(key) + L". Drag for depth or press Esc to finish.", 5);
}

void FrontPanel::showRoutes(const std::string& key) {
  const bool expression = isExpressionSource(key);
  RoutePanel& routes = expression ? expressionRoutes_ : modulationRoutes_;
  routes.source = key;
  routes.destinationScroll = 0;
  routes.revealSource = true;
  if (!expression) showModRoutes_ = true;
  openPlaySection(expression ? Expression : Modulation);
}

bool FrontPanel::escape() {
  if (armed_.empty()) return false;
  armed_.clear();
  return true;
}

void FrontPanel::beginFrame() {
  const uint64_t revision = inst.patchLoadRevision();
  if (revision != patchRevision_) {
    patchRevision_ = revision;
    ui.dismissPopup();  // Part and destination choices belong to the previous patch.
    soundPart_.clear();
    cardScroll_.fill(0);
    masterScroll_ = 0;
    expressionRoutes_.destinationScroll = modulationRoutes_.destinationScroll = 0;
    history_.clear();
    assignRoute_ = -1;
    if (armed_.rfind("out:", 0) == 0) armed_.clear();
  }
  if (menuOwner_) {
    const int r = ui.menuResult(menuOwner_);
    if (r >= 0 && size_t(r) < menuActions_.size() && menuActions_[size_t(r)]) {
      auto act = menuActions_[size_t(r)];
      menuOwner_ = 0;
      menuActions_.clear();
      act();
    } else if (!ui.menuOpen(menuOwner_) && r < 0) {
      menuOwner_ = 0;
      menuActions_.clear();
    }
  }
  // Keep a history for the modules that have scopes, even between visits to Play.
  for (const auto& m : patch().modules) {
    const ModuleDef* d = findModule(m.type);
    if (!d || d->outputs.empty() || !(isModulator(*d) || isEnvelope(*d))) continue;
    History& h = history_[m.id];
    const float v = engine().outputMean(m.id, 0);
    h.v[h.at] = std::isfinite(v) ? v : 0.f;
    h.at = (h.at + 1) % h.v.size();
    h.seen = std::min<int>(h.seen + 1, int(h.v.size()));
  }
  if (history_.size() > patch().modules.size() + 16) {
    for (auto it = history_.begin(); it != history_.end();)
      it = patch().find(it->first) ? std::next(it) : history_.erase(it);
  }
}

void FrontPanel::drawPageStrip(Rect r) {
  static_assert(std::size(kPageNames) == PageCount && std::size(kPageHints) == PageCount);
  gfx.fill(r, th::panel);
  gfx.line(r.x, r.b() - 0.5f, r.r(), r.b() - 0.5f, th::border);
  Rect row = r.inset(12, 5);
  const float tabW = 96.f;
  for (int p = 0; p < PageCount; ++p) {
    Rect t = cutLeft(row, tabW, 4);
    const uint64_t wid = id("page", uint64_t(p) + 1);
    const bool hov = ui.hit(wid, t);
    ui.pressedOn(wid);
    const bool on = p == page_;
    if (on) {
      gfx.fillRound(t, 4, alpha(th::copper, 0.22f));
      gfx.fill(Rect{t.x + 10, t.b() - 2, t.w - 20, 2}, th::copper);
    } else if (hov) {
      gfx.fillRound(t, 4, th::panelHi);
    }
    if (p == PatchPage) gfx.line(t.x - 3, t.y + 4, t.x - 3, t.b() - 4, th::border);
    gfx.text(kPageNames[p], t, Font::Label, on ? th::text : th::dim, HA::C);
    if (hov) ui.cursor = IDC_HAND;
    if (ui.clickedOn(wid)) setPage(p);
    if (hov) ui.tooltip(kPageHints[p]);
  }
  // Assignment stays available when moving between control groups and Patch.
  if (!armed_.empty()) {
    Rect a = cutRight(row, std::min(460.f, row.w));
    gfx.fillRound(a, 4, alpha(th::mod, 0.18f));
    gfx.strokeRound(a, 4, th::mod);
    a = a.inset(4, 3);
    const Rect done = cutRight(a, 54, 8);
    gfx.text(L"Assigning " + sourceLabel(armed_) + L"  ·  Click a knob or drag for depth", a.inset(6, 0), Font::Small,
             th::text);
    if (ui.button(id("disarm"), done, L"Done", true)) armed_.clear();
  }
}

void FrontPanel::drawPage(Rect r) {
  gfx.fill(r, th::bg);
  switch (page_) {
    case Play: drawPlay(r); break;
    case Intonation: drawIntonation(r); break;
    case Launchpad: drawLaunchpad(r); break;
    case Ci: drawCi(r); break;
    default: break;
  }
}

void FrontPanel::drawPlay(Rect r) {
  static const std::vector<std::wstring> sections = {L"Sound", L"Expression", L"Modulation", L"Effects"};
  static const wchar_t* shortcuts[] = {L"Sound controls (F2)", L"Map notes and controllers (F3)",
                                      L"Modulators and their routes (F4)", L"Effects, mixer and output (F5)"};
  Rect row = cutTop(r, 40).inset(14, 4);
  const uint64_t sectionsId = id("play-sections");
  const int pick = ui.segmented(sectionsId, cutLeft(row, 440, 12), sections, playSection_);
  if (pick >= 0) playSection_ = PlaySection(pick);
  for (int i = 0; i < PlaySectionCount; ++i)
    if (ui.isHot(sectionsId ^ uint64_t(0x1000 + i))) ui.tooltip(shortcuts[i]);

  switch (playSection_) {
    case Sound: {
      const auto parts = patch().partLayout();
      if (parts[1].noteIn) {
        std::vector<std::wstring> labels{L"All parts"};
        int selected = 0;
        for (const auto& part : parts) {
          if (!part.noteIn) break;
          if (part.noteIn->id == soundPart_) selected = int(labels.size());
          const std::wstring channel = part.channel ? L"Ch " + std::to_wstring(part.channel) : L"All channels";
          labels.push_back(W(part.noteIn->id) + L" · " + channel);
        }
        if (selected == 0) soundPart_.clear();
        const int part = ui.dropdown(id("play-part"), cutRight(row, 196), labels[size_t(selected)], labels, selected);
        if (part >= 0 && size_t(part) < labels.size()) {
          soundPart_ = part ? parts[size_t(part - 1)].noteIn->id : std::string();
          cardScroll_[Sound] = 0;
        }
      } else {
        soundPart_.clear();
      }
      drawSound(r);
      break;
    }
    case Expression: {
      Rect body = r.inset(14, 8);
      drawNoteReadout(cutTop(body, 36, 8));
      drawRouting(body, true);
      break;
    }
    case Modulation: {
      static const std::vector<std::wstring> controls = {L"Modulators", L"Routes"};
      const int mode = ui.segmented(id("mod-controls"), cutRight(row, 212), controls, showModRoutes_ ? 1 : 0);
      if (mode >= 0) showModRoutes_ = mode == 1;
      if (showModRoutes_) {
        drawRouting(r.inset(14, 8), false);
      } else {
        drawCards(r, [](const PatchModule&, const ModuleDef& d) { return isModulator(d); }, true,
                  L"No modulators yet. Right-click a knob and choose New LFO.", cardScroll_[Modulation]);
      }
      break;
    }
    case Effects: {
      const PatchModule* output = patch().finalOutput();
      const ModuleDef* mixer = output ? findModule(output->type) : nullptr;
      if (mixer) {
        const std::string masterId = output->id;
        const Rect master = cutLeft(r, cardWidth(*mixer) + 24);
        drawCards(master, [&](const PatchModule& m, const ModuleDef&) { return m.id == masterId; }, false,
                  L"", masterScroll_);
        drawCards(r, [&](const PatchModule& m, const ModuleDef& d) { return m.id != masterId && isEffect(d); }, false,
                  L"No other effects or output modules in this patch.", cardScroll_[Effects]);
      } else {
        const auto& modules = patch().modules;
        const auto found = std::find_if(modules.begin(), modules.end(), [](const PatchModule& m) { return m.type == "io.out"; });
        const std::string_view first = found != modules.end() ? std::string_view(found->id) : std::string_view();
        drawCards(r, [](const PatchModule&, const ModuleDef& d) { return isEffect(d); }, false,
                  L"No effects or output modules in this patch.", cardScroll_[Effects], first);
      }
      break;
    }
    default: break;
  }
}

void FrontPanel::drawSound(Rect r) {
  drawCards(r,
            [this](const PatchModule& m, const ModuleDef& d) {
              const bool sound = d.type == "io.voice" || (d.category != "I/O" && !isEffect(d) && !isModulator(d));
              return sound && (soundPart_.empty() || patch().partOf(m) == soundPart_);
            },
            false, L"No sound modules here. Load a preset or add a module in Patch.", cardScroll_[Sound]);
}

void FrontPanel::section(Rect& body, std::wstring_view title) {
  cutTop(body, 8);
  Rect h = cutTop(body, 20);
  gfx.text(title, h, Font::Header, th::faint);
  gfx.line(h.x, h.b() - 1, h.r(), h.b() - 1, th::border);
  cutTop(body, 6);
}

// ------------------------------------------------------------------ sources
std::vector<FrontPanel::Src> FrontPanel::sources() const {
  std::vector<Src> out;
  for (const auto& n : kNoteSrcs) out.push_back({std::string("note:") + n.port, L"Note", n.label});
  for (const auto& n : kCtlSrcs) out.push_back({std::string("ctl:") + n.port, L"Performance", n.label});
  const Patch& p = inst.engine().patch();
  for (const auto& m : p.modules) {
    if (m.type.rfind("io.", 0) == 0) continue;
    const ModuleDef* d = findModule(m.type);
    if (!d) continue;
    for (const auto& o : d->outputs) {
      if (o.kind == PortKind::Audio) continue;
      out.push_back({"out:" + m.id + "/" + o.key, W(d->category), W(m.id) + L" · " + W(o.name)});
    }
  }
  for (int k = 0; k < kMacroCount; ++k) {
    const std::string& nm = p.macroNames[size_t(k)];
    std::wstring label = L"M" + std::to_wstring(k + 1);
    if (!nm.empty()) label += L" " + W(nm);
    out.push_back({"macro:" + std::to_string(k), L"Macros", label});
  }
  return out;
}

std::string FrontPanel::keyOf(const PortRef& from) const {
  const Patch& p = inst.engine().patch();
  const PatchModule* m = p.find(from.module);
  if (!m) return "";
  if (m->type == "io.note" || m->type == "io.lastnote") return "note:" + from.port;
  if (m->type == "io.controls") return "ctl:" + from.port;
  if (m->type == "io.macros") {
    const ModuleDef* d = findModule(m->type);
    const int page = d ? int(std::lround(m->param(*d, 0))) : 0;
    if (from.port.size() >= 2 && from.port[0] == 'm') return "macro:" + std::to_string(page * 8 + std::atoi(from.port.c_str() + 1) - 1);
  }
  return "out:" + from.module + "/" + from.port;
}

std::wstring FrontPanel::sourceLabel(const std::string& key) const {
  if (key.rfind("note:", 0) == 0) {
    for (const auto& n : kNoteSrcs)
      if (key.substr(5) == n.port) return n.label;
  } else if (key.rfind("ctl:", 0) == 0) {
    for (const auto& n : kCtlSrcs)
      if (key.substr(4) == n.port) return n.label;
  } else if (key.rfind("macro:", 0) == 0) {
    const int k = std::atoi(key.c_str() + 6);
    const std::string& nm = inst.engine().patch().macroNames[size_t(std::clamp(k, 0, kMacroCount - 1))];
    return L"Macro " + std::to_wstring(k + 1) + (nm.empty() ? L"" : L" (" + W(nm) + L")");
  } else if (key.rfind("out:", 0) == 0) {
    const std::string rest = key.substr(4);
    const size_t slash = rest.find('/');
    const std::string mid = rest.substr(0, slash);
    const std::string port = slash == std::string::npos ? "" : rest.substr(slash + 1);
    const PatchModule* m = inst.engine().patch().find(mid);
    const ModuleDef* d = m ? findModule(m->type) : nullptr;
    const int oi = d ? d->outputIndex(port) : -1;
    return W(mid) + L" · " + (oi >= 0 ? W(d->outputs[size_t(oi)].name) : W(port));
  }
  return W(key);
}

bool FrontPanel::sourceIs(const PortRef& from, const std::string& key, const std::string& module) const {
  if (keyOf(from) != key) return false;
  if (key.rfind("note:", 0) != 0 && key.rfind("ctl:", 0) != 0) return true;
  const Patch& p = inst.engine().patch();
  const PatchModule* a = p.find(from.module);
  const PatchModule* b = p.find(module);
  return a && b && p.partOf(*a) == p.partOf(*b);
}

PortRef FrontPanel::resolve(const std::string& key, bool forGlobal, const std::string& part) {
  Patch& p = engine().edit();
  // Helpers made for the first part keep an empty `part`, as in a patch with one Note In.
  const std::vector<std::string> ins = p.noteIns();
  const std::string tag = ins.empty() || part == ins.front() ? std::string() : part;
  // `perPart`: only one of `part` will do (its Note In, or its own Last Note / Controls).
  auto ensure = [&](const std::string& type, const std::string& stem, float page, bool perPart) -> std::string {
    const ModuleDef* d = findModule(type);
    for (const auto& m : p.modules)
      if (m.type == type && (page < 0 || (d && std::lround(m.param(*d, 0)) == std::lround(page))) &&
          (!perPart || p.partOf(m) == part))
        return m.id;
    PatchModule m;
    m.id = p.uniqueId(stem);
    m.type = type;
    if (perPart && type != "io.note") m.part = tag;
    float minX = 0, y = 0;
    for (const auto& o : p.modules) minX = std::min(minX, o.x);
    for (const auto& o : p.modules)
      if (o.x <= minX + 1) y = std::max(y, o.y + 120);
    m.x = minX - (p.modules.empty() ? 0 : 0);
    m.y = y;
    if (page >= 0) m.params["page"] = page;
    p.modules.push_back(m);
    return m.id;
  };
  if (key.rfind("note:", 0) == 0) {
    const std::string port = key.substr(5);
    const bool last = forGlobal && (port == "pitch" || port == "gate" || port == "vel" || port == "press");
    return {last ? ensure("io.lastnote", "lastnote", -1, true) : ensure("io.note", "note", -1, true), port};
  }
  if (key.rfind("ctl:", 0) == 0) return {ensure("io.controls", "controls", -1, true), key.substr(4)};
  if (key.rfind("macro:", 0) == 0) {
    // Macros are shared by every part.
    const int k = std::clamp(std::atoi(key.c_str() + 6), 0, kMacroCount - 1);
    return {ensure("io.macros", "macros", float(k / 8), false), "m" + std::to_string(k % 8 + 1)};
  }
  if (key.rfind("out:", 0) == 0) {
    const std::string rest = key.substr(4);
    const size_t slash = rest.find('/');
    if (slash != std::string::npos) return {rest.substr(0, slash), rest.substr(slash + 1)};
  }
  return {};
}

float FrontPanel::sourceValue(const std::string& key) const {
  const Patch& p = inst.engine().patch();
  // A note or controller source shows the first part's value when several parts have one.
  const bool perPart = key.rfind("note:", 0) == 0 || key.rfind("ctl:", 0) == 0;
  const std::vector<std::string> ins = perPart ? p.noteIns() : std::vector<std::string>{};
  for (int pass = ins.empty() ? 1 : 0; pass < 2; ++pass)
    for (const auto& m : p.modules) {
      if (pass == 0 && p.partOf(m) != ins.front()) continue;
      const ModuleDef* d = findModule(m.type);
      if (!d) continue;
      for (int o = 0; o < int(d->outputs.size()); ++o)
        if (keyOf({m.id, d->outputs[size_t(o)].key}) == key) return inst.engine().outputMean(m.id, o);
    }
  if (key.rfind("macro:", 0) == 0) return inst.engine().macro(std::atoi(key.c_str() + 6));
  return std::numeric_limits<float>::quiet_NaN();
}

int FrontPanel::addRoute(const std::string& key, const std::string& module, const std::string& param, float depth) {
  Patch& p = engine().edit();
  const PatchModule* dst = p.find(module);
  if (!dst) return -1;
  const ModuleDef* dd = findModule(dst->type);
  const int pi = dd ? dd->paramIndex(param) : -1;
  if (pi < 0 || !dd->params[size_t(pi)].modulatable) return -1;  // sanitize() would drop it
  const bool global = p.rateOf(*dst) == Rate::Global;
  const std::string part = p.partOf(*dst);  // before resolve(): it may add modules under dst
  const PortRef from = resolve(key, global, part);
  if (from.module.empty()) return -1;
  for (size_t i = 0; i < p.mods.size(); ++i)
    if (p.mods[i].from == from && p.mods[i].to.module == module && p.mods[i].to.port == param) return int(i);
  p.mods.push_back(ModRoute{from, PortRef{module, param}, depth});
  p.enableModRouteAmounts(p.mods.back());
  inst.commitEdit();
  return int(engine().edit().mods.size()) - 1;
}

void FrontPanel::removeRoutesFrom(const std::string& key) {
  Patch& p = engine().edit();
  const size_t before = p.mods.size();
  p.mods.erase(std::remove_if(p.mods.begin(), p.mods.end(), [&](const ModRoute& r) { return keyOf(r.from) == key; }),
               p.mods.end());
  if (p.mods.size() != before) inst.commitEdit();
}

// ------------------------------------------------------------------ knobs
void FrontPanel::paramKnob(const PatchModule& m, const ModuleDef& d, int index, float cx, float cy, float rad) {
  const ParamSpec& spec = d.params[size_t(index)];
  const std::string mid = m.id;
  const uint64_t wid = id(mid + "/" + spec.key, 7);
  const Patch& p = patch();

  // Both direct cables and depth-controlled routes can modulate this parameter.
  float up = 0, down = 0;
  int routes = 0;
  int armedRoute = -1;
  float armedGain = 1.f;
  auto includeDepth = [&](float depth) {
    ++routes;
    (depth >= 0 ? up : down) += depth;
  };
  for (size_t i = 0; i < p.mods.size(); ++i) {
    const ModRoute& r = p.mods[i];
    if (r.to.module != mid || r.to.port != spec.key) continue;
    const float gain = routeGain(p, r);
    includeDepth(r.depth * gain);
    if (!armed_.empty() && sourceIs(r.from, armed_, mid)) {
      armedRoute = int(i);
      armedGain = gain;
    }
  }
  const std::string socket = paramPortKey(spec.key);
  for (const auto& c : p.cables) {
    if (c.to.module == mid && c.to.port == socket) includeDepth(connectionGain(p, c.from, c.to));
  }

  const float value = engine().param(mid, spec.key);
  float norm = spec.toNorm(value);
  const Rect hitR{cx - rad - 6, cy - rad - 6, 2 * rad + 12, 2 * rad + 12};

  if (!armed_.empty() && spec.modulatable) {
    // Assign mode: a click adds a route from the armed source, a drag sets its depth.
    const bool hov = ui.hit(wid, hitR);
    if (ui.pressedOn(wid)) {
      assignMoved_ = false;
      int at = armedRoute;
      if (at < 0) at = addRoute(armed_, mid, spec.key, 0.25f);
      assignRoute_ = at;
      assignDrag_ = mid + "/" + spec.key;
      assignStartDepth_ = at >= 0 ? engine().edit().mods[size_t(at)].depth : 0.f;
    }
    if (ui.isActive(wid) && ui.in.down && assignRoute_ >= 0 && assignRoute_ < int(engine().edit().mods.size())) {
      const float dy = ui.dragStartY - ui.in.my;
      if (std::fabs(dy) > 2) assignMoved_ = true;
      if (assignMoved_) {
        engine().edit().mods[size_t(assignRoute_)].depth =
            std::clamp(assignStartDepth_ + dy / (ui.in.shift ? 600.f : 120.f), -1.f, 1.f);
        host.deferCommit();
      }
      ui.cursor = IDC_SIZENS;
    }
    if (hov && !ui.isActive(wid)) ui.cursor = IDC_HAND;
    // Draw: the knob, dimmed, with a halo inviting the click.
    gfx.fillCircle(cx, cy, rad, hov ? th::panelHi : th::inset);
    gfx.arc(cx, cy, rad - 2, kA0, kA1, th::ghost, 3);
    gfx.arc(cx, cy, rad - 2, kA0, kA0 + (kA1 - kA0) * norm, alpha(th::glass, 0.35f), 3);
    gfx.strokeCircle(cx, cy, rad + 5, alpha(th::mod, armedRoute >= 0 ? 0.9f : (hov ? 0.7f : 0.3f)),
                     armedRoute >= 0 ? 2.f : 1.f);
    if (armedRoute >= 0) {
      const float dep = p.mods[size_t(armedRoute)].depth;
      const float a = kA0 + (kA1 - kA0) * norm;
      const float b = kA0 + (kA1 - kA0) * std::clamp(norm + dep * armedGain, 0.f, 1.f);
      gfx.arc(cx, cy, rad + 5, std::min(a, b), std::max(a, b) + 0.001f, th::mod, 3);
      gfx.text(fmt(L"%+.0f%%", dep * 100), Rect{cx - 30, cy - 7, 60, 14}, Font::MonoSmall, th::text, HA::C);
    }
    return;
  }

  if (ui.knob(wid, cx, cy, rad, norm, spec.toNorm(spec.def), th::glass)) inst.setParam(mid, spec.key, spec.fromNorm(norm));

  // Modulation ring.
  if (routes > 0) {
    const float R = rad + 5;
    const float lo = std::clamp(norm + down, 0.f, 1.f), hi = std::clamp(norm + up, 0.f, 1.f);
    gfx.arc(cx, cy, R, kA0, kA1, alpha(th::mod, 0.10f), 2);
    gfx.arc(cx, cy, R, kA0 + (kA1 - kA0) * lo, kA0 + (kA1 - kA0) * hi + 0.001f, alpha(th::mod, 0.35f), 2);
    const float live = engine().paramModulated(mid, index);
    if (std::isfinite(live)) {
      const float a = kA0 + (kA1 - kA0) * norm, b = kA0 + (kA1 - kA0) * std::clamp(live, 0.f, 1.f);
      gfx.arc(cx, cy, R, std::min(a, b), std::max(a, b) + 0.001f, th::mod, 2.5f);
      gfx.fillCircle(cx + std::cos(b) * R, cy + std::sin(b) * R, 3, th::mod);
    }
  }

  if (ui.isHot(wid)) {
    std::wstring tip = W(spec.name) + L": " + paramText(d, spec, value);
    if (routes) tip += L"  ·  " + std::to_wstring(routes) + (routes == 1 ? L" route" : L" routes");
    if (spec.modulatable) tip += L"  ·  right-click to modulate";
    ui.tooltip(tip);
    if (ui.in.rpressed && spec.modulatable) knobMenu(m, d, index, Rect{cx - rad, cy + rad, 2 * rad, 2});
  }
}

void FrontPanel::drawKnobCell(const PatchModule& m, const ModuleDef& d, int index, Rect cell, float centerY, float rad,
                              bool focused) {
  const ParamSpec& spec = d.params[size_t(index)];
  paramKnob(m, d, index, cell.cx(), centerY, rad);
  const float labelOffset = focused ? 27.f : 24.f, valueOffset = focused ? 40.f : 36.f;
  gfx.text(W(spec.name), Rect{cell.x, centerY + labelOffset, cell.w, 13}, focused ? Font::Small : Font::Tiny,
           focused ? th::text : th::dim, HA::C);
  gfx.text(paramText(d, spec, engine().param(m.id, spec.key)), Rect{cell.x, centerY + valueOffset, cell.w, 12},
           focused ? Font::MonoSmall : Font::Tiny, focused ? th::dim : th::faint, HA::C);
}

void FrontPanel::paramChoice(const PatchModule& m, const ModuleDef& d, int index, Rect r, bool showToggleValue) {
  const ParamSpec& spec = d.params[size_t(index)];
  const float value = engine().param(m.id, spec.key);
  const uint64_t wid = id(m.id + "/" + spec.key, 9);
  if (spec.curve == Curve::Toggle) {
    const bool on = value > 0.5f;
    std::wstring label = W(spec.name);
    if (showToggleValue) label += L" · " + W(spec.format(value));
    if (ui.chip(wid, r, label, on, th::glass)) inst.setParam(m.id, spec.key, on ? 0.f : 1.f);
    return;
  }
  std::vector<std::wstring> items;
  for (const auto& l : spec.labels) items.push_back(W(l));
  const int cur = int(std::lround(value - spec.min));
  const std::wstring label = W(spec.name) + L": " + W(spec.format(value));
  const int pick = ui.dropdown(wid, r, label, items, cur);
  if (pick >= 0) inst.setParam(m.id, spec.key, spec.min + float(pick));
}

void FrontPanel::knobMenu(const PatchModule& m, const ModuleDef& d, int index, const Rect& anchor) {
  const ParamSpec& spec = d.params[size_t(index)];
  const std::string mid = m.id, key = spec.key;
  std::vector<std::wstring> items;
  menuActions_.clear();
  auto add = [&](std::wstring label, std::function<void()> act) {
    items.push_back(std::move(label));
    menuActions_.push_back(std::move(act));
  };
  const Patch& p = patch();
  // Existing routes first: remove.
  bool any = false;
  for (const auto& r : p.mods) {
    if (r.to.module != mid || r.to.port != key) continue;
    if (!any) add(L"\x2014Modulated by", nullptr);
    any = true;
    const std::string k = keyOf(r.from);
    const PortRef from = r.from;
    add(L"Remove " + sourceLabel(k) + fmt(L"  (%+.0f%%)", r.depth * 100), [this, from, mid, key] {
      Patch& e = engine().edit();
      e.mods.erase(std::remove_if(e.mods.begin(), e.mods.end(),
                                  [&](const ModRoute& x) { return x.from == from && x.to.module == mid && x.to.port == key; }),
                   e.mods.end());
      inst.commitEdit();
    });
  }
  std::wstring group;
  for (const auto& s : sources()) {
    if (s.group != group) {
      group = s.group;
      add(L"\x2014" + (group == L"Note" ? std::wstring(L"Modulate from the note") : group), nullptr);
    }
    const std::string k = s.key;
    add(L"+ " + s.label, [this, k, mid, key] {
      if (addRoute(k, mid, key, 0.25f) >= 0) host.say(L"Added " + sourceLabel(k) + L" \x2192 " + W(mid) + L" " + W(key) + L" at +25%", 3);
    });
  }
  add(L"\x2014Parameter", nullptr);
  add(L"+ New LFO", [this, mid, key] {
    Patch& e = engine().edit();
    PatchModule lfo;
    lfo.id = e.uniqueId("lfo");
    lfo.type = "mod.lfo";
    const PatchModule* dst = e.find(mid);
    lfo.x = dst ? dst->x : 0;
    lfo.y = dst ? dst->y - 110 : 0;
    lfo.global = dst && e.rateOf(*dst) == Rate::Global;
    if (dst) {
      // Same part as what it modulates (left empty for the first part).
      const std::string part = e.partOf(*dst);
      const std::vector<std::string> ins = e.noteIns();
      if (!ins.empty() && part != ins.front()) lfo.part = part;
    }
    const ModuleDef* ld = findModule("mod.lfo");
    e.modules.push_back(lfo);
    if (ld && !ld->outputs.empty()) {
      e.mods.push_back(ModRoute{{lfo.id, ld->outputs[0].key}, {mid, key}, 0.25f});
      e.enableModRouteAmounts(e.mods.back());
    }
    inst.commitEdit();
    host.say(L"Added " + W(lfo.id) + L" to " + W(mid) + L" " + W(key) + L". Adjust it under Modulation in Play.", 4);
  });
  add(L"Reset to default", [this, mid, key, def = spec.def] { inst.setParam(mid, key, def); });
  add(L"Show in the patch", [this, mid] {
    host.select(mid);
    page_ = PatchPage;
  });
  menuOwner_ = id("knobmenu", hs(mid + "/" + key));
  ui.openMenu(menuOwner_, anchor, std::move(items));
}

// ------------------------------------------------------------------ cards
float FrontPanel::cardWidth(const ModuleDef& d) const {
  int knobs = 0;
  for (const auto& s : d.params) knobs += knobParam(s) ? 1 : 0;
  const int cols = std::clamp(knobs, 3, 5);
  return 20.f + float(cols) * kCell;
}

float FrontPanel::cardHeight(const PatchModule&, const ModuleDef& d, bool scope) const {
  int knobs = 0, choices = 0;
  for (const auto& s : d.params) (knobParam(s) ? knobs : choices) += 1;
  int knobs2 = 0;
  for (const auto& s : d.params) knobs2 += knobParam(s) ? 1 : 0;
  const int cols = std::clamp(knobs2, 3, 5);
  const int rows = (knobs + cols - 1) / cols;
  float h = kCardHead + 6 + float(rows) * kCellH + float(choices) * 28.f + 8;
  if (scope || isEnvelope(d)) h += kPlotH + 8;
  if (d.params.empty()) h += 24;
  return h;
}

void FrontPanel::drawOutputs(const PatchModule& m, const ModuleDef& d, Rect r) {
  // A small bar per output, right-aligned in the card head: audio shows its
  // peak, everything else its mean, for the focus voice.
  const int n = std::min<int>(int(d.outputs.size()), 6);
  for (int o = n; o-- > 0;) {
    Rect b = cutRight(r, 6, 3);
    const PortSpec& ps = d.outputs[size_t(o)];
    float v = ps.kind == PortKind::Audio ? engine().outputPeak(m.id, o) : std::fabs(engine().outputMean(m.id, o));
    if (ps.kind == PortKind::Pitch) v = std::clamp(0.5f + engine().outputMean(m.id, o) / 8.f, 0.f, 1.f);
    if (!std::isfinite(v)) v = 0;
    v = std::clamp(v, 0.f, 1.f);
    gfx.fillRound(b, 2, th::inset);
    const float h = b.h * v;
    gfx.fillRound(Rect{b.x, b.b() - h, b.w, h}, 2, kindColor(ps.kind));
  }
}

void FrontPanel::drawEnvelopeShape(const PatchModule& m, const ModuleDef& d, Rect r) {
  const EnvKeys k = envKeys(d);
  gfx.fillRound(r, 4, th::inset);
  if (k.a < 0 || (k.d < 0 && k.r < 0)) {
    drawScope(m.id, r, th::category(d.category));
    return;
  }
  auto val = [&](int i, float def) { return i >= 0 ? engine().param(m.id, d.params[size_t(i)].key) : def; };
  // Times on a soft (sqrt) scale so short and long stages both read.
  const float a = std::sqrt(std::max(0.f, val(k.a, 0.01f))), dd = std::sqrt(std::max(0.f, val(k.d, 0.f)));
  const float rr = std::sqrt(std::max(0.f, val(k.r, 0.f)));
  float s = val(k.s, k.r < 0 ? 0.f : 1.f);
  if (k.s >= 0) s = d.params[size_t(k.s)].max > 1.5f ? s / d.params[size_t(k.s)].max : s;
  s = std::clamp(s, 0.f, 1.f);
  const float hold = k.r < 0 ? 0.f : 0.35f;
  const float total = std::max(0.05f, a + dd + hold + rr);
  const Rect in = r.inset(8, 6);
  auto X = [&](float t) { return in.x + in.w * t / total; };
  auto Y = [&](float v) { return in.b() - in.h * v; };
  const D2D1_POINT_2F pts[] = {{X(0), Y(0)}, {X(a), Y(1)}, {X(a + dd), Y(s)}, {X(a + dd + hold), Y(s)}, {X(total), Y(0)}};
  const Color c = th::category(d.category);
  gfx.fillPolygon(pts, 5, alpha(c, 0.12f));
  gfx.polyline(pts, 5, c, 1.8f);
  // Where the focus voice's envelope is now: a level line.
  const float live = engine().outputMean(m.id, 0);
  if (std::isfinite(live) && live > 0.002f) {
    const float y = Y(std::clamp(live, 0.f, 1.f));
    gfx.line(in.x, y, in.r(), y, alpha(th::text, 0.35f), 1);
    gfx.fillCircle(in.r() - 3, y, 3, th::text);
  }
}

void FrontPanel::drawScope(const std::string& module, Rect r, Color c) {
  gfx.fillRound(r, 4, th::inset);
  auto it = history_.find(module);
  if (it == history_.end() || it->second.seen < 2) return;
  const History& h = it->second;
  float lo = 1e9f, hi = -1e9f;
  for (int i = 0; i < h.seen; ++i) {
    lo = std::min(lo, h.v[(h.at + h.v.size() - 1 - size_t(i)) % h.v.size()]);
    hi = std::max(hi, h.v[(h.at + h.v.size() - 1 - size_t(i)) % h.v.size()]);
  }
  // Scale to -1..1 or 0..1 when it fits, so a scope keeps its size.
  if (lo >= -0.01f && hi <= 1.01f) {
    lo = 0;
    hi = 1;
  } else if (lo >= -1.01f && hi <= 1.01f) {
    lo = -1;
    hi = 1;
  }
  const float span = std::max(1e-3f, hi - lo);
  const Rect in = r.inset(6, 5);
  if (lo < 0 && hi > 0) {
    const float y0 = in.b() - in.h * (0 - lo) / span;
    gfx.line(in.x, y0, in.r(), y0, th::ghost, 1);
  }
  std::vector<D2D1_POINT_2F> pts;
  const int n = h.seen;
  for (int i = 0; i < n; ++i) {
    const float v = h.v[(h.at + h.v.size() - size_t(n) + size_t(i)) % h.v.size()];
    pts.push_back({in.x + in.w * float(i) / float(h.v.size() - 1), in.b() - in.h * (v - lo) / span});
  }
  gfx.polyline(pts.data(), pts.size(), c, 1.6f);
  gfx.fillCircle(pts.back().x, pts.back().y, 2.5f, c);
}

void FrontPanel::drawCard(const PatchModule& m, const ModuleDef& d, Rect r, bool scope) {
  const Color cat = th::category(d.category);
  gfx.fillRound(r, 6, th::panel);
  gfx.strokeRound(r, 6, th::border);
  Rect head = cutTop(r, kCardHead);
  gfx.fill(Rect{head.x + 1, head.y + 9, 3, 12}, cat);
  Rect meters = cutRight(head, 60);
  drawOutputs(m, d, meters.inset(6, 8));
  const uint64_t tid = id("cardtitle", hs(m.id));
  const bool hov = ui.hit(tid, head);
  ui.pressedOn(tid);
  gfx.text(W(d.name), Rect{head.x + 12, head.y, head.w - 12, head.h}, Font::Bold, th::text);
  const float tw = gfx.textWidth(W(d.name), Font::Bold);
  const bool global = patch().rateOf(m) == Rate::Global;
  gfx.text(W(m.id) + (global ? L" · global" : L""), Rect{head.x + 18 + tw, head.y + 1, head.w - tw - 18, head.h},
           Font::Tiny, th::faint);
  if (hov) {
    ui.tooltip(W(d.help.empty() ? d.wraps : d.help) + L"  (double-click: show in the patch)");
    if (ui.in.dbl) {
      host.select(m.id);
      page_ = PatchPage;
    }
  }

  Rect body = r.inset(10, 4);
  if (scope || isEnvelope(d)) {
    Rect plot = cutTop(body, kPlotH, 8);
    if (isEnvelope(d))
      drawEnvelopeShape(m, d, plot);
    else
      drawScope(m.id, plot, cat);
  }
  // Knobs in a grid, then the switches and menus.
  int knobs = 0;
  for (const auto& s : d.params) knobs += knobParam(s) ? 1 : 0;
  const int cols = std::clamp(knobs, 3, 5);
  int k = 0;
  for (size_t i = 0; i < d.params.size(); ++i) {
    const ParamSpec& s = d.params[i];
    if (!knobParam(s)) continue;
    const int col = k % cols, row = k / cols;
    const Rect cell{body.x + float(col) * kCell, body.y + float(row) * kCellH, kCell, kCellH};
    drawKnobCell(m, d, int(i), cell, cell.y + 24, kKnobR);
    ++k;
  }
  cutTop(body, float((knobs + cols - 1) / cols) * kCellH);
  for (size_t i = 0; i < d.params.size(); ++i) {
    if (knobParam(d.params[i])) continue;
    paramChoice(m, d, int(i), cutTop(body, 24, 4));
  }
  if (d.params.empty()) gfx.text(L"No parameters", cutTop(body, 20), Font::Small, th::faint);
}

float FrontPanel::focusedControlsHeight(const ModuleDef& d, float width) const {
  if (d.params.empty()) return 0.f;
  return 2 * kFocusInsetY + kFocusHeader + focusedLayout(d, width).contentHeight();
}

void FrontPanel::drawFocusedControls(const PatchModule& m, const ModuleDef& d, Rect view, Rect clip, float& scroll) {
  if (d.params.empty() || clip.w <= 0 || clip.h <= 0) return;
  Rect body = view.inset(kFocusInsetX, kFocusInsetY);
  body.w -= kFocusRail;
  const Rect header = cutTop(body, kFocusHeader);
  if (body.w <= 0 || body.h <= 0) return;

  const auto layout = focusedLayout(d, view.w);
  const float contentH = layout.contentHeight();
  const float maxScroll = std::max(0.f, contentH - body.h);
  if (clip.contains(ui.in.mx, ui.in.my) && !ui.in.ctrl && !ui.mouseBlocked() && ui.in.wheel != 0) {
    scroll -= ui.in.wheel * 48.f;
    ui.in.wheel = 0;
  }
  scroll = std::clamp(scroll, 0.f, maxScroll);

  gfx.pushClip(clip);
  gfx.fillRound(view, 5, th::panelHi);
  gfx.strokeRound(view, 5, th::border);
  gfx.text(L"PARAMETERS", header, Font::Header, th::dim);
  const float left = std::max(body.x, clip.x), top = std::max(body.y, clip.y);
  const Rect contentClip{left, top, std::min(body.r(), clip.r()) - left, std::min(body.b(), clip.b()) - top};
  if (contentClip.w > 0 && contentClip.h > 0) {
    gfx.pushClip(contentClip);
    ui.setHitClip(contentClip);
    const float y = body.y - scroll;
    const float knobW = std::min(90.f, body.w / float(layout.knobCols));
    const float knobX = body.cx() - knobW * float(layout.knobCols) * 0.5f;
    const float choiceW = (body.w - kFocusGap * float(layout.choiceCols - 1)) / float(layout.choiceCols);
    int knob = 0, choice = 0;
    if (hasSourceChoice(d)) {
      const Rect cell{body.x, y + layout.knobsH, choiceW, kFocusChoiceH};
      if (host.noteInSource) host.noteInSource(m, cell);
      ++choice;
    }
    for (size_t i = 0; i < d.params.size(); ++i) {
      if (knobParam(d.params[i])) {
        const Rect cell{knobX + knobW * float(knob % layout.knobCols),
                        y + kFocusKnobH * float(knob / layout.knobCols), knobW, kFocusKnobH};
        drawKnobCell(m, d, int(i), cell, cell.y + 25.f, 20.f, true);
        ++knob;
      } else {
        const Rect cell{body.x + (choiceW + kFocusGap) * float(choice % layout.choiceCols),
                        y + layout.knobsH + (kFocusChoiceH + kFocusGap) * float(choice / layout.choiceCols),
                        choiceW, kFocusChoiceH};
        paramChoice(m, d, int(i), cell, true);
        ++choice;
      }
    }
    if (layout.plotH > 0)
      drawEnvelopeShape(m, d, Rect{body.x, y + layout.knobsH + layout.choicesH + kFocusGap, body.w, kFocusPlotH});
    ui.clearHitClip();
    gfx.popClip();
  }
  if (maxScroll > 0) {
    const Rect track{body.r() + 4.f, body.y, 3.f, body.h};
    const float thumbH = std::min(track.h, std::max(18.f, track.h * body.h / contentH));
    gfx.fillRound(track, 1.5f, th::inset);
    gfx.fillRound(Rect{track.x, track.y + (track.h - thumbH) * scroll / maxScroll, track.w, thumbH}, 1.5f,
                  th::borderHi);
  }
  gfx.popClip();
}

void FrontPanel::drawCards(Rect r, const std::function<bool(const PatchModule&, const ModuleDef&)>& want, bool scopes,
                           const wchar_t* empty, float& scroll, std::string_view first) {
  Rect view = r.inset(14, 12);
  gfx.pushClip(r);
  ui.setHitClip(r);
  const float s = scroll;
  float x = view.x, y = view.y - s, rowH = 0;
  int shown = 0;
  // Copy ids first: a knob's menu or Assign can add modules while we draw.
  std::vector<std::string> ids;
  if (!first.empty()) ids.emplace_back(first);
  for (const auto& m : patch().modules)
    if (m.id != first) ids.push_back(m.id);
  for (const auto& mid : ids) {
    const PatchModule* found = patch().find(mid);
    const ModuleDef* d = found ? findModule(found->type) : nullptr;
    if (!found || !d || !want(*found, *d)) continue;
    const PatchModule copy = *found;  // Assign or a menu may add modules mid-draw
    const PatchModule* m = &copy;
    const float w = cardWidth(*d), h = cardHeight(*m, *d, scopes);
    if (x + w > view.r() && x > view.x) {
      x = view.x;
      y += rowH + kCardGap;
      rowH = 0;
    }
    const Rect card{x, y, w, h};
    if (card.b() >= r.y && card.y <= r.b()) drawCard(*m, *d, card, scopes);
    x += w + kCardGap;
    rowH = std::max(rowH, h);
    ++shown;
  }
  ui.clearHitClip();
  gfx.popClip();
  if (!shown) {
    gfx.text(empty, Rect{view.x, view.y + 24, view.w, 34}, Font::Normal, th::dim, HA::C);
    scroll = 0;
  } else {
    scrollArea(ui, r, y + s + rowH - view.y + 24, scroll);
  }
}

// ------------------------------------------------------------------ routing
void FrontPanel::drawRouting(Rect r, bool expressionOnly) {
  const Patch& p = patch();
  RoutePanel& routes = expressionOnly ? expressionRoutes_ : modulationRoutes_;
  std::vector<Src> all = sources();
  all.erase(std::remove_if(all.begin(), all.end(), [expressionOnly](const Src& s) {
              return isExpressionSource(s.key) != expressionOnly;
            }), all.end());
  if (std::none_of(all.begin(), all.end(), [&](const Src& s) { return s.key == routes.source; })) {
    routes.source = all.front().key;
    routes.sourceScroll = routes.destinationScroll = 0;
  }

  // Count destinations per source.
  std::map<std::string, int> count;
  for (const auto& m : p.mods) ++count[keyOf(m.from)];
  for (const auto& c : p.cables) ++count[keyOf(c.from)];

  // ---- the sources
  Rect left = cutLeft(r, std::clamp(r.w * 0.25f, 210.f, 280.f), 12);
  gfx.fillRound(left, 6, th::panel);
  gfx.strokeRound(left, 6, th::border);
  Rect list = left.inset(10, 8);
  gfx.text(L"SOURCES", cutTop(list, 22), Font::Header, th::dim);
  float& ls = routes.sourceScroll;
  if (routes.revealSource) {
    float selectedY = 0;
    std::wstring group;
    for (const auto& s : all) {
      if (s.group != group) {
        group = s.group;
        selectedY += 26;
      }
      if (s.key == routes.source) break;
      selectedY += 26;
    }
    if (selectedY < ls || selectedY + 24 > ls + list.h) ls = std::max(0.f, selectedY - 26);
    routes.revealSource = false;
  }
  gfx.pushClip(list);
  ui.setHitClip(list);
  float y = list.y - ls;
  std::wstring group;
  for (const auto& s : all) {
    if (s.group != group) {
      group = s.group;
      gfx.text(group == L"Note" ? L"EACH NOTE (per voice)" : (group == L"Performance" ? L"PERFORMANCE (channel)" : group),
               Rect{list.x, y + 6, list.w, 18}, Font::Header, th::faint);
      y += 26;
    }
    Rect row{list.x, y, list.w, 24};
    y += 26;
    if (row.b() < list.y || row.y > list.b()) continue;
    const uint64_t wid = id("src", hs(s.key));
    const bool hov = ui.hit(wid, row);
    ui.pressedOn(wid);
    const bool on = s.key == routes.source;
    gfx.fillRound(row, 4, on ? alpha(th::mod, 0.2f) : (hov ? th::panelHi : th::panel));
    if (on) gfx.strokeRound(row, 4, alpha(th::mod, 0.7f));
    const int n = count[s.key];
    gfx.text(s.label, Rect{row.x + 8, row.y, row.w - 90, row.h}, Font::Small, on ? th::text : th::dim);
    // Live value.
    const float v = sourceValue(s.key);
    if (expressionOnly) {
      const Rect value{row.r() - 86, row.y, 52, row.h};
      const std::wstring text = std::isfinite(v) ? (s.key == "note:pitch" ? fmt(L"%+.2f", v) : fmt(L"%.0f%%", v * 100)) : L"—";
      gfx.text(text, value, Font::MonoSmall, th::dim, HA::R);
    } else {
      const Rect bar{row.r() - 76, row.cy() - 2, 40, 4};
      gfx.fillRound(bar, 2, th::inset);
      if (std::isfinite(v)) gfx.fillRound(Rect{bar.x, bar.y, bar.w * std::clamp(std::fabs(v), 0.f, 1.f), bar.h}, 2, th::mod);
    }
    if (n) {
      Rect b{row.r() - 28, row.y + 4, 22, row.h - 8};
      gfx.fillRound(b, b.h * 0.5f, alpha(th::mod, 0.3f));
      gfx.text(std::to_wstring(n), b, Font::Tiny, th::text, HA::C);
    }
    if (hov) {
      ui.cursor = IDC_HAND;
      ui.tooltip(s.label);
    }
    if (ui.clickedOn(wid) && routes.source != s.key) {
      routes.source = s.key;
      routes.destinationScroll = 0;
    }
  }
  const float listH = y + ls - list.y;
  ui.clearHitClip();
  gfx.popClip();
  scrollArea(ui, list, listH, ls);

  // ---- its destinations
  gfx.fillRound(r, 6, th::panel);
  gfx.strokeRound(r, 6, th::border);
  gfx.pushClip(r);
  ui.setHitClip(r);
  Rect body = r.inset(16, 10);
  const std::string key = routes.source;
  Rect title = cutTop(body, 30);
  const Rect assign = cutRight(title, 118, 8);
  const Rect add = cutRight(title, 166, 12);
  gfx.text(sourceLabel(key), title, Font::Title, th::text);
  const bool armedHere = armed_ == key;
  const uint64_t assignId = id("arm", hs(key));
  if (ui.button(assignId, assign, armedHere ? L"Finish assigning" : L"Assign to knobs", !armedHere)) {
    if (armedHere) escape();
    else armAssignment(key);
  }
  if (ui.isHot(assignId)) ui.tooltip(L"Click a knob to add a route. Drag the knob to set its depth.");
  // Add a destination from a list of every parameter.
  {
    std::vector<std::wstring> items;
    std::vector<std::pair<std::string, std::string>> targets;
    for (const auto& m : p.modules) {
      const ModuleDef* d = findModule(m.type);
      if (!d || (m.type.rfind("io.", 0) == 0 && m.type != "io.voice" && m.type != "io.out" && m.type != "io.final"))
        continue;
      for (const auto& s : d->params) {
        // Only what a route can reach (sanitize() drops routes onto the rest, e.g. Final Output's pans).
        if (!knobParam(s) || !s.modulatable) continue;
        items.push_back(W(m.id) + L" · " + W(s.name));
        targets.push_back({m.id, s.key});
      }
    }
    const int pick = ui.dropdown(id("adddest", hs(key)), add, L"+ Add destination", items);
    if (pick >= 0 && size_t(pick) < targets.size()) addRoute(key, targets[size_t(pick)].first, targets[size_t(pick)].second, 0.5f);
  }
  if (key.rfind("note:", 0) == 0)
    gfx.text(L"Each voice gets its own note's value; on a global module it's the newest note.", cutTop(body, 18),
             Font::Small, th::faint);
  else if (key.rfind("macro:", 0) == 0)
    gfx.text(L"Move this macro below or from a MIDI controller.",
             cutTop(body, 18), Font::Small, th::faint);
  else
    gfx.text(L"An effective depth of +100% spans the parameter's full range.", cutTop(body, 18),
             Font::Small, th::faint);
  cutTop(body, 6);
  gfx.text(L"DESTINATIONS", cutTop(body, 22), Font::Header, th::dim);
  const Rect destinationList = body;
  gfx.pushClip(destinationList);
  ui.setHitClip(destinationList);
  body.y -= routes.destinationScroll;

  auto drawLiveParam = [&](Rect live, const PortRef& to, const ModuleDef* d, int pi) {
    gfx.fillRound(live, 3, th::inset);
    if (!d || pi < 0) return;
    const ParamSpec& spec = d->params[size_t(pi)];
    const float base = spec.toNorm(engine().param(to.module, spec.key));
    const float now = engine().paramModulated(to.module, pi);
    Rect track = live.inset(6, live.h * 0.5f - 2);
    gfx.fill(track, th::ghost);
    gfx.fill(Rect{track.x + track.w * base - 1, track.y - 4, 2, track.h + 8}, th::glass);
    if (std::isfinite(now)) gfx.fillCircle(track.x + track.w * std::clamp(now, 0.f, 1.f), track.cy(), 4, th::mod);
  };
  int removeMod = -1, removeCable = -1;
  int rows = 0;
  for (size_t i = 0; i < p.mods.size(); ++i) {
    const ModRoute& mr = p.mods[i];
    if (keyOf(mr.from) != key) continue;
    ++rows;
    const PatchModule* dm = p.find(mr.to.module);
    const ModuleDef* dd = dm ? findModule(dm->type) : nullptr;
    const int pi = dd ? dd->paramIndex(mr.to.port) : -1;
    const std::wstring dest = W(mr.to.module) + L" · " + (pi >= 0 ? W(dd->params[size_t(pi)].name) : W(mr.to.port));
    Rect row = cutTop(body, 30, 6);
    Rect x = cutRight(row, 26, 6);
    Rect live = cutRight(row, 150, 10);
    const float amount = routeGain(p, mr);
    std::wstring depth = fmt(L"%+.0f%%", mr.depth * 100);
    if (amount != 1.f) depth += fmt(L" (%+.0f%% effective)", mr.depth * amount * 100);
    float norm = (mr.depth + 1.f) * 0.5f;
    if (ui.slider(id("depth", i * 7919 + hs(mr.to.module + mr.to.port)), row, norm, 0.5f, dest, depth, th::mod)) {
      engine().edit().mods[i].depth = std::clamp(norm * 2.f - 1.f, -1.f, 1.f);
      host.deferCommit();
    }
    drawLiveParam(live, mr.to, dd, pi);
    if (ui.button(id("rmroute", i * 31 + std::hash<std::wstring>{}(dest)), x, L"\x00D7")) removeMod = int(i);
  }
  for (size_t i = 0; i < p.cables.size(); ++i) {
    const Cable& c = p.cables[i];
    if (keyOf(c.from) != key) continue;
    ++rows;
    const PatchModule* dm = p.find(c.to.module);
    const ModuleDef* dd = dm ? findModule(dm->type) : nullptr;
    const PortSpec* input = endpointSpec(dd, c.to.port, true);
    Rect row = cutTop(body, 30, 6);
    Rect x = cutRight(row, 26, 6);
    if (input && input->paramIndex >= 0) drawLiveParam(cutRight(row, 150, 10), c.to, dd, input->paramIndex);
    gfx.fillRound(row, 3, th::inset);
    Rect amount = cutRight(row, 65, 8);
    gfx.text(L"Cable into " + W(c.to.module) + L" · " + W(input ? input->name : c.to.port), row.inset(8, 0),
             Font::Small, th::dim);
    gfx.text(fmt(L"%+.0f%%", connectionGain(p, c.from, c.to) * 100), amount.inset(6, 0), Font::Mono, th::text, HA::R);
    if (ui.button(id("rmcable", i * 37 + hs(c.to.module + c.to.port)), x, L"\x00D7")) removeCable = int(i);
  }
  if (!rows) {
    cutTop(body, 20);
    gfx.text(L"Nothing follows " + sourceLabel(key) + L" yet.", cutTop(body, 22), Font::Normal, th::dim);
    gfx.text(L"Add a destination by name or use Assign to knobs.",
             cutTop(body, 20), Font::Small, th::faint);
  }
  ui.clearHitClip();
  gfx.popClip();
  gfx.popClip();
  scrollArea(ui, destinationList, body.y + routes.destinationScroll - destinationList.y, routes.destinationScroll);
  if (removeMod >= 0) {
    engine().edit().mods.erase(engine().edit().mods.begin() + removeMod);
    inst.commitEdit();
  } else if (removeCable >= 0) {
    Patch& e = engine().edit();
    const Cable c = e.cables[size_t(removeCable)];
    e.cables.erase(e.cables.begin() + removeCable);
    inst.commitEdit();
    const PatchModule* dm = patch().find(c.to.module);
    const PortSpec* input = endpointSpec(dm ? findModule(dm->type) : nullptr, c.to.port, true);
    host.say(L"Unplugged " + sourceLabel(key) + L" from " + W(c.to.module) + L" " +
                 W(input ? input->name : c.to.port), 5);
  }
}

void FrontPanel::drawNoteReadout(Rect r) {
  gfx.fillRound(r, 6, th::panel);
  gfx.strokeRound(r, 6, th::border);
  Rect row = r.inset(12, 0);
  gfx.text(L"LATEST VOICE", cutLeft(row, 116, 8), Font::Header, th::dim);
  const int focus = engine().focusLane();
  if (focus >= 0) {
    const auto lv = engine().laneView(focus);
    const std::wstring note = std::wstring(kNoteNames[lv.note % 12]) + std::to_wstring(lv.note / 12 - 1);
    gfx.text(note + L"  ·  Voice " + std::to_wstring(focus + 1), cutLeft(row, 114), Font::Bold, th::text);
    gfx.text(lv.gate ? L"Held" : L"Releasing", cutLeft(row, 104, 8), Font::Small, lv.gate ? th::ok : th::dim);
    const std::pair<const wchar_t*, float> values[] = {{L"Velocity", lv.velocity}, {L"Pressure", lv.pressure},
                                                     {L"Timbre", lv.timbre}};
    for (const auto& [label, value] : values)
      gfx.text(std::wstring(label) + L"  " + fmt(L"%.0f%%", value * 100), cutLeft(row, 126, 8), Font::Small, th::dim);
  } else {
    gfx.text(L"Play a note to see velocity, pressure and timbre.", row, Font::Small, th::dim);
  }
}

// ------------------------------------------------------------------ macros
void FrontPanel::drawMacros(Rect r) {
  const Patch& p = patch();
  const int hardwareBank = engine().macroPage();
  Rect controls = cutLeft(r, 244, 12);
  gfx.text(L"MACROS", cutTop(controls, 14, 3), Font::Header, th::dim);

  const uint64_t displayId = id("macro-view-bank");
  static const std::vector<std::wstring> displayBanks = {L"Follow", L"A", L"B", L"C", L"D"};
  Rect display = cutTop(controls, 21, 3);
  gfx.text(L"View bank", cutLeft(display, 68, 6), Font::Small, th::dim);
  const int displayPick = ui.segmented(displayId, display, displayBanks, macroDisplayPage_ + 1);
  if (displayPick >= 0) macroDisplayPage_ = displayPick - 1;
  if (ui.isHot(displayId ^ 0x1000)) ui.tooltip(L"Show the bank your MIDI knobs control");

  const uint64_t hardwareId = id("macro-midi-bank");
  static const std::vector<std::wstring> hardwareBanks = {L"A", L"B", L"C", L"D"};
  Rect hardware = cutTop(controls, 21);
  gfx.text(L"MIDI knobs", cutLeft(hardware, 68, 6), Font::Small, th::dim);
  const int hardwarePick = ui.segmented(hardwareId, hardware, hardwareBanks, hardwareBank);
  if (hardwarePick >= 0 && hardwarePick != hardwareBank)
    engine().command(Command{CommandType::SetMacroPage, hardwarePick, 0});
  for (int i = 0; i < kMacroPages; ++i)
    if (ui.isHot(hardwareId ^ uint64_t(0x1000 + i)))
      ui.tooltip(L"CC 16–23 control these macros. CC 24 changes the bank.");

  const int bank = macroDisplayPage_ < 0 ? hardwareBank : macroDisplayPage_;
  const bool live = bank == hardwareBank;
  gfx.fillRound(r, 6, live ? alpha(th::copper, 0.07f) : th::inset);
  gfx.strokeRound(r, 6, live ? alpha(th::copper, 0.45f) : th::border);
  std::map<std::string, int> destinationCount;
  for (const auto& route : p.mods) {
    const std::string key = keyOf(route.from);
    if (key.rfind("macro:", 0) == 0) ++destinationCount[key];
  }

  constexpr int knobsPerBank = kMacroCount / kMacroPages;
  const float w = r.w / knobsPerBank;
  const float cy = r.y + (r.h - 27.f) * 0.5f;
  const float radius = std::clamp(cy - r.y - 2.f, 14.f, 20.f);
  const Color arc = live ? th::copper : mix(th::copper, th::dim, 0.35f);
  for (int k = 0; k < knobsPerBank; ++k) {
    const int i = bank * knobsPerBank + k;
    const Rect cell{r.x + w * float(k), r.y, w, r.h};
    const std::string key = "macro:" + std::to_string(i);
    const uint64_t wid = id("macro", uint64_t(i));
    const bool waiting = live && !engine().macroPickedUp(i);
    float value = engine().macro(i);
    if (armed_ == key) gfx.strokeCircle(cell.cx(), cy, radius + 4, th::mod, 2);
    if (ui.knob(wid, cell.cx(), cy, radius, value, 0, arc, waiting)) inst.setMacro(i, value);

    const std::string& name = p.macroNames[size_t(i)];
    const std::wstring label = name.empty() ? L"Macro " + std::to_wstring(i + 1) : W(name);
    gfx.text(label, Rect{cell.x + 4, cell.b() - 26, cell.w - 8, 14}, Font::Label,
             name.empty() ? th::dim : th::text, HA::C);
    const auto found = destinationCount.find(key);
    const int count = found != destinationCount.end() ? found->second : 0;
    const std::wstring routes = std::to_wstring(count) + (count == 1 ? L" route" : L" routes");
    const std::wstring percent = fmt(L"%.0f%%", value * 100);
    gfx.text(count ? percent + L" · " + routes : percent, Rect{cell.x, cell.b() - 13, cell.w, 12},
             Font::MonoSmall, count ? th::mod : th::dim, HA::C);
    if (!ui.isHot(wid)) continue;

    std::wstring tip = sourceLabel(key) + L" · " + percent + L" · " + routes;
    tip += waiting ? L" · waiting for MIDI knob pickup" : L" · right-click for routes";
    ui.tooltip(tip);
    if (ui.in.rpressed) {
      menuActions_.clear();
      std::vector<std::wstring> items = {L"Assign by clicking knobs", L"Show routes", L"Clear routes"};
      menuActions_.push_back([this, key] { armAssignment(key); });
      menuActions_.push_back([this, key] { showRoutes(key); });
      menuActions_.push_back([this, key] { removeRoutesFrom(key); });
      menuOwner_ = id("macromenu", uint64_t(i));
      ui.openMenu(menuOwner_, Rect{cell.x, cy + radius, cell.w, 2}, std::move(items));
    }
  }
}

// ------------------------------------------------------------------ Launchpad
void FrontPanel::memberRow(Rect& body, const RemoteView& v, const std::string& res, const std::string& member,
                           const Json& prop, const Json& value, float labelW) {
  RemoteDevices& devs = inst.devices();
  const std::wstring title = W(prop["title"].asString(member));
  const std::wstring hint = memberHint(member);
  Rect row = cutTop(body, 30, 4);
  Rect label = cutLeft(row, labelW, 10);
  gfx.text(title, label, Font::Small, th::dim);
  const uint64_t wid = id("lp", hs(res + "/" + member) ^ v.muid);
  const std::string type = prop["type"].asString("");
  auto set = [&](const Json& j) { devs.change(v.muid, res, member, j); };
  const RemoteResource* rr = v.resource(res);
  const bool canSet = rr && rr->canSet;

  if (type == "boolean") {
    const bool on = value.asBool(false);
    Rect c = cutLeft(row, 120);
    if (ui.chip(wid, c, on ? L"On" : L"Off", on, th::ci) && canSet) set(Json(!on));
  } else if (type == "integer" && prop["minimum"].isNumber() && prop["maximum"].isNumber()) {
    const int lo = prop["minimum"].asInt(), hi = prop["maximum"].asInt();
    const int cur = value.asInt(lo);
    if (member == "root" && lo == 0 && hi == 11) {
      std::vector<std::wstring> names(kNoteNames, kNoteNames + 12);
      const int pick = ui.segmented(wid, row, names, cur);
      if (pick >= 0 && pick != cur && canSet) set(Json(pick));
    } else if (member == "scale" && !v.scaleNames.empty()) {
      // Only the scales the device's current tuning offers (firmware with
      // intonation refuses the others).
      std::vector<int> offered;
      if (res == RemoteDevices::kScale && v.scale["tuning"].isNumber()) {
        for (int i : intonation::scalesFor(v.scale["tuning"].asInt()))
          if (size_t(i) < v.scaleNames.size()) offered.push_back(i);
      } else {
        for (size_t i = 0; i < v.scaleNames.size(); ++i) offered.push_back(int(i));
      }
      std::vector<std::wstring> items;
      int checked = -1;
      for (size_t k = 0; k < offered.size(); ++k) {
        items.push_back(W(v.scaleNames[size_t(offered[k])]));
        if (offered[k] == cur) checked = int(k);
      }
      const std::wstring label2 =
          cur >= 0 && size_t(cur) < v.scaleNames.size() ? W(v.scaleNames[size_t(cur)]) : std::to_wstring(cur);
      const int pick = ui.dropdown(wid, cutLeft(row, std::min(row.w, 260.f)), label2, items, checked);
      if (pick >= 0 && offered[size_t(pick)] != cur && canSet) set(Json(offered[size_t(pick)]));
    } else if (hi - lo <= 7) {
      std::vector<std::wstring> items;
      for (int i = lo; i <= hi; ++i) items.push_back(std::to_wstring(i));
      const int pick = ui.segmented(wid, cutLeft(row, std::min(row.w, float(hi - lo + 1) * 34.f)), items, cur - lo);
      if (pick >= 0 && pick + lo != cur && canSet) set(Json(pick + lo));
    } else {
      Rect minus = cutLeft(row, 30, 4);
      Rect val = cutLeft(row, 56, 4);
      Rect plus = cutLeft(row, 30, 4);
      if (ui.button(wid ^ 1, minus, L"\x2212", false, canSet && cur > lo)) set(Json(cur - 1));
      gfx.fillRound(val, 4, th::inset);
      gfx.text(std::to_wstring(cur), val, Font::MonoBold, th::text, HA::C);
      if (ui.button(wid ^ 2, plus, L"+", false, canSet && cur < hi)) set(Json(cur + 1));
    }
  } else if (type == "string" && prop["enum"].isArray()) {
    std::vector<std::string> opts;
    for (const auto& o : prop["enum"].items())
      if (o.isString()) opts.push_back(o.asString());
    const std::string cur = value.asString("");
    int at = -1;
    std::vector<std::wstring> items;
    for (size_t i = 0; i < opts.size(); ++i) {
      items.push_back(pretty(opts[i]));
      if (opts[i] == cur) at = int(i);
    }
    int pick = -1;
    if (opts.size() <= 5)
      pick = ui.segmented(wid, cutLeft(row, std::min(row.w, float(opts.size()) * 96.f)), items, at);
    else
      pick = ui.dropdown(wid, cutLeft(row, std::min(row.w, 260.f)), at >= 0 ? items[size_t(at)] : W(cur), items, at);
    if (pick >= 0 && pick != at && canSet) set(Json(opts[size_t(pick)]));
  } else {
    gfx.text(value.isString() ? W(value.asString()) : W(value.dump()), row, Font::Mono, th::text);
  }
  if (!hint.empty()) {
    Rect h = cutTop(body, 16, 4);
    gfx.text(hint, Rect{h.x + labelW + 10, h.y, h.w - labelW - 10, h.h}, Font::Tiny, th::faint);
  }
}

void FrontPanel::drawLaunchpad(Rect r) {
  RemoteDevices& devs = inst.devices();
  Rect view = r.inset(14, 12);

  // Which device.
  std::vector<const RemoteView*> pads;
  for (const auto& v : devs.views())
    if (v.resource(RemoteDevices::kScale) || v.resource(RemoteDevices::kPlay) || v.launchpad) pads.push_back(&v);
  const RemoteView* v = nullptr;
  for (const auto* p : pads)
    if (p->muid == deviceMuid_) v = p;
  if (!v && !pads.empty()) v = pads.front();

  Rect bar = cutTop(view, 44, 12);
  gfx.fillRound(bar, 6, th::panel);
  gfx.strokeRound(bar, 6, th::border);
  Rect b = bar.inset(12, 8);
  if (ui.button(id("lpfind"), cutRight(b, 130, 8), L"Find devices", pads.empty())) host.findDevices();
  if (v) {
    gfx.fillCircle(b.x + 6, b.cy(), 5, v->ready ? th::ok : th::warn);
    wchar_t muid[16];
    std::swprintf(muid, 16, L"%07X", v->muid);
    std::wstring line = W(v->name) + L"   ·   " + host.sourceName(v->source) + L"   ·   MUID " + muid;
    gfx.text(line, Rect{b.x + 18, b.y, b.w - 18, b.h}, Font::Bold, th::text);
    if (pads.size() > 1) {
      std::vector<std::wstring> items;
      for (const auto* p : pads) items.push_back(W(p->name) + L" · " + host.sourceName(p->source));
      const int pick = ui.dropdown(id("lppick"), cutRight(b, 220, 8), L"Switch device", items);
      if (pick >= 0) deviceMuid_ = pads[size_t(pick)]->muid;
    }
  } else {
    gfx.text(L"No Launchpad found yet", Rect{b.x, b.y, b.w, b.h}, Font::Bold, th::dim);
  }

  if (!v) {
    Rect msg = view;
    cutTop(msg, 30);
    gfx.text(L"Connect a Launchpad Pro MIDI 2.0 running the IC-Alchemy firmware.", cutTop(msg, 24), Font::Normal, th::dim, HA::C);
    gfx.text(L"Pick it (or All inputs) under MIDI at the top, then press Find devices.", cutTop(msg, 22), Font::Small,
             th::faint, HA::C);
    gfx.text(L"Alembic asks over MIDI-CI and edits its scale and pad settings with Property Exchange.", cutTop(msg, 22),
             Font::Small, th::faint, HA::C);
    return;
  }
  if (!v->status.empty()) {
    Rect st = cutTop(view, 26, 8);
    gfx.fillRound(st, 4, alpha(th::warn, 0.12f));
    gfx.text(W(v->status), st.inset(10, 0), Font::Small, th::warn);
  }
  if (!v->ready) {
    gfx.text(L"Reading the device's resources...", cutTop(view, 24), Font::Normal, th::dim);
    return;
  }

  // Two columns of settings and a third that ties the pads to the sound.
  const float colW = (view.w - 24) / 3.f;
  auto column = [&](Rect c, const char* res, const wchar_t* title) {
    gfx.fillRound(c, 6, th::panel);
    gfx.strokeRound(c, 6, th::border);
    Rect body = c.inset(14, 8);
    const RemoteResource* rr = v->resource(res);
    section(body, title);
    if (!rr) {
      gfx.text(L"This device doesn't offer it.", cutTop(body, 20), Font::Small, th::faint);
      return;
    }
    const Json& value = std::string(res) == RemoteDevices::kScale ? v->scale : v->play;
    if (!value.isObject()) {
      gfx.text(L"Waiting for its value...", cutTop(body, 20), Font::Small, th::faint);
      return;
    }
    const bool scaleRes = std::string(res) == RemoteDevices::kScale;
    const bool tuned = scaleRes && value["tuning"].isNumber();
    if (tuned) {
      // Tuning and A4 are chosen on the Intonation page, which shows the whole library.
      const intonation::TuningInfo t = intonation::tuningInfo(value["tuning"].asInt());
      Rect row = cutTop(body, 30, 4);
      gfx.text(L"Intonation", cutLeft(row, 130, 10), Font::Small, th::dim);
      if (ui.button(id("lpito", v->muid), cutRight(row, 96, 8), L"Choose 26")) page_ = Intonation;
      gfx.text(W(t.name) + L"  \x00B7  " + W(intonation::a4Text(value["a4Tenths"].asInt(intonation::kA4Default))), row,
               Font::Bold, th::text);
    }
    for (const auto& kv : rr->schema["properties"].members()) {
      if (tuned && (kv.first == "tuning" || kv.first == "a4Tenths")) continue;
      memberRow(body, *v, res, kv.first, kv.second, value[kv.first], 130);
    }
    if (!rr->canSet) gfx.text(L"Read only on this device.", cutTop(body, 20), Font::Small, th::faint);
  };
  Rect c1 = cutLeft(view, colW, 12);
  Rect c2 = cutLeft(view, colW, 12);
  column(c1, RemoteDevices::kScale, L"SCALE");
  column(c2, RemoteDevices::kPlay, L"PADS");

  // The pads and the sound.
  gfx.fillRound(view, 6, th::panel);
  gfx.strokeRound(view, 6, th::border);
  Rect body = view.inset(14, 8);
  section(body, L"WHAT THE PADS PLAY");
  const Patch& p = patch();
  for (const char* src : {"note:vel", "note:press", "note:timbre"}) {
    std::vector<std::wstring> dests;
    for (const auto& m : p.mods) {
      if (keyOf(m.from) != src) continue;
      dests.push_back(W(m.to.module) + L" " + W(m.to.port) + fmt(L" %+.0f%%", m.depth * routeGain(p, m) * 100));
    }
    for (const auto& c : p.cables) {
      if (keyOf(c.from) != src) continue;
      const PatchModule* dm = p.find(c.to.module);
      const PortSpec* input = endpointSpec(dm ? findModule(dm->type) : nullptr, c.to.port, true);
      dests.push_back(W(c.to.module) + L" " + W(input ? input->name : c.to.port) +
                      fmt(L" %+.0f%% (cable)", connectionGain(p, c.from, c.to) * 100));
    }
    Rect head = cutTop(body, 22);
    gfx.text(sourceLabel(src), head, Font::Bold, th::text);
    const uint64_t eid = id("lpedit", hs(src));
    if (ui.button(eid, cutRight(head, 70), L"Edit")) {
      showRoutes(src);
    }
    if (dests.empty()) gfx.text(L"goes nowhere yet", cutTop(body, 18), Font::Small, th::faint);
    for (size_t i = 0; i < dests.size() && i < 4; ++i) gfx.text(L"\x2192 " + dests[i], cutTop(body, 17), Font::Small, th::dim);
    if (dests.size() > 4) gfx.text(L"and " + std::to_wstring(dests.size() - 4) + L" more", cutTop(body, 17), Font::Small, th::faint);
    cutTop(body, 8);
  }
  cutTop(body, 6);
  gfx.text(L"Pressure with Instant threshold starts at the first touch,", cutTop(body, 16), Font::Tiny, th::faint);
  gfx.text(L"so a light hold already moves what pressure controls.", cutTop(body, 16), Font::Tiny, th::faint);
}

// ------------------------------------------------------------------ Intonation
namespace {
Color familyColor(intonation::Family f) {
  switch (f) {
    case intonation::Family::Equal: return rgb(0x5FD4E6);
    case intonation::Family::Just: return rgb(0xF2D06B);
    case intonation::Family::Temperament: return rgb(0xE8A06A);
    case intonation::Family::Indian: return rgb(0xE45F8C);
    case intonation::Family::Xeno: return rgb(0xB58CFF);
  }
  return th::glass;
}
}  // namespace

void FrontPanel::drawIntonation(Rect r) {
  namespace ito = intonation;
  const ito::Setting cur = inst.intonation();
  ito::Setting next = cur;
  const ito::TuningInfo tun = ito::tuningInfo(cur.tuningId);
  const Color fam = familyColor(tun.family);
  Rect view = r.inset(14, 12);

  // ---- the link to a Launchpad
  {
    Rect bar = cutTop(view, 44, 12);
    gfx.fillRound(bar, 6, th::panel);
    gfx.strokeRound(bar, 6, th::border);
    Rect b = bar.inset(12, 8);
    const bool linked = inst.intonationLinked();
    if (ui.chip(id("itlink"), cutLeft(b, 180, 14), L"Link to Launchpad", linked, th::ci)) inst.setIntonationLink(!linked);
    if (ui.isHot(id("itlink")))
      ui.tooltip(L"Linked: Alembic and the Launchpad share one tuning, tonic, A4 and scale; a change on either shows on both");
    Color dot = th::faint;
    std::wstring line;
    switch (inst.linkState()) {
      case Instrument::Link::Off:
        line = L"Not linked: this setting is Alembic's alone.";
        break;
      case Instrument::Link::NoDevice:
        line = L"No Launchpad found yet. Alembic plays this setting on its own.";
        dot = th::warn;
        break;
      case Instrument::Link::Waiting:
        line = L"Reading the Launchpad's scale settings...";
        dot = th::warn;
        break;
      case Instrument::Link::OldFirmware:
        line = L"This Launchpad's firmware has no intonation yet. Update it to share tunings.";
        dot = th::bad;
        break;
      case Instrument::Link::Linked: {
        const RemoteView* v = inst.devices().view(inst.linkedDevice());
        line = L"Linked to " + (v ? W(v->name) + L" on " + host.sourceName(v->source) : std::wstring(L"the Launchpad")) +
               L". Its Tuning page (button 97) and this page stay in step.";
        dot = th::ok;
        break;
      }
    }
    if (inst.linkState() == Instrument::Link::NoDevice && ui.button(id("itfind"), cutRight(b, 130, 8), L"Find devices"))
      host.findDevices();
    gfx.fillCircle(b.x + 6, b.cy(), 5, dot);
    gfx.text(line, Rect{b.x + 18, b.y, b.w - 18, b.h}, Font::Normal, th::text);
  }

  const float colW = (view.w - 24) / 3.f;
  Rect c1 = cutLeft(view, colW, 12), c2 = cutLeft(view, colW, 12), c3 = view;
  for (const Rect& c : {c1, c2, c3}) {
    gfx.fillRound(c, 6, th::panel);
    gfx.strokeRound(c, 6, th::border);
  }

  // ---- the library, by family
  {
    Rect body = c1.inset(14, 8);
    int lastFamily = -1;
    Rect row;
    int inRow = 0;
    const float chipW = (body.w - 6) / 2.f;
    for (int i = 0; i < ito::tuningCount(); ++i) {
      const ito::TuningInfo t = ito::tuningAt(i);
      if (int(t.family) != lastFamily) {
        lastFamily = int(t.family);
        std::string n = ito::familyName(t.family);
        for (auto& ch : n) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        section(body, W(n));
        inRow = 0;
      }
      if (inRow == 0) row = cutTop(body, 24, 4);
      const Rect chipR = cutLeft(row, chipW, 6);
      inRow = (inRow + 1) % 2;
      const uint64_t wid = id("ittun", uint64_t(t.id) + 1);
      if (ui.chip(wid, chipR, W(t.name), t.id == cur.tuningId, familyColor(t.family))) {
        next.tuningId = t.id;
        next.scale = ito::scaleFor(t.id, cur.scale);
      }
      if (ui.isHot(wid)) {
        const std::wstring per = std::to_wstring(t.degrees) + L" degrees per " +
                                 (t.periodCents == 1200 ? std::wstring(L"octave") : fmt(L"%.1f-cent period", t.periodCents));
        ui.tooltip(W(t.detail) + (t.detail.empty() ? L"" : L"  \x00B7  ") + per);
      }
    }
  }

  // ---- tonic, reference pitch and scale
  {
    Rect body = c2.inset(14, 8);
    section(body, L"TONIC (1/1)");
    std::vector<std::wstring> names(kNoteNames, kNoteNames + 12);
    const int pick = ui.segmented(id("ittonic"), cutTop(body, 28, 4), names, cur.tonic);
    if (pick >= 0) next.tonic = pick;
    gfx.text(L"Where 1/1 (Sa) sits. A linked Launchpad uses it as its root.", cutTop(body, 16), Font::Tiny, th::faint);

    section(body, L"REFERENCE PITCH (A4)");
    Rect steps = cutTop(body, 28, 6);
    const float bw = 46.f;
    struct Step {
      const wchar_t* label;
      int tenths;
    };
    const Step down[] = {{L"\x2212" L"1", -10}, {L"\x2212" L"0.1", -1}}, up[] = {{L"+0.1", 1}, {L"+1", 10}};
    for (const Step& st : down)
      if (ui.button(id("ita4", uint64_t(st.tenths + 100)), cutLeft(steps, bw, 4), st.label, false, cur.a4Tenths + st.tenths >= ito::kA4Min))
        next.a4Tenths = cur.a4Tenths + st.tenths;
    Rect upR = cutRight(steps, bw * 2 + 4);
    for (const Step& st : up)
      if (ui.button(id("ita4", uint64_t(st.tenths + 100)), cutLeft(upR, bw, 4), st.label, false, cur.a4Tenths + st.tenths <= ito::kA4Max))
        next.a4Tenths = cur.a4Tenths + st.tenths;
    gfx.fillRound(steps, 4, th::inset);
    gfx.text(W(ito::a4Text(cur.a4Tenths)), steps, Font::MonoBold, cur.a4Tenths == ito::kA4Default ? th::text : th::glass, HA::C);
    Rect presets = cutTop(body, 24, 4);
    const struct {
      const wchar_t* label;
      int tenths;
    } kPresets[] = {{L"415 Baroque", 4150}, {L"432", 4320}, {L"440", 4400}, {L"442", 4420}};
    const float pw = (presets.w - 12) / 4.f;
    for (const auto& p : kPresets)
      if (ui.chip(id("ita4p", uint64_t(p.tenths)), cutLeft(presets, pw, 4), p.label, cur.a4Tenths == p.tenths, th::glass))
        next.a4Tenths = p.tenths;

    const std::vector<int> scales = ito::scalesFor(cur.tuningId);
    section(body, L"SCALE  \x00B7  " + std::to_wstring(scales.size()) + L" IN THIS TUNING");
    const int cols = scales.size() > 12 ? 2 : 1;
    const float sw = (body.w - float(cols - 1) * 6) / float(cols);
    const float rowH = scales.size() > 24 ? 21.f : 24.f;
    Rect srow;
    for (size_t i = 0; i < scales.size(); ++i) {
      if (i % size_t(cols) == 0) srow = cutTop(body, rowH, 3);
      if (srow.b() > c2.b() - 6) break;
      const ito::ScaleDef& d = ito::scale(scales[i]);
      if (ui.chip(id("itscale", uint64_t(scales[i]) + 1), cutLeft(srow, sw, 6), W(d.name), scales[i] == cur.scale, fam))
        next.scale = scales[i];
    }
  }

  // ---- one period, drawn as a circle
  {
    Rect body = c3.inset(14, 8);
    section(body, L"ONE PERIOD");
    const int n = tun.degrees;
    const double period = tun.periodCents;
    const std::vector<int> inScale = ito::scaleDegrees(cur);
    const float side = std::min(body.w, body.h * 0.55f);
    Rect circ = cutTop(body, side, 8);
    const float cx = circ.cx(), cy = circ.cy(), rad = side * 0.5f - 18.f;
    auto at = [&](double cents, float rr) {
      const float a = float(-kPi / 2 + 2 * kPi * cents / period);
      return D2D1::Point2F(cx + std::cos(a) * rr, cy + std::sin(a) * rr);
    };
    gfx.strokeCircle(cx, cy, rad, th::border, 1.5f);
    // 12-EDO semitones for reference, outside the ring.
    for (int k = 0; k * 100.0 < period; ++k) {
      const auto p0 = at(k * 100.0, rad + 6), p1 = at(k * 100.0, rad + 12);
      gfx.line(p0.x, p0.y, p1.x, p1.y, k % 12 == 0 ? th::dim : th::faint, 1.f);
    }
    // Every degree of the tuning, inside the ring.
    for (int d = 0; d < n; ++d) {
      const double c = ito::degreeCents(cur.tuningId, d);
      const auto p0 = at(c, rad - 8), p1 = at(c, rad);
      gfx.line(p0.x, p0.y, p1.x, p1.y, alpha(fam, 0.45f), 1.f);
    }
    // The scale's degrees, as dots on the ring.
    for (int d : inScale) {
      const auto p = at(ito::degreeCents(cur.tuningId, d), rad);
      const bool tonic = d == 0;
      gfx.fillCircle(p.x, p.y, tonic ? 6.f : 4.5f, tonic ? th::copper : fam);
    }
    gfx.text(W(tun.shortName), Rect{cx - rad, cy - 26, 2 * rad, 20}, Font::Big, th::text, HA::C);
    gfx.text(std::to_wstring(n) + (period == 1200 ? L" per octave" : L" per " + fmt(L"%.0f c", period)),
             Rect{cx - rad, cy - 4, 2 * rad, 16}, Font::Small, th::dim, HA::C);
    gfx.text(W(ito::scale(cur.scale).name), Rect{cx - rad, cy + 12, 2 * rad, 16}, Font::Small, fam, HA::C);

    // Keep live pitch feedback as text, including notes outside the scale.
    const int tonicNote = ito::tonicNote(cur);
    std::vector<bool> held(size_t(n), false);
    for (int note = 0; note < 128; ++note)
      if (engine().noteHeld(note)) held[size_t(((note - tonicNote) % n + n) % n)] = true;
    std::wstring heldDegrees;
    for (int d = 0; d < n; ++d) {
      if (!held[size_t(d)]) continue;
      if (!heldDegrees.empty()) heldDegrees += L", ";
      heldDegrees += std::to_wstring(d);
    }
    if (!heldDegrees.empty())
      gfx.text(L"Held degrees  " + heldDegrees, cutTop(body, 18, 4), Font::Small, th::text);
    Rect head = cutTop(body, 18);
    gfx.text(L"degree", cutLeft(head, 60), Font::Tiny, th::faint);
    gfx.text(L"cents", cutLeft(head, 70), Font::Tiny, th::faint, HA::R);
    gfx.text(L"note (from tonic " + std::wstring(kNoteNames[cur.tonic]) + L"4)", head, Font::Tiny, th::faint, HA::R);
    for (int d : inScale) {
      if (body.h < 16) break;
      Rect row = cutTop(body, 16);
      const bool on = held[size_t(d)];
      gfx.text(std::to_wstring(d), cutLeft(row, 60), Font::MonoSmall, on ? th::text : th::dim);
      gfx.text(fmt(L"%.1f", ito::degreeCents(cur.tuningId, d)), cutLeft(row, 70), Font::MonoSmall, on ? th::text : th::dim, HA::R);
      gfx.text(W(ito::noteName(cur, tonicNote + d)), row, Font::MonoSmall, on ? th::text : th::dim, HA::R);
    }
    if (body.h > 34) {
      cutTop(body, 6);
      gfx.text(L"Plain MIDI notes play these pitches. A note that brings its own", cutTop(body, 14), Font::Tiny, th::faint);
      gfx.text(L"MIDI 2.0 pitch (the Launchpad over USB) keeps it.", cutTop(body, 14), Font::Tiny, th::faint);
    }
  }

  if (next != cur) inst.setIntonation(next);
}

// ------------------------------------------------------------------ MIDI-CI
void FrontPanel::drawCi(Rect r) {
  Rect view = r.inset(14, 12);
  const float colW = (view.w - 24) / 3.f;
  Rect c1 = cutLeft(view, colW, 12), c2 = cutLeft(view, colW, 12), c3 = view;
  for (const Rect& c : {c1, c2, c3}) {
    gfx.fillRound(c, 6, th::panel);
    gfx.strokeRound(c, 6, th::border);
  }

  // ---- Alembic as a responder
  {
    Rect body = c1.inset(14, 8);
    ci::Responder& rsp = inst.ci();
    section(body, L"ALEMBIC (RESPONDER)");
    auto kv = [&](const std::wstring& k, const std::wstring& v) {
      Rect row = cutTop(body, 20);
      gfx.text(k, row, Font::Small, th::dim);
      gfx.text(v, row, Font::Mono, th::text, HA::R);
    };
    wchar_t muid[32];
    std::swprintf(muid, 32, L"0x%07X", rsp.muid());
    kv(L"MUID", muid);
    kv(L"Device", L"7D 00 00 · family 0002 · model 0001");
    kv(L"Peers seen", std::to_wstring(rsp.peerCount()));
    kv(L"Messages received", std::to_wstring(rsp.received()));
    kv(L"Rejected (NAK)", std::to_wstring(rsp.rejected()));
    kv(L"Subscribers: parameters", std::to_wstring(rsp.subscriberCount("X-ParamValues")));
    kv(L"Subscribers: patch", std::to_wstring(rsp.subscriberCount("X-Patch")));
    kv(L"Subscribers: program list", std::to_wstring(rsp.subscriberCount("ProgramList")));
    section(body, L"PROFILES");
    static const wchar_t* names[] = {L"MPE (lower zone)", L"Hardware macro knobs", L"Follow MIDI clock"};
    for (int i = 0; i < 3; ++i) {
      Rect row = cutTop(body, 26, 4);
      const bool on = inst.profileOn(size_t(i));
      if (ui.chip(id("ciprof", uint64_t(i)), cutLeft(row, 200, 8), names[i], on, th::ci))
        inst.setProfileFromUi(size_t(i), !on);
      gfx.text(on ? L"enabled" : L"disabled", row, Font::Small, on ? th::ok : th::faint, HA::R);
    }
    section(body, L"PROPERTY EXCHANGE");
    for (const wchar_t* res : {L"ResourceList", L"DeviceInfo", L"ChannelList", L"ProgramList", L"ChCtrlList",
                               L"X-ModuleCatalog", L"X-Patch", L"X-ParamValues"})
      gfx.text(res, cutTop(body, 17), Font::MonoSmall, th::dim);
  }

  // ---- devices Alembic found (initiator)
  {
    RemoteDevices& devs = inst.devices();
    Rect body = c2.inset(14, 8);
    Rect h = body;
    section(body, L"DEVICES (INITIATOR)");
    if (ui.button(id("cifind"), Rect{h.r() - 110, h.y + 6, 110, 22}, L"Find devices")) host.findDevices();
    if (devs.views().empty()) {
      gfx.text(L"None yet. Devices that answer Discovery show up here.", cutTop(body, 20), Font::Small, th::faint);
    }
    const RemoteView* sel = nullptr;
    if (!devs.view(ciDevice_) && !devs.views().empty()) ciDevice_ = devs.views().front().muid;
    for (const auto& v : devs.views()) {
      Rect row = cutTop(body, 26, 4);
      const uint64_t wid = id("cidev", v.muid);
      const bool on = v.muid == ciDevice_;
      if (on) sel = &v;
      if (ui.chip(wid, cutLeft(row, row.w - 90, 8), W(v.name) + L" · " + host.sourceName(v.source), on, th::ci))
        ciDevice_ = v.muid;
      wchar_t muid[16];
      std::swprintf(muid, 16, L"%07X", v.muid);
      gfx.text(muid, row, Font::MonoSmall, th::faint, HA::R);
    }
    if (sel) {
      if (!sel->status.empty()) gfx.text(W(sel->status), cutTop(body, 18), Font::Small, th::warn);
      section(body, L"RESOURCES");
      for (const auto& res : sel->resources) {
        Rect row = cutTop(body, 24, 3);
        const uint64_t wid = id("cires", hs(res.name) ^ sel->muid);
        const bool on = res.name == ciResource_;
        if (ui.chip(wid, cutLeft(row, row.w - 120, 8), W(res.name), on, th::ci)) ciResource_ = res.name;
        std::wstring caps = res.canSet ? L"get · set" : L"get";
        if (res.canSubscribe) caps += L" · subscribe";
        gfx.text(caps, row, Font::Tiny, th::faint, HA::R);
      }
      const RemoteResource* rr = sel->resource(ciResource_);
      if (rr) {
        Rect actions = cutTop(body, 28, 6);
        if (ui.button(id("ciget", hs(rr->name)), cutLeft(actions, 90, 8), L"Get")) devs.refresh(sel->muid, rr->name);
        auto it = sel->lastBody.find(rr->name);
        const std::string bodyText = it == sel->lastBody.end() ? std::string() : it->second;
        std::string err;
        const Json value = Json::parse(bodyText, &err);
        if (rr->canSet && value.isObject() && rr->schema["properties"].isObject()) {
          section(body, L"EDIT");
          for (const auto& kv : rr->schema["properties"].members())
            memberRow(body, *sel, rr->name, kv.first, kv.second, value[kv.first], 120);
        }
        section(body, L"LAST BODY");
        if (bodyText.empty()) gfx.text(L"(not read yet: press Get)", cutTop(body, 18), Font::Small, th::faint);
        // Wrap the JSON text in short lines.
        const size_t perLine = size_t(std::max(20.f, body.w / 6.4f));
        for (size_t at = 0; at < bodyText.size() && body.h > 16; at += perLine)
          gfx.text(W(bodyText.substr(at, perLine)), cutTop(body, 15), Font::MonoSmall, th::dim);
      }
    }
  }

  // ---- traffic
  {
    Rect body = c3.inset(14, 8);
    section(body, L"TRAFFIC");
    const auto log = inst.ciLog();
    if (log.empty()) gfx.text(L"Nothing yet.", cutTop(body, 18), Font::Small, th::faint);
    gfx.pushClip(body);
    const size_t first = log.size() > 80 ? log.size() - 80 : 0;
    for (size_t i = log.size(); i-- > first && body.h > 16;) {
      const auto& e = log[i];
      Rect row = cutTop(body, 18);
      gfx.text(e.outgoing ? L"\x2192" : L"\x2190", Rect{row.x, row.y, 14, row.h}, Font::Small, e.outgoing ? th::copper : th::ci);
      wchar_t pre[32];
      std::swprintf(pre, 32, L"%02X  %07X", e.subId2, e.peerMuid);
      gfx.text(pre, Rect{row.x + 16, row.y, 92, row.h}, Font::MonoSmall, th::faint);
      gfx.text(W(e.text), Rect{row.x + 110, row.y, row.w - 110, row.h}, Font::Small, th::dim);
    }
    gfx.popClip();
  }
}

}  // namespace alembic::win
