#include "win/front_panel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>

#include "host/instrument.h"
#include "core/intonation.h"
#include "host/remote_devices.h"
#include "win/monitor_view.h"
#include "win/win_common.h"

namespace alembic::win {

using namespace ui;

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kA0 = kPi * 0.75f, kA1 = kPi * 2.25f;  // knob sweep
constexpr float kPlayCardHead = 38.f, kPlayCardPad = 10.f, kPlayCardGap = 8.f;
constexpr float kPlayKnobW = 66.f, kPlayKnobH = 83.f;
constexpr float kPlayChoiceW = 140.f, kPlayChoiceH = 24.f, kPlayChoiceGap = 5.f;
constexpr float kPlayPlotH = 42.f;
constexpr float kEnvelopePlayPlotH = 110.f, kEnvelopeFocusPlotH = 124.f;
constexpr float kEnvelopeKnobW = 50.f, kEnvelopeKnobH = 50.f;
constexpr float kEnvelopeKnobRadius = 13.f, kEnvelopeKnobY = 19.f;

constexpr const wchar_t* kPageNames[] = {L"Play",    L"Presets", L"Intonation", L"Launchpad",
                                       L"MIDI-CI", L"Monitor", L"Patch",      L"Clip Player"};
constexpr const wchar_t* kPageHints[] = {L"Performance controls (F2)",
                                       L"Browse presets and edit MIDI routing (F11)",
                                       L"Tuning, scales and pitch intervals (F6)",
                                       L"Scale and pad settings over MIDI-CI (F7)",
                                       L"MIDI-CI responder, devices and traffic (F8)",
                                       L"Incoming MIDI 1.0 / 2.0 packets, voices and output (F3)",
                                       L"Edit modules and connections on the canvas (F9)",
                                       L"Open, play and record MIDI files (F10)"};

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

bool isEnvelope(const ModuleDef& d) { return d.category == "Envelopes"; }

uint64_t paramKnobId(const PatchModule& m, const ParamSpec& spec, bool play) {
  const std::string key = m.id + "/" + spec.key;
  return play ? id("play-knob", hs(key)) : id(key, 7);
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

struct FocusedControlsLayout {
  int knobCols, choiceCols;
  float knobRowH, knobsH, choicesH, plotH;

  float plotSpace() const { return plotH > 0 ? plotH + kFocusGap : 0.f; }
  float contentHeight() const { return plotSpace() + knobsH + choicesH; }
};

FocusedControlsLayout focusedLayout(const ModuleDef& d, float width) {
  const float available = std::max(0.f, width - 2 * kFocusInsetX - kFocusRail);
  const bool envelope = isEnvelope(d);
  const float knobW = envelope ? kEnvelopeKnobW : kFocusKnobW;
  const float knobRowH = envelope ? kEnvelopeKnobH : kFocusKnobH;
  int knobs = 0, choices = hasSourceChoice(d) ? 1 : 0;
  for (const auto& s : d.params) (knobParam(s) ? knobs : choices) += 1;
  const int knobCols = std::clamp(int(available / knobW), 1, std::clamp(knobs, 1, 5));
  const int choiceCols = std::clamp(int((available + kFocusGap) / (kFocusChoiceW + kFocusGap)), 1,
                                    std::clamp(choices, 1, 3));
  const int choiceRows = (choices + choiceCols - 1) / choiceCols;
  const float knobsH = float((knobs + knobCols - 1) / knobCols) * knobRowH + (knobs && choices ? kFocusGap : 0.f);
  const float choicesH = float(choiceRows) * (kFocusChoiceH + kFocusGap);
  return {knobCols, choiceCols, knobRowH, knobsH, choicesH, envelope ? kEnvelopeFocusPlotH : 0.f};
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
  return d.category == "Modulation" || d.category == "Sequencing";
}

bool isEffect(const ModuleDef& d) {
  return d.category == "Effects" || d.category == "Dynamics" || d.type == "io.out" ||
         d.type == "io.final" || d.type == "io.analyzer";
}

bool isExpressionSource(const std::string& key) {
  return key.rfind("note:", 0) == 0 || key.rfind("ctl:", 0) == 0;
}

Color sourceColor(const std::string& key) {
  if (key == "note:press") return th::mod;
  if (key == "note:vel") return th::ok;
  if (key == "ctl:mod") return th::glass;
  constexpr Color colors[] = {th::mod, th::glass, th::ok, th::copper, th::ci, th::warn};
  return colors[hs(key) % std::size(colors)];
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
  if (isEnvelope(d)) {
    if (spec.unit == "s")
      return value < 1.f ? fmt(L"%.4g ms", double(value) * 1000.0) : fmt(L"%.4g s", value);
    if (spec.unit == "ms") return fmt(L"%.4g ms", value);
  }
  return W(spec.format(value));
}

// ------------------------------------------------------------------ pages
bool FrontPanel::setPageFromName(const std::wstring& name) {
  if (_wcsicmp(name.c_str(), L"clip") == 0) setPage(Clip);
  else if (_wcsicmp(name.c_str(), L"ci") == 0) setPage(Ci);
  else if (_wcsicmp(name.c_str(), L"expression") == 0 || _wcsicmp(name.c_str(), L"mod") == 0 ||
           _wcsicmp(name.c_str(), L"modulation") == 0 || _wcsicmp(name.c_str(), L"fx") == 0 ||
           _wcsicmp(name.c_str(), L"effects") == 0) setPage(Play);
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
    case VK_F2: case VK_F4: case VK_F5: setPage(Play); break;
    case VK_F3: setPage(Monitor); break;
    case VK_F6: setPage(Intonation); break;
    case VK_F7: setPage(Launchpad); break;
    case VK_F8: setPage(Ci); break;
    case VK_F9: setPage(PatchPage); break;
    case VK_F10: setPage(Clip); break;
    case VK_F11: setPage(Presets); break;
    default: return false;
  }
  return true;
}

FrontPanel::FrontPanel(Ui& u, Instrument& i, FrontHost h) : ui(u), gfx(u.g()), inst(i), host(std::move(h)) {
  MonitorView::Hooks hooks;
  hooks.sourceName = host.sourceName;
  hooks.say = host.say;
  hooks.logsDir = host.logsDir;
  monitor_ = std::make_unique<MonitorView>(ui, inst, std::move(hooks));
}

FrontPanel::~FrontPanel() = default;

Engine& FrontPanel::engine() { return inst.engine(); }
const Patch& FrontPanel::patch() const { return inst.engine().patch(); }

void FrontPanel::setPage(int p) {
  if (p < 0 || p >= PageCount || page_ == p) return;
  ui.dismissPopup();
  if (page_ == Play || p == Play) escape();
  if (p == Presets) {
    presetPreview_ = -1;
    presetsDetailScroll_ = 0.f;
  }
  page_ = p;
}

void FrontPanel::armAssignment(const std::string& key) {
  if (page_ != PatchPage) setPage(Play);
  playEditSource_ = {};
  armed_ = key;
  playRevealSource_ = key;
}

void FrontPanel::showRoutes(const std::string& key) {
  setPage(Play);
  playSourceDetails_ = playRevealSource_ = key;
}

bool FrontPanel::escape() {
  const bool active = !armed_.empty() || !playEditSource_.module.empty();
  armed_.clear();
  playEditSource_ = playDragSource_ = playDragTarget_ = {};
  assignRoute_ = -1;
  return active;
}

void FrontPanel::beginFrame() {
  monitor_->update();  // drains the MIDI monitor's tap even when the page is hidden
  const uint64_t revision = inst.patchLoadRevision();
  if (revision != patchRevision_) {
    patchRevision_ = revision;
    ui.dismissPopup();  // Part and destination choices belong to the previous patch.
    if (presetPreview_ < 0) presetsDetailScroll_ = 0.f;
    mixerScroll_ = 0.f;
    mixerMeters_.clear();
    selectPlayPart({});
    playRevealSource_.clear();
    playRevealModule_.clear();
    history_.clear();
    envelopePreviews_.clear();
  }
  for (auto it = envelopePreviews_.begin(); it != envelopePreviews_.end();) {
    // A graph that has scrolled away should reopen at the current values.
    it = ui.time - it->second.lastDrawn > 0.25 ? envelopePreviews_.erase(it) : std::next(it);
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
  if (page_ == PatchPage && !armed_.empty()) {
    Rect a = cutRight(row, std::min(460.f, row.w));
    gfx.fillRound(a, 4, alpha(th::mod, 0.18f));
    gfx.strokeRound(a, 4, th::mod);
    a = a.inset(4, 3);
    const Rect done = cutRight(a, 54, 8);
    gfx.text(L"Assigning " + sourceLabel(armed_) + L"  ·  Click a knob or drag for depth", a.inset(6, 0), Font::Small,
             th::text);
    if (ui.button(id("disarm"), done, L"Done", true)) escape();
  }
}

void FrontPanel::drawPage(Rect r) {
  gfx.fill(r, th::bg);
  switch (page_) {
    case Play: drawPlay(r); break;
    case Presets: drawPresets(r); break;
    case Intonation: drawIntonation(r); break;
    case Launchpad: drawLaunchpad(r); break;
    case Ci: drawCi(r); break;
    case Monitor: monitor_->draw(r); break;
    default: break;
  }
}

void FrontPanel::drawPlay(Rect r) {
  r = r.inset(14, 10);
  Rect bar = cutTop(r, 38, 10);
  ui.panelBox(bar);
  bar = bar.inset(10, 5);
  const Rect assignment = cutRight(bar, std::clamp(bar.w * 0.37f, 270.f, 520.f), 12);

  const std::vector<std::string> parts = patch().noteIns();
  if ((!parts.empty() && std::find(parts.begin(), parts.end(), playPart_) == parts.end()) ||
      (parts.empty() && !playPart_.empty()))
    selectPlayPart({});
  if (parts.size() > 1) {
    gfx.text(L"Part", cutLeft(bar, 32, 5), Font::Label, th::dim);
    for (size_t i = 0; i < parts.size(); ++i) {
      const std::string& part = parts[i];
      const uint64_t button = id("play-part", hs(part));
      const bool selected = playPart_ == part;
      if (ui.button(button, cutLeft(bar, 28, 4), std::to_wstring(i + 1), selected) && !selected) selectPlayPart(part);
      if (ui.isHot(button)) ui.tooltip(playPartLabel(part));
    }
    cutLeft(bar, 7);
  }
  const std::string scope = parts.size() == 1 ? parts.front() : playPart_;
  gfx.text(playPartLabel(scope), bar, Font::Label, th::text);
  drawPlayAssignment(assignment);

  const auto channels = patch().mixerChannels();
  const float mixerW = std::min(20.f + 84.f * float(channels.size() + 1), r.w * 0.50f);
  const Rect mixer = cutRight(r, mixerW, 12);
  const float sourceW = std::clamp(r.w * 0.185f, 132.f, 238.f);
  const float fxW = std::clamp(r.w * 0.276f, 160.f, 400.f);
  Rect sources = cutLeft(r, sourceW, 12);
  Rect fx = cutRight(r, fxW, 12);
  Rect sound = r;
  auto startColumn = [this](Rect column, const wchar_t* title, Color accent) {
    ui.panelBox(column, title, accent);
    cutTop(column, 30);
    return column;
  };
  drawPlaySources(startColumn(sources, L"SOURCES", th::mod));
  drawPlayCards(startColumn(sound, L"SOUND", th::copper), false, playSoundScroll_);
  drawPlayCards(startColumn(fx, L"FX", th::glass), true, playFxScroll_);
  drawMixer(mixer, channels);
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

float FrontPanel::sourceValue(const std::string& key, const std::string& part) const {
  if (key.rfind("macro:", 0) == 0) return inst.engine().macro(std::atoi(key.c_str() + 6));
  const auto read = [&](const PatchModule& m, const std::string& port) {
    const ModuleDef* d = findModule(m.type);
    const int out = d ? d->outputIndex(port) : -1;
    return out < 0 ? std::numeric_limits<float>::quiet_NaN() : inst.engine().outputMean(m.id, out);
  };
  const Patch& p = patch();
  if (isExpressionSource(key)) {
    const char* type = key.rfind("note:", 0) == 0 ? "io.note" : "io.controls";
    const std::string port = key.substr(key.find(':') + 1);
    for (const auto& m : p.modules)
      if (m.type == type && p.partOf(m) == part) {
        const float v = read(m, port);
        if (std::isfinite(v)) return v;
      }
  } else if (const size_t slash = key.find('/', 4); slash != std::string::npos) {
    if (const auto* m = p.find(key.substr(4, slash - 4))) return read(*m, key.substr(slash + 1));
  }
  return std::numeric_limits<float>::quiet_NaN();
}

int FrontPanel::addRoute(const std::string& key, const std::string& module, const std::string& param, float depth,
                         const std::string* sourcePart) {
  Patch& p = engine().edit();
  const PatchModule* dst = p.find(module);
  if (!dst) return -1;
  const ModuleDef* dd = findModule(dst->type);
  const int pi = dd ? dd->paramIndex(param) : -1;
  if (pi < 0 || !dd->params[size_t(pi)].modulatable) return -1;  // sanitize() would drop it
  const bool global = p.rateOf(*dst) == Rate::Global;
  const std::string part = sourcePart ? *sourcePart : p.partOf(*dst);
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
  const uint64_t wid = paramKnobId(m, spec, false);
  const bool envelope = isEnvelope(d);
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

  const Color color = envelope ? th::category(d.category) : th::glass;
  const auto drag = envelope ? KnobDrag::Envelope : KnobDrag::Standard;
  if (ui.knob(wid, cx, cy, rad, norm, spec.toNorm(spec.def), color, false, true, drag))
    inst.setParam(mid, spec.key, spec.fromNorm(norm));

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
    if (envelope) tip += L"  ·  Shift-drag for fine";
    if (routes) tip += L"  ·  " + std::to_wstring(routes) + (routes == 1 ? L" route" : L" routes");
    if (spec.modulatable) tip += L"  ·  right-click to modulate";
    ui.tooltip(tip);
    if (ui.in.rpressed && spec.modulatable) knobMenu(m, d, index, Rect{cx - rad, cy + rad, 2 * rad, 2});
  }
}

void FrontPanel::drawFocusedKnobCell(const PatchModule& m, const ModuleDef& d, int index, Rect cell) {
  const ParamSpec& spec = d.params[size_t(index)];
  const bool envelope = isEnvelope(d);
  const bool level = (d.type == "io.out" || d.type == "io.final") && spec.unit == "dB";
  float value;
  if (level) {
    value = drawMixerLevel(m, d, index, {cell.cx() - 21.f, cell.y + 10.f, 42.f, 31.f}, th::glass);
  } else {
    paramKnob(m, d, index, cell.cx(), cell.y + (envelope ? kEnvelopeKnobY : 25.f),
              envelope ? kEnvelopeKnobRadius : 20.f);
    value = engine().param(m.id, spec.key);
  }
  if (envelope) {
    drawEnvelopeKnobLabel(d, spec, cell, paramKnobId(m, spec, false), value);
  } else {
    gfx.text(W(spec.name), Rect{cell.x, cell.y + 52, cell.w, 13}, Font::Small, th::text, HA::C);
    gfx.text(paramText(d, spec, value), Rect{cell.x, cell.y + 65, cell.w, 12}, Font::MonoSmall, th::dim, HA::C);
  }
}

void FrontPanel::drawEnvelopeKnobLabel(const ModuleDef& d, const ParamSpec& spec, Rect cell, uint64_t wid, float value) {
  const bool showValue = ui.isActive(wid) || ui.isHot(wid);
  const std::wstring label = showValue ? paramText(d, spec, value) :
      spec.key == "velAmt" ? L"Vel Amt" : spec.key == "thresh" ? L"Threshold" : W(spec.name);
  gfx.text(label, Rect{cell.x, cell.y + 36.f, cell.w, 12.f}, showValue ? Font::MonoSmall : Font::Small,
           showValue ? th::text : th::dim, HA::C);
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
    host.say(L"Added " + W(lfo.id) + L" to " + W(mid) + L" " + W(key) + L". Adjust it in Play.", 4);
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
namespace {

struct PlayCardLayout {
  int knobCols, choiceCols;
  float knobRowH, knobsH, choicesH, plotH;

  float plotSpace() const { return plotH > 0 ? plotH + 6.f : 0.f; }
};

PlayCardLayout playCardLayout(const ModuleDef& d, float width) {
  const float available = width - 2 * kPlayCardPad;
  const bool envelope = isEnvelope(d);
  const float knobW = envelope ? kEnvelopeKnobW : kPlayKnobW;
  const float knobRowH = envelope ? kEnvelopeKnobH + 16.f : kPlayKnobH;  // Play also fits route chips.
  const int knobs = int(std::count_if(d.params.begin(), d.params.end(), knobParam));
  const int choices = int(d.params.size()) - knobs;
  const int knobCols = std::clamp(int(available / knobW), 1, std::max(knobs, 1));
  const int choiceCols = std::clamp(int((available + kPlayChoiceGap) / (kPlayChoiceW + kPlayChoiceGap)), 1,
                                    std::max(choices, 1));
  const int knobRows = (knobs + knobCols - 1) / knobCols;
  const int choiceRows = (choices + choiceCols - 1) / choiceCols;
  const float plotH = envelope ? kEnvelopePlayPlotH : isModulator(d) ? kPlayPlotH : 0.f;
  return {knobCols, choiceCols, knobRowH, float(knobRows) * knobRowH,
          float(choiceRows) * (kPlayChoiceH + kPlayChoiceGap), plotH};
}

int playKnobRow(const ModuleDef& d, std::string_view key, int columns) {
  int knob = 0;
  for (const auto& spec : d.params) {
    if (!knobParam(spec)) continue;
    if (spec.key == key) return knob / columns;
    ++knob;
  }
  return -1;
}

}  // namespace

float FrontPanel::playCardHeight(const PatchModule& m, const ModuleDef& d, float width) {
  const auto layout = playCardLayout(d, width);
  return kPlayCardHead + kPlayCardPad + layout.knobsH + layout.choicesH + layout.plotSpace() +
         (d.params.empty() ? 20.f : 0.f) + playRouteDetailsHeight(m);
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

void FrontPanel::drawEnvelopeShape(const PatchModule& m, const ModuleDef& d, Rect r, bool play) {
  const Color color = th::category(d.category);
  const std::array<int, 4> params{d.paramIndex("a"), d.paramIndex("d"), d.paramIndex("s"), d.paramIndex("r")};
  if (params[0] < 0 || params[1] < 0) {
    drawScope(m.id, r, color);
    return;
  }
  const Rect in = r.inset(12.f, 12.f);
  if (in.w <= 0.f || in.h <= 0.f) return;

  const bool release = params[3] >= 0;
  const int stages = release ? 4 : 2;
  std::array<float, 4> target{};
  int highlighted = -1;
  for (int i = 0; i < stages; ++i) {
    if (params[i] < 0) continue;
    const auto& spec = d.params[size_t(params[i])];
    target[i] = spec.toNorm(engine().param(m.id, spec.key));
    const uint64_t knob = paramKnobId(m, spec, play);
    if (ui.isActive(knob) || (!ui.anyActive() && ui.isHot(knob))) highlighted = i;
  }
  // Ease the display in knob units so time parameters glide on their log range.
  // The knob itself continues to send the selected value immediately.
  auto& preview = envelopePreviews_.try_emplace(m.id, EnvelopePreview{target, ui.time}).first->second;
  const float follow = float(-std::expm1(-std::max(0.0, ui.time - preview.lastDrawn) / 0.022));
  preview.lastDrawn = ui.time;
  for (size_t i = 0; i < target.size(); ++i) {
    float& shown = preview.stages[i];
    shown += (target[i] - shown) * follow;
    if (std::fabs(target[i] - shown) < 0.0001f) shown = target[i];
  }

  const auto timeWidth = [&](size_t i) {
    if (params[i] < 0) return 0.f;
    const float seconds = d.params[size_t(params[i])].fromNorm(preview.stages[i]);
    return 0.35f + std::log1p(seconds / 0.005f);
  };
  const float sustain = params[2] >= 0 ? preview.stages[2] : 0.f;
  const std::array<float, 4> widths{timeWidth(0), timeWidth(1), release ? 1.7f : 0.f, timeWidth(3)};
  const std::array<float, 4> levels{1.f, sustain, sustain, 0.f};
  // Compress stage lengths to fit while leaving room for the tail to move.
  const float length = widths[0] + widths[1] + widths[2] + widths[3];
  const float scale = in.w / std::hypot(length, release ? 8.f : 5.f);
  auto y = [&](float level) { return in.b() - in.h * level; };
  std::array<float, 5> x{in.x};
  for (int i = 0; i < stages; ++i) x[i + 1] = x[i] + widths[i] * scale;

  gfx.fillRound(r, 4, th::inset);
  gfx.strokeRound(r, 4, th::border);
  for (int line = 0; line <= 4; ++line) {
    const float at = y(float(line) / 4.f);
    gfx.line(in.x, at, in.r(), at, alpha(th::borderHi, line == 0 ? 0.7f : 0.34f));
  }
  if (release) {
    gfx.fill({x[2], in.y, x[3] - x[2], in.h}, alpha(color, highlighted == 2 ? 0.12f : 0.045f));
    gfx.line(x[3], in.y, x[3], in.b(), alpha(color, 0.28f), 1.f, gfx.dashed());
  }

  // The one-pole attacks approach 1.3 (ADSR) or 1.1 (Looping AD) before reaching the peak.
  // Show the one-pole tails over a representative settling interval.
  const bool linear = d.type == "env.adsr";
  const std::array<float, 4> bends{linear ? 0.f : release ? 1.466f : 2.398f,
                                   linear ? 0.f : release ? 4.f : 6.215f, 0.f, linear ? 0.f : 4.f};
  constexpr int kCurveSteps = 24;
  std::array<D2D1_POINT_2F, 1 + 4 * kCurveSteps> points{{{x[0], y(0.f)}}};
  std::array<size_t, 5> joints{};
  size_t count = 1;
  float startLevel = 0.f;
  for (int i = 0; i < stages; ++i) {
    const float bend = bends[i];
    const int steps = bend > 0.f ? kCurveSteps : 1;
    const float range = -std::expm1(-bend);
    for (int step = 1; step <= steps; ++step) {
      const float t = float(step) / float(steps);
      const float progress = bend > 0.f ? -std::expm1(-bend * t) / range : t;
      points[count++] = {x[i] + (x[i + 1] - x[i]) * t, y(startLevel + (levels[i] - startLevel) * progress)};
    }
    joints[i + 1] = count - 1;
    startLevel = levels[i];
  }
  gfx.fillPolygon(points.data(), count, alpha(color, 0.14f));
  gfx.polyline(points.data(), count, color, 2.f);
  if (highlighted >= 0) {
    const size_t first = joints[highlighted], last = joints[highlighted + 1];
    gfx.polyline(points.data() + first, last - first + 1, mix(color, th::text, 0.55f), 3.f);
  }
  for (int i = 1; i <= stages; ++i) {
    const auto& joint = points[joints[i]];
    const bool hot = i - 1 == highlighted;
    gfx.fillCircle(joint.x, joint.y, hot ? 3.6f : 2.6f, hot ? th::text : color);
  }

  const float live = engine().outputMean(m.id, 0);
  if (std::isfinite(live) && live > 0.002f) {
    const float at = y(std::clamp(live, 0.f, 1.f));
    gfx.line(in.x, at, in.r(), at, alpha(th::text, 0.24f), 1.f);
    gfx.fillCircle(in.r(), at, 2.5f, th::text);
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

void FrontPanel::drawPlayCard(const PatchModule& m, const ModuleDef& d, Rect r) {
  const Color cat = th::category(d.category);
  const bool envelope = isEnvelope(d);
  gfx.fillRound(r, 5, th::panelHi);
  gfx.strokeRound(r, 5, th::border);
  const auto layout = playCardLayout(d, r.w);
  const float routeH = playRouteDetailsHeight(m);
  Rect head = cutTop(r, kPlayCardHead);
  gfx.fill(Rect{head.x + 1, head.y + 9, 3, 12}, cat);
  const uint64_t tid = id("cardtitle", hs(m.id));
  const bool hov = ui.hit(tid, head);
  if (!d.outputs.empty()) {
    const float meterW = 10.f + 9.f * float(std::min<size_t>(d.outputs.size(), 6));
    drawOutputs(m, d, cutRight(head, meterW, 4).inset(4, 10));
  }
  cutLeft(head, kPlayCardPad);
  cutTop(head, 3);
  gfx.text(W(d.name), cutTop(head, 17), Font::Bold, th::text);
  const std::wstring scope = playTargetScope(m);
  gfx.text(scope.empty() ? W(m.id) : scope + L"  ·  " + W(m.id), cutTop(head, 15), Font::Tiny, th::dim);
  if (hov) {
    ui.tooltip(W(d.help.empty() ? d.wraps : d.help) + L"  ·  Double-click to show in Patch");
    if (ui.in.dbl) {
      host.select(m.id);
      setPage(PatchPage);
    }
  }

  Rect body = r.inset(kPlayCardPad, 0);
  Rect plot;
  if (layout.plotH > 0) {
    plot = cutTop(body, layout.plotH, layout.plotSpace() - layout.plotH);
    if (!envelope) drawScope(m.id, plot, cat);
  }
  const PortRef detailTarget = playDetails_;
  const int detailRow = routeH > 0 ? playKnobRow(d, detailTarget.port, layout.knobCols) : -1;
  const Rect knobs = cutTop(body, layout.knobsH + (detailRow >= 0 ? routeH : 0.f));
  const Rect choices = cutTop(body, layout.choicesH);
  const float knobW = std::min(88.f, knobs.w / float(layout.knobCols));
  const float knobX = envelope ? knobs.cx() - knobW * float(layout.knobCols) * 0.5f : knobs.x;
  const float choiceW = (choices.w - kPlayChoiceGap * float(layout.choiceCols - 1)) / float(layout.choiceCols);
  int knob = 0, choice = 0;
  for (size_t i = 0; i < d.params.size(); ++i) {
    if (knobParam(d.params[i])) {
      const int row = knob / layout.knobCols;
      const Rect cell{knobX + float(knob % layout.knobCols) * knobW,
                      knobs.y + float(row) * layout.knobRowH + (detailRow >= 0 && row > detailRow ? routeH : 0.f),
                      knobW, layout.knobRowH};
      drawPlayKnobCell(m, d, int(i), cell);
      ++knob;
    } else {
      const Rect cell{choices.x + float(choice % layout.choiceCols) * (choiceW + kPlayChoiceGap),
                      choices.y + float(choice / layout.choiceCols) * (kPlayChoiceH + kPlayChoiceGap),
                      choiceW, kPlayChoiceH};
      paramChoice(m, d, int(i), cell);
      ++choice;
    }
  }
  if (envelope) drawEnvelopeShape(m, d, plot, true);
  if (d.params.empty()) gfx.text(L"No parameters", cutTop(body, 20), Font::Small, th::faint);
  if (routeH > 0 && playDetails_ == detailTarget) {
    const Rect details = detailRow >= 0
        ? Rect{knobs.x, knobs.y + float(detailRow + 1) * layout.knobRowH, knobs.w, routeH}
        : cutTop(body, routeH);
    drawPlayRouteDetails(m, d, details);
  }
}

float FrontPanel::focusedControlsHeight(const ModuleDef& d, float width) const {
  if (d.params.empty()) return 0.f;
  return 2 * kFocusInsetY + (isEnvelope(d) ? 0.f : kFocusHeader) + focusedLayout(d, width).contentHeight();
}

void FrontPanel::drawFocusedControls(const PatchModule& m, const ModuleDef& d, Rect view, Rect clip, float& scroll) {
  if (d.params.empty() || clip.w <= 0 || clip.h <= 0) return;
  const bool envelope = isEnvelope(d);
  Rect body = view.inset(kFocusInsetX, kFocusInsetY);
  body.w -= kFocusRail;
  const Rect header = cutTop(body, envelope ? 0.f : kFocusHeader);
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
  if (!envelope) gfx.text(L"PARAMETERS", header, Font::Header, th::dim);
  const float left = std::max(body.x, clip.x), top = std::max(body.y, clip.y);
  const Rect contentClip{left, top, std::min(body.r(), clip.r()) - left, std::min(body.b(), clip.b()) - top};
  if (contentClip.w > 0 && contentClip.h > 0) {
    gfx.pushClip(contentClip);
    ui.setHitClip(contentClip);
    const float y = body.y - scroll + layout.plotSpace();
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
                        y + layout.knobRowH * float(knob / layout.knobCols), knobW, layout.knobRowH};
        drawFocusedKnobCell(m, d, int(i), cell);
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
      drawEnvelopeShape(m, d, Rect{body.x, body.y - scroll, body.w, layout.plotH}, false);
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

void FrontPanel::drawPlayCards(Rect r, bool effects, float& scroll) {
  const Rect view = r.inset(8, 6);
  if (view.w <= 6 || view.h <= 0) return;
  struct Card {
    std::string module;
    const ModuleDef* def;
    Rect bounds;
  };
  const int columns = effects ? 1 : std::clamp(int(view.w / 282.f), 1, 3);
  const float width = (view.w - 6 - kPlayCardGap * float(columns - 1)) / float(columns);
  std::vector<Card> cards;
  for (const auto& m : patch().modules) {
    const ModuleDef* d = findModule(m.type);
    if (d && isPlayModule(m, *d, effects)) cards.push_back({m.id, d, {0, 0, width, playCardHeight(m, *d, width)}});
  }
  if (cards.empty()) {
    gfx.text(effects ? L"No effects here" : L"No sound modules here", {view.x, view.y, view.w, 34},
             Font::Normal, th::dim, HA::C);
    scroll = 0;
    return;
  }
  // Keep audio effects above analysis modules.
  if (effects) std::stable_partition(cards.begin(), cards.end(), [](const Card& card) { return card.def->category != "I/O"; });

  std::array<float, 3> nextY{view.y, view.y, view.y};
  float contentBottom = view.y;
  for (Card& card : cards) {
    const auto slot = std::min_element(nextY.begin(), nextY.begin() + columns);
    card.bounds.x = view.x + float(slot - nextY.begin()) * (width + kPlayCardGap);
    card.bounds.y = *slot;
    contentBottom = std::max(contentBottom, card.bounds.b());
    *slot = card.bounds.b() + kPlayCardGap;
    if (card.module == playRevealModule_) {
      const auto layout = playCardLayout(*card.def, card.bounds.w);
      const int row = playDetails_.module == card.module ?
          playKnobRow(*card.def, playDetails_.port, layout.knobCols) : -1;
      const bool parameter = playDetails_.module == card.module;
      const float controlsY = card.bounds.y + kPlayCardHead + layout.plotSpace();
      const float focusTop = !parameter ? card.bounds.y :
          controlsY + (row < 0 ? layout.knobsH : float(row) * layout.knobRowH);
      const float focusBottom = row < 0 ? card.bounds.b() : focusTop + layout.knobRowH;
      if (focusTop - scroll < view.y || focusBottom - scroll > view.b())
        scroll = (parameter && row != 0 ? focusTop : card.bounds.y) - view.y;
      playRevealModule_.clear();
    }
  }
  const float contentH = contentBottom - r.y + 6;
  scroll = std::clamp(scroll, 0.f, std::max(0.f, contentH - r.h));
  gfx.pushClip(r);
  ui.setHitClip(r);
  for (const Card& card : cards) {
    Rect bounds = card.bounds;
    bounds.y -= scroll;
    if (bounds.b() <= r.y || bounds.y >= r.b()) continue;
    // Assign may add source modules while drawing a card. Keep a stable copy of the destination.
    if (const PatchModule* m = patch().find(card.module)) {
      const PatchModule copy = *m;
      drawPlayCard(copy, *card.def, bounds);
    }
  }
  ui.clearHitClip();
  gfx.popClip();
  scrollArea(ui, r, contentH, scroll);
}

// ------------------------------------------------------------------ Play routing
bool FrontPanel::isPlayModule(const PatchModule& m, const ModuleDef& d, bool effects) const {
  if (d.type == "io.out" || d.type == "io.final") return false;
  if ((effects != isEffect(d)) || (d.category == "I/O" && !effects && d.type != "io.voice")) return false;
  return patch().partOf(m) == playPart_;
}

void FrontPanel::selectPlayPart(const std::string& part) {
  const auto parts = patch().noteIns();
  playPart_ = !part.empty() || parts.empty() ? part : parts.front();
  playSourcesScroll_ = playSoundScroll_ = playFxScroll_ = 0;
  playRevealModule_.clear();
  playRevealSource_.clear();
  playSourceDetails_.clear();
  playDetails_ = {};
  escape();
}

std::wstring FrontPanel::playPartLabel(const std::string& part) const {
  const auto parts = patch().partLayout();
  for (size_t i = 0; i < parts.size() && parts[i].noteIn; ++i) {
    const auto& entry = parts[i];
    if (entry.noteIn->id != part) continue;
    std::wstring label = L"Part " + std::to_wstring(i + 1) + L" · " + W(part);
    if (entry.group) label += L" · Group " + std::to_wstring(entry.group);
    return label + (entry.channel ? L" · MIDI Ch " + std::to_wstring(entry.channel) : L" · All MIDI channels");
  }
  return L"All MIDI channels";
}

std::wstring FrontPanel::playTargetScope(const PatchModule& m, std::string_view parameter) const {
  if (m.type == "io.final") {
    // Final Output is shared, but its numbered controls affect the stereo feed on that input.
    if (parameter.empty() || parameter.back() < '1' || parameter.back() > '8') return L"Shared";
    std::wstring feeds;
    for (const auto& cable : patch().cables) {
      const std::string& input = cable.to.port;
      if (cable.to.module != m.id || input.size() != 2 || input.back() != parameter.back() ||
          (input.front() != 'l' && input.front() != 'r')) continue;
      const auto* source = patch().find(cable.from.module);
      if (!source || source->type == "io.final") continue;
      const std::wstring part = playTargetScope(*source);
      if (part.empty() || feeds.find(part) != std::wstring::npos) continue;
      if (!feeds.empty()) feeds += L" / ";
      feeds += part;
    }
    return feeds.empty() ? L"Shared" : feeds;
  }
  if (m.type == "io.macros") return L"Shared";
  const auto parts = patch().noteIns();
  if (parts.size() < 2) return L"";
  const auto part = std::find(parts.begin(), parts.end(), patch().partOf(m));
  return part != parts.end() ? L"Part " + std::to_wstring(part - parts.begin() + 1) : L"";
}

bool FrontPanel::playSourceMatches(const PortRef& from, const std::string& key) const {
  if (keyOf(from) != key) return false;
  if (!isExpressionSource(key)) return true;
  const PatchModule* source = patch().find(from.module);
  return source && patch().partOf(*source) == playPart_;
}

std::wstring FrontPanel::playSourceLabel(const PortRef& from) const {
  const std::string key = keyOf(from);
  const PatchModule* source = patch().find(from.module);
  const std::wstring scope = source ? playTargetScope(*source) : L"";
  std::wstring label = sourceLabel(key);
  if (source && source->type == "io.lastnote") label += L" (last note)";
  return scope.empty() ? label : label + L" · " + scope;
}

std::vector<FrontPanel::PlayLink> FrontPanel::playLinks(const PortRef& target) const {
  std::vector<PlayLink> links;
  const Patch& p = patch();
  for (const auto& mod : p.mods)
    if (mod.to == target) links.push_back({mod.from, mod.to, false, mod.depth, mod.depth * routeGain(p, mod)});
  const PortRef socket{target.module, paramPortKey(target.port)};
  for (const auto& cable : p.cables)
    if (cable.to == socket)
      links.push_back({cable.from, cable.to, true, 0.f, connectionGain(p, cable.from, cable.to)});
  return links;
}

std::vector<FrontPanel::PlayLink> FrontPanel::playDestinations(const std::string& key) const {
  std::vector<PlayLink> links;
  const Patch& p = patch();
  for (const auto& mod : p.mods)
    if (playSourceMatches(mod.from, key))
      links.push_back({mod.from, mod.to, false, mod.depth, mod.depth * routeGain(p, mod)});
  for (const auto& cable : p.cables)
    if (playSourceMatches(cable.from, key))
      links.push_back({cable.from, cable.to, true, 0.f, connectionGain(p, cable.from, cable.to)});
  return links;
}

void FrontPanel::removePlayLink(const PlayLink& link) {
  Patch& p = engine().edit();
  auto remove = [&](auto& links) {
    const auto entry = std::find_if(links.begin(), links.end(), [&](const auto& item) {
      return item.from == link.from && item.to == link.to;
    });
    if (entry == links.end()) return false;
    links.erase(entry);
    return true;
  };
  if (link.cable ? remove(p.cables) : remove(p.mods)) {
    if (!link.cable && link.to == playDetails_ && link.from == playEditSource_) escape();
    inst.commitEdit();
  }
}

void FrontPanel::addPlayLfo() {
  Patch& p = engine().edit();
  const ModuleDef* def = findModule("mod.lfo");
  if (!def || def->outputs.empty()) return;
  PatchModule lfo;
  lfo.id = p.uniqueId("lfo");
  lfo.type = def->type;
  lfo.part = playPart_;
  if (const auto* note = p.find(playPart_)) {
    lfo.x = note->x;
    lfo.y = note->y - 110;
  }
  const std::string key = "out:" + lfo.id + "/" + def->outputs.front().key;
  playRevealModule_ = lfo.id;
  p.modules.push_back(std::move(lfo));
  inst.commitEdit();
  armAssignment(key);
}

void FrontPanel::revealPlayTarget(const PortRef& target) {
  const PatchModule* module = patch().find(target.module);
  if (!module) return;
  const std::string part = patch().partOf(*module);
  if (module->type != "io.final" && part != playPart_) selectPlayPart(part);
  playRevealModule_ = target.module;
  playDetails_ = target;
}

void FrontPanel::drawPlayAssignment(Rect r) {
  if (armed_.empty() && playEditSource_.module.empty()) {
    gfx.text(L"Select a source, then touch a knob", r, Font::Small, th::dim, HA::R);
    return;
  }
  const bool editing = !playEditSource_.module.empty();
  const std::string key = editing ? keyOf(playEditSource_) : armed_;
  const Color color = sourceColor(key);
  const std::wstring source = editing ? playSourceLabel(playEditSource_) : sourceLabel(key);
  gfx.fillRound(r, 5, alpha(color, 0.12f));
  gfx.strokeRound(r, 5, alpha(color, 0.45f));
  const bool done = ui.button(id("play-assignment-done"), cutRight(r, 62, 8).inset(3), L"Done");
  gfx.text((editing ? L"Editing " : L"Assigning ") + source + L"  ·  Drag for depth",
           r.inset(10, 0), Font::Small, th::text);
  if (done) escape();
}

void FrontPanel::drawPlaySources(Rect r) {
  r = r.inset(8, 4);
  const uint64_t lfoId = id("play-add-lfo");
  if (ui.button(lfoId, cutTop(r, 26, 9), L"+ Add LFO")) addPlayLfo();
  if (ui.isHot(lfoId)) ui.tooltip(L"Add an LFO to this part and select it for assignment");
  if (r.h <= 0) return;

  std::array<std::vector<Src>, 3> groups;
  const Patch& p = patch();
  for (auto& source : sources()) {
    if (isExpressionSource(source.key)) {
      groups[0].push_back(std::move(source));
    } else if (source.key.rfind("macro:", 0) == 0) {
      groups[2].push_back(std::move(source));
    } else {
      const size_t slash = source.key.find('/', 4);
      const PatchModule* m = p.find(source.key.substr(4, slash - 4));
      if (m && p.partOf(*m) == playPart_) groups[1].push_back(std::move(source));
    }
  }
  constexpr std::string_view firstInputs[] = {"note:press", "note:vel", "ctl:mod", "note:timbre", "ctl:expr"};
  auto priority = [&](const Src& src) {
    return std::find(std::begin(firstInputs), std::end(firstInputs), src.key) - std::begin(firstInputs);
  };
  std::stable_sort(groups[0].begin(), groups[0].end(), [&](const Src& a, const Src& b) {
    return priority(a) < priority(b);
  });
  std::stable_sort(groups[1].begin(), groups[1].end(), [&](const Src& a, const Src& b) {
    auto rank = [&](const Src& src) { return src.group == L"Modulation" ? 0 : (src.group == L"Envelopes" ? 1 : 2); };
    return rank(a) < rank(b);
  });

  std::map<std::string, int> counts;
  auto count = [&](const auto& links) {
    for (const auto& link : links) {
      const std::string key = keyOf(link.from);
      if (playSourceMatches(link.from, key)) ++counts[key];
    }
  };
  count(p.mods);
  count(p.cables);

  constexpr const wchar_t* titles[] = {L"PERFORMANCE", L"PATCH SOURCES", L"MACROS"};
  constexpr size_t initial[] = {5, 3, 3};
  // Revealing a source from a macro or device opens its group and scrolls it into view.
  for (size_t group = 0; group < groups.size() && !playRevealSource_.empty(); ++group) {
    const auto& list = groups[group];
    const auto found = std::find_if(list.begin(), list.end(), [&](const Src& s) { return s.key == playRevealSource_; });
    if (found != list.end() && size_t(found - list.begin()) >= initial[group]) playShowAllSources_[group] = true;
  }
  gfx.pushClip(r);
  ui.setHitClip(r);
  Rect body = r.inset(0, 2);
  body.w -= 8;  // scroll indicator
  body.y -= playSourcesScroll_;
  for (size_t group = 0; group < groups.size(); ++group) {
    const auto& list = groups[group];
    gfx.text(titles[group], cutTop(body, 21), Font::Header, th::dim);
    if (list.empty()) gfx.text(L"No patch sources", cutTop(body, 24), Font::Small, th::faint);
    const size_t visible = playShowAllSources_[group] ? list.size() : std::min(initial[group], list.size());
    for (size_t n = 0; n < visible; ++n) {
      const auto& src = list[n];
      Rect row = cutTop(body, 24, 2);
      if (src.key == playRevealSource_) {
        if (row.y < r.y || row.b() > r.b()) playSourcesScroll_ = row.y + playSourcesScroll_ - r.y;
        playRevealSource_.clear();
      }
      if (row.b() > r.y && row.y < r.b()) {
        const int targets = counts[src.key];
        const Color color = sourceColor(src.key);
        Rect links = cutRight(row, 28, 4);
        const uint64_t srcId = id("play-source", hs(src.key));
        const bool hov = ui.hit(srcId, row);
        ui.pressedOn(srcId);
        if (ui.clickedOn(srcId)) {
          if (armed_ == src.key) escape();
          else armAssignment(src.key);
        }
        const bool selected = armed_ == src.key;
        gfx.fillRound(row, 4, selected ? alpha(color, 0.2f) : hov ? th::panelHi : th::inset);
        gfx.strokeRound(row, 4, selected ? color : th::border);
        gfx.fillCircle(row.x + 9, row.cy(), 2.8f, color);
        gfx.text(src.label, {row.x + 17, row.y, row.w - 65, row.h}, Font::Small, selected ? th::text : th::dim);
        const float live = sourceValue(src.key, playPart_);
        const std::wstring value = !std::isfinite(live) ? L"—" :
            src.key == "note:pitch" ? fmt(L"%+.2f", live) : fmt(L"%.0f%%", live * 100);
        gfx.text(value, {row.r() - 46, row.y, 39, row.h}, Font::MonoSmall, th::dim, HA::R);
        if (hov) {
          ui.cursor = IDC_HAND;
          ui.tooltip(src.label + L" · Click to assign");
        }
        if (targets) {
          const uint64_t listId = id("play-destinations", hs(src.key));
          if (ui.button(listId, links, std::to_wstring(targets), playSourceDetails_ == src.key))
            playSourceDetails_ = playSourceDetails_ == src.key ? std::string() : src.key;
          if (ui.isHot(listId)) ui.tooltip(L"Show the controls this source changes");
        }
      }
      if (playSourceDetails_ != src.key) continue;
      for (const auto& link : playDestinations(src.key)) {
        const PatchModule* dst = patch().find(link.to.module);
        if (!dst) continue;
        const ModuleDef* d = findModule(dst->type);
        if (!d) continue;
        const PortSpec* port = link.cable ? endpointSpec(d, link.to.port, true) : nullptr;
        const int index = link.cable ? (port ? port->paramIndex : -1) : d->paramIndex(link.to.port);
        const std::string name = index >= 0 ? d->params[size_t(index)].name : (port ? port->name : link.to.port);
        const std::wstring scope = playTargetScope(*dst, index >= 0 ? d->params[size_t(index)].key : std::string());
        Rect dest = cutTop(body, 32, 3).inset(3, 0);
        if (dest.b() <= r.y || dest.y >= r.b()) continue;
        const uint64_t salt = hs(link.from.module + "/" + link.from.port + ">" + link.to.module + "/" + link.to.port);
        const Rect remove = cutRight(dest, 25, 4);
        gfx.fillRound(dest, 4, th::panelHi);
        const uint64_t destId = id("play-reveal-target", salt);
        const bool canReveal = index >= 0 &&
                               (d->category != "I/O" || isEffect(*d) || d->type == "io.voice");
        if (canReveal) {
          const bool hov = ui.hit(destId, dest);
          ui.pressedOn(destId);
          if (hov) {
            ui.cursor = IDC_HAND;
            gfx.strokeRound(dest, 4, th::borderHi);
            ui.tooltip(L"Go to " + W(link.to.module) + L" · " + W(name));
          }
          if (ui.clickedOn(destId)) {
            escape();
            revealPlayTarget({link.to.module, d->params[size_t(index)].key});
            if (!link.cable) playEditSource_ = link.from;
          }
        }
        gfx.text(W(link.to.module) + L" · " + W(name), {dest.x + 6, dest.y, dest.w - 12, 16}, Font::Small, th::text);
        const std::wstring amount = (link.cable ? L"Cable " : L"") +
                                    fmt(L"%+.0f%%", 100 * (link.cable ? link.effective : link.depth));
        gfx.text(scope.empty() ? amount : scope + L" · " + amount, {dest.x + 6, dest.y + 16, dest.w - 12, 16},
                 Font::Tiny, th::dim);
        if (ui.button(id("play-remove-destination", salt), remove.inset(0, 3), L"×")) removePlayLink(link);
      }
    }
    if (list.size() > initial[group]) {
      const std::wstring label = playShowAllSources_[group] ? L"Show fewer" : L"Show all " + std::to_wstring(list.size());
      if (ui.button(id("play-more-sources", group), cutTop(body, 20, 4), label))
        playShowAllSources_[group] = !playShowAllSources_[group];
    }
    cutTop(body, 5);
  }
  ui.clearHitClip();
  gfx.popClip();
  // Derive content height from the offset used to draw, even when Reveal moved the scroll position.
  const float content = r.h - body.h;
  scrollArea(ui, r, content, playSourcesScroll_);
}

bool FrontPanel::dragPlayRoute(uint64_t wid, Rect hit, const PortRef& target, const ParamSpec& spec,
                               std::vector<PlayLink>& links) {
  const bool editing = playDetails_ == target && !playEditSource_.module.empty();
  const bool assigning = spec.modulatable && !armed_.empty();
  if (!editing && !assigning) return false;
  if (ui.hit(wid, hit)) ui.cursor = IDC_SIZENS;
  if (ui.pressedOn(wid)) {
    assignMoved_ = false;
    playDragSource_ = playDragTarget_ = {};
    const auto existing = std::find_if(links.begin(), links.end(), [&](const PlayLink& link) {
      return editing ? link.from == playEditSource_ : playSourceMatches(link.from, armed_);
    });
    if (existing != links.end() && existing->cable) {
      playDetails_ = target;
    } else if (existing != links.end()) {
      playDragSource_ = existing->from;
      playDragTarget_ = target;
      playDragDepth_ = existing->depth;
    } else if (assigning) {
      const std::string* scope = page_ == Play ? &playPart_ : nullptr;
      const int added = addRoute(armed_, target.module, spec.key, 0.25f, scope);
      if (added >= 0 && size_t(added) < patch().mods.size()) {
        playDragSource_ = patch().mods[size_t(added)].from;
        playDragTarget_ = target;
        playDragDepth_ = patch().mods[size_t(added)].depth;
        links = playLinks(target);
      }
    }
  }
  if (ui.isActive(wid) && ui.in.down && playDragTarget_ == target) {
    const float dy = ui.dragStartY - ui.in.my;
    if (std::fabs(dy) > 2.f || assignMoved_) {
      assignMoved_ = true;
      Patch& p = engine().edit();
      const auto route = std::find_if(p.mods.begin(), p.mods.end(), [&](const ModRoute& x) {
        return x.from == playDragSource_ && x.to == target;
      });
      if (route != p.mods.end()) {
        const float depth = std::clamp(playDragDepth_ + dy / (ui.in.shift ? 600.f : 120.f), -1.f, 1.f);
        if (route->depth != depth) {
          route->depth = depth;
          host.deferCommit();
          links = playLinks(target);
        }
      }
    }
  }
  return true;
}

void FrontPanel::drawPlayKnobCell(const PatchModule& m, const ModuleDef& d, int index, Rect cell) {
  const ParamSpec& spec = d.params[size_t(index)];
  const PortRef target{m.id, spec.key};
  const uint64_t salt = hs(m.id + "/" + spec.key);
  const uint64_t wid = id("play-knob", salt);
  const bool envelope = isEnvelope(d);
  const float rad = envelope ? kEnvelopeKnobRadius : 16.f;
  const float cx = cell.cx(), cy = cell.y + (envelope ? kEnvelopeKnobY : 22.f);
  const Color baseColor = envelope ? th::category(d.category) : th::glass;
  float value = engine().param(m.id, spec.key);
  float norm = spec.toNorm(value);
  auto links = playLinks(target);
  const auto activeLink = [&](const PlayLink& link) {
    return playDetails_ == target && !playEditSource_.module.empty() ? link.from == playEditSource_
        : !armed_.empty() && playSourceMatches(link.from, armed_);
  };
  const bool editKnob = playDetails_ == target && !playEditSource_.module.empty();
  const bool canAssign = spec.modulatable && !armed_.empty();
  const Rect hit{cx - rad - 3, cy - rad - 3, 2 * rad + 6, 2 * rad + 6};
  if (dragPlayRoute(wid, hit, target, spec, links)) {
    const bool hov = ui.isHot(wid);
    const Color color = sourceColor(editKnob ? keyOf(playEditSource_) : armed_);
    gfx.fillCircle(cx, cy, rad, hov ? th::panelHi : th::inset);
    gfx.arc(cx, cy, rad - 2, kA0, kA1, th::ghost, 3);
    gfx.arc(cx, cy, rad - 2, kA0, kA0 + (kA1 - kA0) * norm, baseColor, 2);
    gfx.strokeCircle(cx, cy, rad + 5, alpha(color, hov || editKnob ? 0.8f : 0.35f));
  } else {
    const auto drag = envelope ? KnobDrag::Envelope : KnobDrag::Standard;
    if (ui.knob(wid, cx, cy, rad, norm, spec.toNorm(spec.def), baseColor, false, ui.in.ctrl, drag)) {
      value = spec.fromNorm(norm);
      inst.setParam(m.id, spec.key, value);
    }
  }

  if (!links.empty()) {
    const auto selected = std::find_if(links.begin(), links.end(), activeLink);
    const bool selectedLink = selected != links.end();
    const PlayLink& lead = selectedLink ? *selected : links.front();
    const std::string key = keyOf(lead.from);
    const Color color = sourceColor(key);
    float up = 0, down = 0;
    for (const auto& link : links) {
      if (selectedLink && &link != &lead) continue;
      (link.effective < 0 ? down : up) += link.effective;
    }
    const auto angle = [](float v) { return kA0 + (kA1 - kA0) * std::clamp(v, 0.f, 1.f); };
    const float lo = angle(norm + down), hi = angle(norm + up);
    if (hi - lo > 0.001f) gfx.arc(cx, cy, rad + 5, lo, hi, alpha(color, selectedLink ? 0.95f : 0.67f), 2.5f);
    const float live = engine().paramModulated(m.id, index);
    if (std::isfinite(live)) {
      const float a = angle(live);
      gfx.fillCircle(cx + std::cos(a) * (rad + 5), cy + std::sin(a) * (rad + 5), 3.2f, th::text);
    }
    if (playDragTarget_ == target && ui.isActive(wid) && ui.in.down && selectedLink && !lead.cable)
      gfx.text(fmt(L"%+.0f%%", lead.depth * 100), {cx - 25, cy - 9, 50, 18}, Font::MonoSmall, th::text, HA::C);
    const uint64_t chip = id("play-route-chip", salt);
    Rect label{cell.x + 3, cell.b() - 19, cell.w - 6, 16};
    const bool hov = ui.hit(chip, label);
    ui.pressedOn(chip);
    gfx.fillRound(label, 3, alpha(color, hov || playDetails_ == target ? 0.29f : 0.13f));
    gfx.strokeRound(label, 3, alpha(color, 0.5f));
    if (links.size() > 1) {
      const Rect overflow = cutRight(label, 20);
      gfx.text(L"+" + std::to_wstring(links.size() - 1), overflow, Font::Tiny, th::text, HA::C);
    }
    std::wstring compactName = sourceLabel(key);
    if (key.rfind("macro:", 0) == 0) {
      const int macro = std::atoi(key.c_str() + 6);
      if (macro >= 0 && macro < kMacroCount && !patch().macroNames[size_t(macro)].empty())
        compactName = W(patch().macroNames[size_t(macro)]);
    }
    gfx.text(compactName, label.inset(4, 0), Font::Tiny, th::text, HA::C);
    if (hov) {
      ui.cursor = IDC_HAND;
      ui.tooltip(playSourceLabel(lead.from) + L" · Show assignments");
    }
    if (ui.clickedOn(chip) || ui.rightClickedOn(wid)) {
      const bool close = playDetails_ == target;
      escape();
      playDetails_ = close ? PortRef{} : target;
      if (!close && !lead.cable) playEditSource_ = lead.from;
    }
  }
  const std::wstring scope = m.type == "io.final" ? playTargetScope(m, spec.key) : L"";
  if (envelope) {
    drawEnvelopeKnobLabel(d, spec, cell, wid, value);
  } else {
    const std::wstring label = scope.size() == 6 && scope.rfind(L"Part ", 0) == 0 ?
        W(spec.name) + L" · P" + scope.substr(5) : W(spec.name);
    gfx.text(label, {cell.x, cell.y + 43, cell.w, 13}, Font::Small, th::text, HA::C);
    gfx.text(paramText(d, spec, value), {cell.x, cell.y + 55, cell.w, 12}, Font::Tiny, th::dim, HA::C);
  }
  if (ui.isHot(wid)) {
    const wchar_t* action = editKnob || canAssign ? L" · Drag for depth" :
        envelope ? L" · Shift-drag for fine · Double-click to reset" : L" · Double-click to reset";
    const std::wstring scopedName = scope.empty() ? W(spec.name) : W(spec.name) + L" · " + scope;
    ui.tooltip(scopedName + L" · " + paramText(d, spec, value) + action);
  }
}

float FrontPanel::playRouteDetailsHeight(const PatchModule& m) const {
  if (playDetails_.module != m.id) return 0;
  const auto links = playLinks(playDetails_);
  return links.empty() ? 0.f : 30.f + 29.f * float(links.size());
}

void FrontPanel::drawPlayRouteDetails(const PatchModule& m, const ModuleDef& d, Rect r) {
  if (playDetails_.module != m.id) return;
  const auto links = playLinks(playDetails_);
  if (links.empty()) return;
  const int param = d.paramIndex(playDetails_.port);
  if (param < 0) return;
  gfx.fillRound(r, 4, th::inset);
  gfx.strokeRound(r, 4, th::border);
  Rect row = r.inset(6, 4);
  Rect header = cutTop(row, 20, 3);
  if (ui.button(id("play-close-routes", hs(m.id)), cutRight(header, 46, 4), L"Close")) {
    playDetails_ = {};
    escape();
    return;
  }
  gfx.text(W(d.params[size_t(param)].name) + L" modulation", header, Font::Label, th::text);
  for (const auto& link : links) {
    Rect line = cutTop(row, 25, 4);
    const uint64_t salt = hs(link.from.module + "/" + link.from.port + ">" + link.to.module + "/" + link.to.port);
    const Color color = sourceColor(keyOf(link.from));
    const Rect remove = cutRight(line, 25, 4);
    const Rect amount = cutRight(line, 70, 5);
    const std::wstring label = playSourceLabel(link.from);
    if (link.cable) {
      gfx.text(label, line.inset(4, 0), Font::Small, th::text);
      gfx.text(L"Cable " + fmt(L"%+.0f%%", link.effective * 100), amount, Font::Tiny, th::dim, HA::R);
    } else {
      const uint64_t sourceId = id("play-edit-route", salt);
      if (ui.chip(sourceId, line, label, playEditSource_ == link.from, color)) {
        escape();
        playEditSource_ = link.from;
      }
      if (ui.isHot(sourceId)) ui.tooltip(label + L" · Select and drag the knob to change depth");
      const uint64_t depthId = id("play-route-depth", salt);
      const std::wstring depth = fmt(L"%+.0f%%", link.depth * 100);
      float norm = (link.depth + 1.f) * 0.5f;
      if (ui.slider(depthId, amount, norm, 0.5f, L"", depth, color)) {
        Patch& p = engine().edit();
        const auto route = std::find_if(p.mods.begin(), p.mods.end(), [&](const ModRoute& mod) {
          return mod.from == link.from && mod.to == link.to;
        });
        if (route != p.mods.end()) {
          route->depth = norm * 2.f - 1.f;
          host.deferCommit();
        }
      }
      if (ui.isHot(depthId)) {
        const std::wstring effective = fmt(L"%+.0f%% effective", link.effective * 100);
        ui.tooltip(L"Drag for signed depth · " + effective);
      }
    }
    const uint64_t removeId = id("play-remove-route", salt);
    if (ui.button(removeId, remove, L"×")) removePlayLink(link);
    if (ui.isHot(removeId)) ui.tooltip(link.cable ? L"Unplug this cable" : L"Remove this assignment");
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
    const Rect routeReadout{cell.x, cell.b() - 13, cell.w, 12};
    gfx.text(count ? percent + L" · " + routes : percent, routeReadout,
             Font::MonoSmall, count ? th::mod : th::dim, HA::C);
    if (page_ == Play && count) {
      const uint64_t readoutId = id("play-macro-targets", uint64_t(i));
      const bool hov = ui.hit(readoutId, routeReadout);
      ui.pressedOn(readoutId);
      if (hov) {
        ui.cursor = IDC_HAND;
        ui.tooltip(L"Show " + label + L" targets in Sources");
      }
      if (ui.clickedOn(readoutId)) showRoutes(key);
    }
    if (!ui.isHot(wid)) continue;

    std::wstring tip = sourceLabel(key) + L" · " + percent + L" · " + routes;
    tip += waiting ? L" · waiting for MIDI knob pickup" :
                    (page_ == Play ? L" · right-click to assign" : L" · right-click for routes");
    ui.tooltip(tip);
    if (ui.in.rpressed) {
      if (page_ == Play) {
        if (armed_ == key) escape();
        else armAssignment(key);
        continue;
      }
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
