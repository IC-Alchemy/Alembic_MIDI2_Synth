#include "win/front_panel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>

#include "host/instrument.h"
#include "core/intonation.h"
#include "host/remote_devices.h"
#include "win/monitor_view.h"
#include "win/sequencer_view.h"
#include "win/win_common.h"

namespace alembic::win {

using namespace ui;

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kA0 = kPi * 0.75f, kA1 = kPi * 2.25f;  // knob sweep
constexpr float kPlayCardHead = 28.f, kPlayCardPad = 8.f, kPlayCardGap = 6.f;
constexpr float kPlayKnobW = 60.f, kPlayKnobH = 74.f;
constexpr float kPlayKnobRadius = 14.f, kPlayKnobY = 19.f;
constexpr float kPlayBadgeH = 12.f;  // the source badges under a modulated knob
constexpr float kPlayChoiceW = 130.f, kPlayChoiceH = 22.f, kPlayChoiceGap = 4.f;
constexpr float kPlayPlotH = 32.f;
constexpr float kEnvelopePlayPlotH = 80.f, kEnvelopeFocusPlotH = 124.f;
constexpr float kEnvelopeKnobW = 50.f, kEnvelopeKnobH = 50.f;
constexpr float kEnvelopeKnobRadius = 13.f, kEnvelopeKnobY = 19.f;
constexpr float kRouteDefault = 0.25f;  // depth of a new route
constexpr float kLinkDetailH = 64.f;  // rows that hold a scale/invert graph

constexpr const wchar_t* kPageNames[] = {L"Play",      L"Sequencer", L"Presets", L"Intonation", L"Launchpad",
                                       L"MIDI-CI",   L"Monitor",   L"Patch",   L"Clip Player"};
constexpr const wchar_t* kPageHints[] = {L"Performance controls (F2)",
                                       L"Step sequencer and arpeggiator for each part (F4)",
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
  return key.rfind("note:", 0) == 0 || key.rfind("ctl:", 0) == 0 || key.rfind("pnc:", 0) == 0;
}

// A per-note controller source key taken apart. `kind` is io.pernote's parameter.
struct PerNoteKey {
  int kind = 0, index = 0;  // 0 registered, 1 assignable, 2 note bend
  bool centered() const { return kind == 2 || perNoteCentered(kind == 0, index); }
  int slot() const { return kind == 2 ? kPerNoteBendSlot : perNoteSlot(kind == 0, index); }
};

std::optional<PerNoteKey> perNoteKey(const std::string& key) {
  if (key.rfind("pnc:", 0) != 0 || key.size() < 5) return std::nullopt;
  if (key == "pnc:bend") return PerNoteKey{2, 0};
  return PerNoteKey{key[4] == 'a' ? 1 : 0, std::clamp(std::atoi(key.c_str() + 5), 0, 255)};
}

std::string perNoteKeyOf(int kind, int index) {
  return kind == 2 ? "pnc:bend" : (kind == 1 ? "pnc:a" : "pnc:r") + std::to_string(index);
}

std::wstring perNoteLabel(const PerNoteKey& k) {
  if (k.kind == 2) return L"Note bend";
  if (k.kind == 1) return L"Assignable " + std::to_wstring(k.index);
  const char* name = perNoteName(k.index);
  return name ? W(name) : L"Registered " + std::to_wstring(k.index);
}

// Already sources of their own: per-note mod, pitch (note bend) and timbre. Volume, balance
// and pan always act on the voice, so they are listed only when added.
bool perNoteListedElsewhere(int kind, int index) {
  if (kind == 1) return index == 74;
  return index == 1 || index == 3 || index == 7 || index == 8 || index == 10 || index == 74;
}

// Each expression source keeps one hue and a short badge everywhere it appears: its row in
// Sources, the ring segment and badge on every knob it moves, and the link lines.
struct SourceStyle {
  const char* key;
  uint32_t color;
  const wchar_t* badge;
  bool bipolar;
};
constexpr SourceStyle kSourceStyles[] = {
    {"note:vel", 0xB5E853, L"VEL", false},      {"note:press", 0xFF6FAE, L"AT", false},
    {"note:timbre", 0xF2B84B, L"TMB", false},   {"note:mod", 0x6F9BFF, L"PNM", false},
    {"note:relvel", 0x9AD0A0, L"REL", false},   {"note:rand", 0xC9A2FF, L"RND", true},
    {"note:pitch", 0xF2D06B, L"KEY", true},     {"note:gate", 0x7FD9A8, L"GATE", false},
    {"ctl:mod", 0x5FD4E6, L"MW", false},        {"ctl:breath", 0x4FD1C5, L"BR", false},
    {"ctl:expr", 0xF0915A, L"EXP", false},      {"ctl:press", 0xFF8A8A, L"CAT", false},
    {"ctl:bend", 0xD9C27A, L"PB", true},        {"ctl:sustain", 0xA9B4C6, L"SUS", false},
    {"ctl:beat", 0xE6D35C, L"BEAT", false},     {"ctl:run", 0x8E98A8, L"RUN", false},
};

const SourceStyle* sourceStyle(const std::string& key) {
  for (const auto& s : kSourceStyles)
    if (key == s.key) return &s;
  return nullptr;
}

// An arc from `a` to `b` in knob units (0..1), in either order.
void knobArc(Gfx& g, float cx, float cy, float r, float a, float b, Color c, float w) {
  const float lo = std::clamp(std::min(a, b), 0.f, 1.f), hi = std::clamp(std::max(a, b), 0.f, 1.f);
  if (hi - lo > 0.002f) g.arc(cx, cy, r, kA0 + (kA1 - kA0) * lo, kA0 + (kA1 - kA0) * hi, c, w);
}

// Flip arrows (⇅) drawn as lines, so the glyph never depends on a font.
void drawInvertGlyph(Gfx& g, Rect b, Color c) {
  const float x0 = b.cx() - 3.f, x1 = b.cx() + 3.f, top = b.cy() - 4.5f, bottom = b.cy() + 4.5f;
  g.line(x0, bottom, x0, top, c, 1.3f, g.roundCap());
  g.line(x0, top, x0 - 2.5f, top + 2.5f, c, 1.3f, g.roundCap());
  g.line(x0, top, x0 + 2.5f, top + 2.5f, c, 1.3f, g.roundCap());
  g.line(x1, top, x1, bottom, c, 1.3f, g.roundCap());
  g.line(x1, bottom, x1 - 2.5f, bottom - 2.5f, c, 1.3f, g.roundCap());
  g.line(x1, bottom, x1 + 2.5f, bottom - 2.5f, c, 1.3f, g.roundCap());
}

void drawCrossGlyph(Gfx& g, Rect b, Color c) {
  const float d = 3.5f;
  g.line(b.cx() - d, b.cy() - d, b.cx() + d, b.cy() + d, c, 1.3f, g.roundCap());
  g.line(b.cx() - d, b.cy() + d, b.cx() + d, b.cy() - d, c, 1.3f, g.roundCap());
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
const NoteSrc kNoteSrcs[] = {{"vel", L"Velocity"},        {"press", L"Aftertouch"},     {"timbre", L"Timbre (slide)"},
                             {"mod", L"Per-note mod"},    {"relvel", L"Release velocity"}, {"rand", L"Random per note"},
                             {"pitch", L"Key (pitch)"},   {"gate", L"Gate"}};
const NoteSrc kCtlSrcs[] = {{"mod", L"Mod wheel"},   {"breath", L"Breath"},  {"expr", L"Expression pedal"},
                            {"press", L"Channel aftertouch"}, {"bend", L"Pitch bend"}, {"sustain", L"Sustain pedal"},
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
  else if (_wcsicmp(name.c_str(), L"seq") == 0 || _wcsicmp(name.c_str(), L"arp") == 0) setPage(Sequencer);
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
    case VK_F2: case VK_F5: setPage(Play); break;
    case VK_F3: setPage(Monitor); break;
    case VK_F4: setPage(Sequencer); break;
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
  SequencerView::Hooks seqHooks;
  seqHooks.say = host.say;
  sequencer_ = std::make_unique<SequencerView>(ui, inst, std::move(seqHooks));
}

FrontPanel::~FrontPanel() = default;

Engine& FrontPanel::engine() { return inst.engine(); }
const Patch& FrontPanel::patch() const { return inst.engine().patch(); }

void FrontPanel::setPage(int p) {
  if (p < 0 || p >= PageCount || page_ == p) return;
  ui.dismissPopup();
  if (page_ == Play || p == Play) {
    escape();
    inputTrace_ = {};
  }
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
  escape();
  playRevealSource_ = key;
}

bool FrontPanel::escape() {
  const bool active = !armed_.empty() || !playEditSource_.module.empty();
  armed_.clear();
  playEditSource_ = playDragSource_ = playDragTarget_ = {};
  assignRoute_ = -1;
  return active;
}

void FrontPanel::beginFrame() {
  // What the pointer lit up last frame is what this frame shows.
  hiSource_ = std::move(hiSourceNext_);
  hiSourceNext_.clear();
  hiTarget_ = std::move(hiTargetNext_);
  hiTargetNext_ = {};
  hiLinkTo_ = std::move(hiLinkToNext_);
  hiLinkToNext_ = {};
  hiFromStrip_ = hiFromStripNext_;
  hiFromStripNext_ = false;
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
    playAddedPerNote_.clear();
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
    case Sequencer: sequencer_->draw(r); break;
    case Presets: drawPresets(r); break;
    case Intonation: drawIntonation(r); break;
    case Launchpad: drawLaunchpad(r); break;
    case Ci: drawCi(r); break;
    case Monitor: monitor_->draw(r); break;
    default: break;
  }
}

void FrontPanel::drawPlay(Rect r) {
  const Rect page = r;
  sourceAnchors_.clear();
  knobAnchors_.clear();
  cardAnchors_.clear();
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
  // Let the mixer scroll before it crowds out the graphs or the sound controls.
  const float mixerW = std::min({20.f + 84.f * float(channels.size() + 1), r.w * 0.50f, r.w - 800.f});
  const Rect mixer = cutRight(r, mixerW, 12);
  const float sourceW = std::clamp(r.w * 0.46f, 450.f, 1220.f);
  const float fxW = std::clamp(r.w * 0.19f, 178.f, 360.f);
  Rect sources = cutLeft(r, sourceW, 12);
  Rect fx = cutRight(r, fxW, 12);
  Rect sound = r;
  auto startColumn = [this](Rect column, const wchar_t* title, Color accent) {
    ui.panelBox(column, title, accent);
    cutTop(column, 30);
    return column;
  };
  drawPlaySources(startColumn(sources, L"EXPRESSION ROUTING", th::mod));
  drawPlayCards(startColumn(sound, L"SOUND", th::copper), false, playSoundScroll_);
  drawPlayCards(startColumn(fx, L"FX", th::glass), true, playFxScroll_);
  drawMixer(mixer, channels);
  drawPlayLinkOverlay(page);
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
  const Patch& p = inst.engine().patch();
  // Note bend, then the per-note controllers this part routes, has received or was given.
  std::set<std::pair<int, int>> perNote;
  if (const ModuleDef* d = findModule("io.pernote")) {
    for (const auto& m : p.modules)
      if (m.type == d->type && p.partOf(m) == playPart_)
        perNote.emplace(int(std::lround(m.param(*d, 0))), int(std::lround(m.param(*d, 1))));
  }
  for (const auto& key : playAddedPerNote_)
    if (const auto k = perNoteKey(key)) perNote.emplace(k->kind, k->index);
  const auto parts = p.noteIns();
  const int part = int(std::find(parts.begin(), parts.end(), playPart_) - parts.begin());
  for (int kind = 0; kind < 2 && part < int(parts.size()); ++kind)
    for (int i = 0; i < 256; ++i)
      if (!perNoteListedElsewhere(kind, i) && inst.engine().perNoteReceived(part, perNoteSlot(kind == 0, i)))
        perNote.emplace(kind, i);
  out.push_back({"pnc:bend", L"Per-note MIDI 2.0", perNoteLabel({2, 0})});
  for (const auto& [kind, index] : perNote)
    if (kind != 2) out.push_back({perNoteKeyOf(kind, index), L"Per-note MIDI 2.0", perNoteLabel({kind, index})});
  for (const auto& n : kCtlSrcs) out.push_back({std::string("ctl:") + n.port, L"Performance", n.label});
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
  if (m->type == "io.pernote") {
    const ModuleDef* d = findModule(m->type);
    return d ? perNoteKeyOf(int(std::lround(m->param(*d, 0))), int(std::lround(m->param(*d, 1)))) : "";
  }
  if (m->type == "io.macros") {
    const ModuleDef* d = findModule(m->type);
    const int page = d ? int(std::lround(m->param(*d, 0))) : 0;
    if (from.port.size() >= 2 && from.port[0] == 'm') return "macro:" + std::to_string(page * 8 + std::atoi(from.port.c_str() + 1) - 1);
  }
  return "out:" + from.module + "/" + from.port;
}

std::wstring FrontPanel::sourceLabel(const std::string& key) const {
  if (const auto k = perNoteKey(key)) return perNoteLabel(*k);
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
  if (!isExpressionSource(key)) return true;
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
  if (const auto k = perNoteKey(key)) {
    for (const auto& m : p.modules)
      if (m.type == "io.pernote" && p.partOf(m) == part && keyOf({m.id, "out"}) == key) return {m.id, "out"};
    PatchModule m;
    m.id = p.uniqueId("pernote");
    m.type = "io.pernote";
    m.part = tag;
    m.params = {{"kind", float(k->kind)}, {"index", float(k->index)}, {"range", k->centered() ? 1.f : 0.f}};
    float y = 0;
    const PatchModule* note = p.find(part);
    m.x = note ? note->x : 0.f;
    for (const auto& o : p.modules)
      if (std::fabs(o.x - m.x) < 200.f) y = std::max(y, o.y + 160);
    m.y = y;
    const std::string made = m.id;
    p.modules.push_back(std::move(m));
    return {made, "out"};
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
  if (perNoteKey(key)) {
    for (const auto& m : p.modules)
      if (m.type == "io.pernote" && p.partOf(m) == part && keyOf({m.id, "out"}) == key) return read(m, "out");
  } else if (isExpressionSource(key)) {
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
  // Faders for the output levels; the Final Output's compressor dB controls stay knobs.
  const bool level = (d.type == "io.out" || d.type == "io.final") && spec.unit == "dB" &&
                     (spec.key == "vol" || spec.key.rfind("lvl", 0) == 0);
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
  const float knobRowH = envelope ? kEnvelopeKnobH + kPlayBadgeH + 2.f : kPlayKnobH;  // Play also fits source badges.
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

  // ADSR previews the knob setting with the same normalized exponential as rpdspx86::ADSR.
  // The other envelopes show one-pole attacks and a representative settling interval for the tails.
  const int slope = d.paramIndex("slope");
  const double bend = slope >= 0 ? -5.0 * engine().param(m.id, "slope") : 0.0;
  const std::array<double, 4> bends = slope >= 0 ? std::array<double, 4>{bend, bend, 0.0, bend}
      : std::array<double, 4>{release ? -1.466 : -2.398, release ? -4.0 : -6.215, 0.0, -4.0};
  constexpr int kCurveSteps = 24;
  std::array<D2D1_POINT_2F, 1 + 4 * kCurveSteps> points{{{x[0], y(0.f)}}};
  std::array<size_t, 5> joints{};
  size_t count = 1;
  float startLevel = 0.f;
  for (int i = 0; i < stages; ++i) {
    const double exponent = bends[i];
    const int steps = exponent != 0.0 ? kCurveSteps : 1;
    const double range = std::expm1(exponent);
    for (int step = 1; step <= steps; ++step) {
      const float t = float(step) / float(steps);
      const float progress = exponent != 0.0 ? float(std::expm1(exponent * t) / range) : t;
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
  gfx.fill(Rect{head.x + 1, head.y + 8, 3, 12}, cat);
  const uint64_t tid = id("cardtitle", hs(m.id));
  const bool hov = ui.hit(tid, head);
  if (!d.outputs.empty()) {
    const float meterW = 10.f + 9.f * float(std::min<size_t>(d.outputs.size(), 6));
    drawOutputs(m, d, cutRight(head, meterW, 4).inset(4, 8));
  }
  cutLeft(head, kPlayCardPad);
  // Title and id on one line.
  const std::wstring title = W(d.name);
  const float titleW = std::min(gfx.textWidth(title, Font::Bold) + 2.f, head.w);
  gfx.text(title, Rect{head.x, head.y, titleW, head.h}, Font::Bold, th::text);
  const std::wstring scope = playTargetScope(m);
  gfx.text(scope.empty() ? W(m.id) : scope + L"  ·  " + W(m.id),
           Rect{head.x + titleW + 6, head.y + 1, std::max(0.f, head.w - titleW - 6), head.h}, Font::Tiny, th::faint);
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
  const int columns = effects ? 1 : std::clamp(int(view.w / 250.f), 1, 3);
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
  playClip_ = r;
  for (const Card& card : cards) {
    Rect bounds = card.bounds;
    bounds.y -= scroll;
    // Link lines find a card even when it has scrolled away, and pin to the column's edge.
    cardAnchors_[card.module] = Anchor{bounds.x + 4.f, bounds.y + kPlayCardHead * 0.5f, 0.f, r};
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
  playSource_.clear();
  playRoutesScroll_ = 0;
  inputTrace_ = {};
  playSourcesScroll_ = playSoundScroll_ = playFxScroll_ = 0;
  playRevealModule_.clear();
  playRevealSource_.clear();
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
  // Inputs this control scales rather than receives: an envelope's "vel" and its "velAmt",
  // a filter's "cv" and its "cvAmt".
  const PatchModule* m = p.find(target.module);
  if (const ModuleDef* d = m ? findModule(m->type) : nullptr) {
    for (const auto& in : d->inputs) {
      if (in.paramIndex >= 0 || in.kind == PortKind::Audio || target.port.size() <= in.key.size() ||
          target.port.rfind(in.key, 0) != 0)
        continue;
      for (const auto& cable : p.cables)
        if (cable.to.module == target.module && cable.to.port == in.key) {
          PlayLink link{cable.from, cable.to, true, 0.f, connectionGain(p, cable.from, cable.to)};
          link.scales = true;
          links.push_back(link);
        }
    }
  }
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

std::vector<FrontPanel::PlayLink> FrontPanel::playReach(const std::string& key) const {
  std::vector<PlayLink> out;
  std::set<std::string> seen{key};
  const std::function<void(const std::string&, int)> walk = [&](const std::string& from, int via) {
    for (PlayLink link : playDestinations(from)) {
      link.via = via;
      out.push_back(link);
      if (via >= 2 || !link.cable) continue;
      // Follow a control signal through a utility (attenuverter, slew, S&H, quantizer).
      const PatchModule* m = patch().find(link.to.module);
      const ModuleDef* d = m ? findModule(m->type) : nullptr;
      if (!d || d->category != "Utility") continue;
      const PortSpec* in = endpointSpec(d, link.to.port, true);
      if (!in || in->kind == PortKind::Audio || in->paramIndex >= 0) continue;
      for (const auto& o : d->outputs) {
        if (o.kind == PortKind::Audio) continue;
        const std::string next = "out:" + m->id + "/" + o.key;
        if (seen.insert(next).second) walk(next, via + 1);
      }
    }
  };
  walk(key, 0);
  return out;
}

std::string FrontPanel::rootSource(const std::string& key, int depth) const {
  // As far as playReach looks: a source through at most two utilities.
  if (key.rfind("out:", 0) != 0 || depth > 1) return {};
  const size_t slash = key.find('/', 4);
  if (slash == std::string::npos) return {};
  const PatchModule* m = patch().find(key.substr(4, slash - 4));
  const ModuleDef* d = m ? findModule(m->type) : nullptr;
  if (!d || d->category != "Utility") return {};
  const PortSpec* out = endpointSpec(d, key.substr(slash + 1), false);
  if (!out || out->kind == PortKind::Audio) return {};
  std::string root;
  for (const auto& cable : patch().cables) {
    if (cable.to.module != m->id) continue;
    const PortSpec* in = endpointSpec(d, cable.to.port, true);
    if (!in || in->kind == PortKind::Audio || in->paramIndex >= 0) continue;  // signal inputs only
    std::string from = keyOf(cable.from);
    if (!isExpressionSource(from) && from.rfind("macro:", 0) != 0) from = rootSource(from, depth + 1);
    // Anything else feeding it (an LFO, a second source) means it isn't one source's.
    if (from.empty() || (!root.empty() && root != from)) return {};
    root = from;
  }
  return root;
}

std::string FrontPanel::displayKey(const PlayLink& link) const {
  const std::string key = keyOf(link.from);
  const std::string root = rootSource(key);
  return root.empty() ? key : root;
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

bool FrontPanel::perNoteReceived(const std::string& key) const {
  const auto k = perNoteKey(key);
  const auto parts = patch().noteIns();
  const auto part = std::find(parts.begin(), parts.end(), playPart_);
  return k && part != parts.end() && inst.engine().perNoteReceived(int(part - parts.begin()), k->slot());
}

void FrontPanel::addPerNoteSource(const std::string& key) {
  playAddedPerNote_.insert(key);
  armAssignment(key);
}

void FrontPanel::perNoteMenu(const Rect& anchor) {
  std::vector<std::wstring> items{L"\x2014Per-note controllers"};
  menuActions_.assign(1, nullptr);
  for (int i = 0; i < 256; ++i) {
    // Per-note mod, pitch and timbre have rows already.
    if (!perNoteName(i) || i == 1 || i == 3 || i == 74) continue;
    items.push_back(std::to_wstring(i) + L"  " + W(perNoteName(i)));
    menuActions_.push_back([this, i] { addPerNoteSource(perNoteKeyOf(0, i)); });
  }
  items.push_back(L"\x2014" L"By number");
  menuActions_.push_back(nullptr);
  items.push_back(L"Registered\x2026");
  menuActions_.push_back([this, anchor] { perNoteNumberMenu(anchor, true); });
  items.push_back(L"Assignable\x2026");
  menuActions_.push_back([this, anchor] { perNoteNumberMenu(anchor, false); });
  menuOwner_ = id("pernote-menu");
  ui.openMenu(menuOwner_, anchor, std::move(items));
}

void FrontPanel::perNoteNumberMenu(const Rect& anchor, bool registered) {
  std::vector<std::wstring> items;
  menuActions_.clear();
  for (int i = 0; i < 256; ++i) {
    items.push_back(perNoteLabel({registered ? 0 : 1, i}));
    if (registered && perNoteName(i)) items.back() = std::to_wstring(i) + L"  " + items.back();
    menuActions_.push_back([this, registered, i] { addPerNoteSource(perNoteKeyOf(registered ? 0 : 1, i)); });
  }
  menuOwner_ = id("pernote-number", registered ? 1 : 2);
  ui.openMenu(menuOwner_, anchor, std::move(items));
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
    gfx.text(L"Point at a source to see what it moves  ·  Click it, then click knobs to assign", r, Font::Small,
             th::dim, HA::R);
    return;
  }
  const bool editing = !playEditSource_.module.empty();
  const std::string key = editing ? keyOf(playEditSource_) : armed_;
  const Color color = srcColor(key);
  const std::wstring source = editing ? playSourceLabel(playEditSource_) : sourceLabel(key);
  gfx.fillRound(r, 5, alpha(color, 0.12f));
  gfx.strokeRound(r, 5, alpha(color, 0.45f));
  const bool done = ui.button(id("play-assignment-done"), cutRight(r, 62, 8).inset(3), L"Done");
  gfx.text((editing ? L"Editing " : L"Assigning ") + source +
               (editing ? L"  ·  Drag the knob for depth" : L"  ·  Click knobs to add, drag for depth"),
           r.inset(10, 0), Font::Small, th::text);
  if (done) escape();
}

// ------------------------------------------------------------------ scale and invert
Color FrontPanel::srcColor(const std::string& key) const {
  if (const auto k = perNoteKey(key)) {
    constexpr uint32_t hues[] = {0x2CD4C0, 0x8FB8FF, 0xE79BD8, 0xA6DE7A, 0xF4A97A, 0xB7A5FF};
    return rgb(k->kind == 2 ? 0xF0D267 : hues[size_t(k->index + k->kind) % std::size(hues)]);
  }
  if (const SourceStyle* s = sourceStyle(key)) return rgb(s->color);
  if (key.rfind("macro:", 0) == 0) return th::copper;
  if (key.rfind("out:", 0) == 0) {
    const size_t slash = key.find('/', 4);
    if (const PatchModule* m = patch().find(key.substr(4, slash - 4)))
      if (const ModuleDef* d = findModule(m->type)) return th::category(d->category);
  }
  return th::mod;
}

std::wstring FrontPanel::sourceBadge(const std::string& key) const {
  if (const auto k = perNoteKey(key))
    return k->kind == 2 ? std::wstring(L"NPB") : (k->kind == 1 ? L"A" : L"N") + std::to_wstring(k->index);
  if (const SourceStyle* s = sourceStyle(key)) return s->badge;
  if (key.rfind("macro:", 0) == 0) return L"M" + std::to_wstring(std::atoi(key.c_str() + 6) + 1);
  if (key.rfind("out:", 0) == 0) {
    std::wstring badge;
    for (size_t i = 4; i < key.size() && key[i] != '/' && badge.size() < 4; ++i)
      if (std::isalnum(static_cast<unsigned char>(key[i])))
        badge += wchar_t(std::toupper(static_cast<unsigned char>(key[i])));
    if (!badge.empty()) return badge;
  }
  return L"MOD";
}

bool FrontPanel::sourceBipolar(const std::string& key) const {
  if (const auto k = perNoteKey(key)) {
    // The module's Range decides once the source is in the patch.
    const ModuleDef* d = findModule("io.pernote");
    if (d && k->kind != 2)
      for (const auto& m : patch().modules)
        if (m.type == d->type && patch().partOf(m) == playPart_ && keyOf({m.id, "out"}) == key)
          return m.param(*d, 2) > 0.5f;
    return k->centered();
  }
  if (const SourceStyle* s = sourceStyle(key)) return s->bipolar;
  if (key.rfind("out:", 0) != 0) return false;
  const size_t slash = key.find('/', 4);
  if (slash == std::string::npos) return false;
  const PatchModule* m = patch().find(key.substr(4, slash - 4));
  const ModuleDef* d = m ? findModule(m->type) : nullptr;
  if (!d || !isModulator(*d)) return false;
  // Modulators swing both ways unless the output says otherwise.
  const int o = d->outputIndex(key.substr(slash + 1));
  return o >= 0 && d->outputs[size_t(o)].kind == PortKind::Cv &&
         d->outputs[size_t(o)].name.find("Uni") == std::string::npos;
}

bool FrontPanel::linkAdjustable(const PlayLink& link) const {
  if (!link.cable) return true;
  const PatchModule* m = patch().find(link.to.module);
  const PortSpec* spec = endpointSpec(m ? findModule(m->type) : nullptr, link.to.port, true);
  return spec && spec->kind != PortKind::Audio;
}

float FrontPanel::linkGain(const PlayLink& link) const {
  if (link.cable) return endpointAmount(patch(), link.from, false);
  for (const auto& mod : patch().mods)
    if (mod.from == link.from && mod.to == link.to) return routeGain(patch(), mod);
  return 0.f;
}

void FrontPanel::setLinkAmount(const PlayLink& link, float effective) {
  const float gain = linkGain(link);
  if (std::fabs(gain) < 1e-3f) return;  // muted on the Patch page; nothing here can reach it
  const float amount = std::clamp(effective / gain, -1.f, 1.f);
  if (!link.cable) {
    Patch& p = engine().edit();
    const auto route = std::find_if(p.mods.begin(), p.mods.end(), [&](const ModRoute& mod) {
      return mod.from == link.from && mod.to == link.to;
    });
    if (route != p.mods.end() && route->depth != amount) {
      route->depth = amount;
      host.deferCommit();
    }
    return;
  }
  // A cable's amount lives on the input it plugs into (one cable per input).
  if (linkAdjustable(link)) engine().setPortAmount(link.to.module, link.to.port, true, amount);
}

bool FrontPanel::transferControl(uint64_t wid, Rect r, float& amount, float def, float limit, float live,
                                 bool bipolar, Color color, bool enabled) {
  limit = std::clamp(std::fabs(limit), 0.f, 1.f);
  const bool hov = ui.hit(wid, r) && enabled;
  bool changed = false;
  if (enabled) {
    if (ui.pressedOn(wid)) linkDragStart_ = amount;
    if (ui.isActive(wid) && ui.in.down) {
      const float dy = ui.dragStartY - ui.in.my;
      float v = std::clamp(linkDragStart_ + dy / (ui.in.shift ? 500.f : 90.f), -limit, limit);
      if (!ui.in.shift) {
        v = std::round(v * 100.f) / 100.f;
        if (std::fabs(v) < 0.02f) v = 0.f;  // a soft detent at zero
      }
      if (std::fabs(dy) > 1.f && v != amount) {
        amount = v;
        changed = true;
      }
    }
    if (hov && ui.in.dbl) {
      amount = def;
      changed = true;
    }
    if (hov && ui.in.ctrl && ui.in.wheel != 0) {
      amount = std::clamp(amount + ui.in.wheel * (ui.in.shift ? 0.005f : 0.05f), -limit, limit);
      ui.in.wheel = 0;
      changed = true;
    }
    if (hov || ui.isActive(wid)) ui.cursor = IDC_SIZENS;
  }

  // x is the source (left = 0, or -1 when it swings both ways), y what it adds: up raises
  // the control, down lowers it. The slope is the scale; a falling line is inverted.
  const bool active = ui.isActive(wid);
  const Color c = enabled ? color : th::faint;
  gfx.fillRound(r, 3, active ? mix(th::inset, color, 0.14f) : hov ? th::panelHi : th::inset);
  gfx.strokeRound(r, 3, active ? alpha(color, 0.9f) : hov ? alpha(color, 0.6f) : th::border);
  const bool expanded = r.h >= 72.f;
  const Rect in = expanded ? r.inset(8, 7) : r.inset(3.f, 2.5f);
  if (expanded) {
    for (int i = 1; i < 8; ++i) {
      const float x = in.x + in.w * float(i) / 8.f;
      gfx.line(x, in.y, x, in.b(), th::grid);
    }
    gfx.line(in.x, in.y, in.r(), in.y, th::grid);
    gfx.line(in.x, in.b(), in.r(), in.b(), th::grid);
  }
  const float mid = in.cy(), half = in.h * 0.5f;
  gfx.line(in.x, mid, in.r(), mid, alpha(th::faint, 0.6f), 1.f);
  if (in.h >= 30.f) {  // guides at +/-50%, so the amount reads without the number
    gfx.line(in.x, mid - half * 0.5f, in.r(), mid - half * 0.5f, alpha(th::faint, 0.22f), 1.f, gfx.dashed());
    gfx.line(in.x, mid + half * 0.5f, in.r(), mid + half * 0.5f, alpha(th::faint, 0.22f), 1.f, gfx.dashed());
  }
  if (bipolar) gfx.line(in.cx(), in.y, in.cx(), in.b(), alpha(th::faint, 0.35f), 1.f);
  const float a = std::clamp(amount, -1.f, 1.f);
  const D2D1_POINT_2F start{in.x, bipolar ? mid + a * half : mid}, end{in.r(), mid - a * half};
  if (bipolar) {
    const D2D1_POINT_2F left[3] = {{in.x, mid}, start, {in.cx(), mid}};
    const D2D1_POINT_2F right[3] = {{in.cx(), mid}, end, {in.r(), mid}};
    gfx.fillPolygon(left, 3, alpha(c, 0.24f));
    gfx.fillPolygon(right, 3, alpha(c, 0.24f));
  } else {
    const D2D1_POINT_2F area[3] = {start, end, {in.r(), mid}};
    gfx.fillPolygon(area, 3, alpha(c, 0.24f));
  }
  gfx.line(start.x, start.y, end.x, end.y, c, in.h >= 30.f ? 2.f : 1.6f, gfx.roundCap());
  if (enabled && std::isfinite(live)) {
    const float v = bipolar ? std::clamp(live, -1.f, 1.f) : std::clamp(live, 0.f, 1.f);
    const float px = bipolar ? in.cx() + v * in.w * 0.5f : in.x + v * in.w;
    const float py = mid - a * v * half;
    if (expanded) {
      gfx.line(px, in.y, px, in.b(), alpha(c, 0.55f));
      gfx.line(in.x, py, px, py, alpha(c, 0.55f), 1.f, gfx.dashed());
      gfx.fillCircle(px, py, 7, alpha(c, 0.35f));
    }
    gfx.fillCircle(px, py, expanded ? 4.f : 3.f, th::text);
  }
  return changed;
}

Rect FrontPanel::drawLinkControls(const PlayLink& link, Rect row, bool card, uint64_t site) {
  const std::string key = keyOf(link.from);
  const std::string shown = displayKey(link);
  const Color color = srcColor(shown);
  const uint64_t salt = hs(link.from.module + "/" + link.from.port + ">" + link.to.module + "/" + link.to.port) ^
                        (site * 0x9E3779B97F4A7C15ull);
  const float gain = linkGain(link);
  const bool muted = std::fabs(gain) < 1e-3f;
  const bool adjustable = linkAdjustable(link) && !muted;
  bool lit = false;

  Rect plot = row;
  Rect depth;
  if (card) {
    row = cutTop(plot, 40, 5);
    Rect controls = cutRight(row, 62, 3);
    depth = cutTop(controls, 20);
    row = Rect{row.x, controls.y, controls.r() - row.x, controls.h};
  }
  const Rect remove = cutRight(row, card ? 23.f : 16.f, 1);
  const uint64_t removeId = id("link-remove", salt);
  const bool removeHot = ui.hit(removeId, remove);
  ui.pressedOn(removeId);
  if (removeHot) {
    gfx.fillRound(remove.inset(0, std::max(0.f, (remove.h - 16.f) * 0.5f)), 3, alpha(th::bad, 0.18f));
    ui.cursor = IDC_HAND;
    ui.tooltip(link.cable ? L"Unplug this cable" : L"Remove this modulation");
    lit = true;
  }
  drawCrossGlyph(gfx, remove, removeHot ? th::bad : th::faint);
  const bool removeClicked = ui.clickedOn(removeId);

  const Rect invert = cutRight(row, card ? 24.f : 18.f, 2);
  const uint64_t invertId = id("link-invert", salt);
  const bool invertHot = ui.hit(invertId, invert) && adjustable;
  if (adjustable) ui.pressedOn(invertId);
  const bool inverted = link.effective < 0;
  if (invertHot) {
    gfx.fillRound(invert.inset(0, std::max(0.f, (invert.h - 18.f) * 0.5f)), 3, alpha(color, 0.2f));
    ui.cursor = IDC_HAND;
    ui.tooltip(inverted ? L"Inverted: the control falls as the source rises. Click to flip back."
                        : L"Invert: make the control fall as the source rises");
    lit = true;
  }
  drawInvertGlyph(gfx, invert, !adjustable ? th::ghost : inverted ? color : invertHot ? th::text : th::faint);

  const Rect footer = card ? cutBottom(plot, 18, 4) : Rect{};
  const Rect graph = card ? plot : cutRight(row, 72, 3).inset(0, 2);
  float amount = link.effective;
  const PatchModule* source = patch().find(link.from.module);
  const float live = sourceValue(key, source ? patch().partOf(*source) : playPart_);
  const uint64_t graphId = id("link-graph", salt);
  // A reset puts the route back at its starting depth, or the cable's input at full.
  const float reset = (link.cable ? 1.f : kRouteDefault) * gain;
  const bool changed =
      transferControl(graphId, graph, amount, reset, gain, live, sourceBipolar(key), color, adjustable);
  if (adjustable && (ui.isHot(graphId) || ui.isActive(graphId))) {
    lit = true;
    ui.tooltip(std::wstring(amount < 0 ? L"Inverted, " : L"Scale ") + fmt(L"%+.0f%%", amount * 100) +
               L"  ·  Drag up/down (Shift fine)  ·  Double-click resets");
  } else if (!adjustable && ui.isHot(graphId)) {
    ui.tooltip(muted ? L"Muted: an amount on the Patch page is at 0%" : L"Audio cables pass at full level");
  }

  const Rect number = card ? depth : cutRight(row, 36, 2);
  gfx.text(fmt(L"%+.0f%%", amount * 100), number, card ? Font::Big : Font::MonoSmall,
           card || inverted ? color : th::dim, HA::R);
  if (card) {
    const std::wstring input = link.via ? L"Via " + W(link.from.module) : L"Input";
    const std::wstring signal = std::isfinite(live) ? fmt(L"  %+.1f%%", live * 100) : L"  -";
    gfx.text(input + signal, Rect{footer.x, footer.y, footer.w * 0.6f, footer.h}, Font::Small, th::dim);
    gfx.text(std::isfinite(live) ? fmt(L"Out  %+.1f%%", live * amount * 100) : L"Out  -",
             footer, Font::MonoBold, color, HA::R);
  }

  if (lit) {
    hiSourceNext_ = shown;
    hiLinkToNext_ = link.to;
  }
  if (changed) setLinkAmount(link, amount);
  if (ui.clickedOn(invertId) && adjustable) setLinkAmount(link, -link.effective);
  if (removeClicked) removePlayLink(link);
  return card ? Rect{row.x, depth.y, row.w, row.h + depth.h} : row;
}

std::wstring FrontPanel::linkTargetLabel(const PlayLink& link, std::wstring* module) const {
  const PatchModule* dst = patch().find(link.to.module);
  const ModuleDef* d = dst ? findModule(dst->type) : nullptr;
  if (!d) return W(link.to.port);
  const PortSpec* port = link.cable ? endpointSpec(d, link.to.port, true) : nullptr;
  const int index = link.cable ? (port ? port->paramIndex : -1) : d->paramIndex(link.to.port);
  if (module) {
    // The card's title, or its id when two cards in the part share a title.
    int same = 0;
    for (const auto& m : patch().modules)
      if (m.type == dst->type && patch().partOf(m) == patch().partOf(*dst)) ++same;
    *module = same > 1 ? W(dst->id) : W(d->name);
  }
  if (index >= 0) return W(d->params[size_t(index)].name);
  return W(port ? port->name : link.to.port);
}

bool FrontPanel::linkTargetAnchor(const PlayLink& link, Anchor& out) const {
  const PatchModule* dst = patch().find(link.to.module);
  const ModuleDef* d = dst ? findModule(dst->type) : nullptr;
  if (!d) return false;
  std::string param;
  if (!link.cable) {
    param = link.to.port;
  } else if (const PortSpec* port = endpointSpec(d, link.to.port, true)) {
    if (port->paramIndex >= 0) {
      param = d->params[size_t(port->paramIndex)].key;
    } else {
      // An input with its own amount knob (an envelope's "vel" and its "velAmt").
      for (const auto& spec : d->params)
        if (knobParam(spec) && spec.key.size() > port->key.size() && spec.key.rfind(port->key, 0) == 0) {
          param = spec.key;
          break;
        }
    }
  }
  if (!param.empty()) {
    const auto knob = knobAnchors_.find(link.to.module + "/" + param);
    if (knob != knobAnchors_.end()) {
      out = knob->second;
      return true;
    }
  }
  const auto card = cardAnchors_.find(link.to.module);
  if (card == cardAnchors_.end()) return false;
  out = card->second;
  return true;
}

void FrontPanel::drawPlayLinkOverlay(Rect area) {
  const std::string key = !hiSource_.empty() ? hiSource_ : armed_;
  const bool fromTarget = key.empty() && !hiTarget_.module.empty();
  const std::vector<PlayLink> links = !key.empty() ? playReach(key)
                                      : fromTarget  ? playLinks(hiTarget_)
                                                    : std::vector<PlayLink>{};
  if (links.empty()) return;
  // Off-screen ends pin to the edge of the area they scroll in, with an arrow.
  const auto pin = [](Anchor& a) {
    if (a.clip.h <= 0) return 0;
    if (a.y < a.clip.y + 6) {
      a.y = a.clip.y + 6;
      a.r = 0;
      return -1;
    }
    if (a.y > a.clip.b() - 6) {
      a.y = a.clip.b() - 6;
      a.r = 0;
      return 1;
    }
    return 0;
  };
  gfx.pushClip(area);
  const float phase = float(std::fmod(ui.time * 0.8, 1.0));
  for (size_t i = 0; i < links.size(); ++i) {
    const PlayLink& link = links[i];
    if (!fromTarget && i + 1 < links.size() && links[i + 1].via > link.via) continue;  // a utility on the way
    std::string sourceKey = fromTarget ? displayKey(link) : key;
    if (fromTarget && sourceAnchors_.count(sourceKey) == 0 && macroAnchors_.count(sourceKey) == 0)
      sourceKey = keyOf(link.from);
    const bool macro = sourceKey.rfind("macro:", 0) == 0;
    const bool strip = macro && (hiFromStrip_ || sourceAnchors_.count(sourceKey) == 0);
    const auto& anchors = strip ? macroAnchors_ : sourceAnchors_;
    const auto found = anchors.find(sourceKey);
    Anchor s, t;
    if (found == anchors.end() || !linkTargetAnchor(link, t)) continue;
    s = found->second;
    pin(s);
    const int edge = pin(t);
    const Color c = srcColor(sourceKey);
    const bool emphasis = fromTarget || link.to == hiLinkTo_;

    const D2D1_POINT_2F p0{s.x, strip ? s.y - s.r : s.y};
    const float reach = std::clamp(std::hypot(t.x - p0.x, t.y - p0.y) * 0.42f, 28.f, 180.f);
    const D2D1_POINT_2F c1 = strip ? D2D1_POINT_2F{p0.x, p0.y - reach} : D2D1_POINT_2F{p0.x + reach, p0.y};
    // Arrive on the knob's ring from the side the line comes from.
    const float angle = std::atan2(c1.y - t.y, c1.x - t.x);
    const D2D1_POINT_2F end{t.x + std::cos(angle) * t.r, t.y + std::sin(angle) * t.r};
    const D2D1_POINT_2F c2{end.x + std::cos(angle) * reach * 0.8f, end.y + std::sin(angle) * reach * 0.8f};
    gfx.bezier(p0, c1, c2, end, alpha(c, emphasis ? 0.22f : 0.12f), emphasis ? 7.f : 5.f);
    // Through a utility: dashed, since an attenuverter or slew shapes it on the way.
    gfx.bezier(p0, c1, c2, end, alpha(c, emphasis ? 0.9f : 0.6f), emphasis ? 1.8f : 1.3f,
               link.via > 0 ? gfx.dashed() : nullptr);
    gfx.bezier(p0, c1, c2, end, mix(c, th::text, 0.4f), emphasis ? 2.6f : 2.f, gfx.flow(phase));
    gfx.fillCircle(p0.x, p0.y, 3.f, c);
    if (t.r > 0) {
      gfx.strokeCircle(t.x, t.y, t.r + 1.5f, alpha(c, 0.95f), 1.6f);
    } else {
      gfx.fillCircle(end.x, end.y, 3.f, c);
      if (edge != 0) {
        const float dir = float(edge);
        const D2D1_POINT_2F arrow[3] = {
            {end.x - 5.f, end.y - dir * 2.f}, {end.x + 5.f, end.y - dir * 2.f}, {end.x, end.y + dir * 5.f}};
        gfx.fillPolygon(arrow, 3, c);
      }
    }
  }
  gfx.popClip();
}

// ------------------------------------------------------------------ Play sources
void FrontPanel::drawPlaySources(Rect r) {
  r = r.inset(8, 4);
  const float listWidth = std::clamp(r.w * 0.30f, 164.f, 224.f);
  Rect rail = cutLeft(r, listWidth, 10);
  gfx.line(rail.r() + 3, r.y, rail.r() + 3, r.b(), th::border);
  const uint64_t lfoId = id("play-add-lfo");
  if (ui.button(lfoId, cutBottom(rail, 24, 8), L"+ Add LFO")) addPlayLfo();
  if (ui.isHot(lfoId)) ui.tooltip(L"Add an LFO to this part and select it for assignment");
  if (rail.h <= 0 || r.w < 200.f) return;

  std::array<std::vector<Src>, 4> groups;  // as in `titles` below
  const Patch& p = patch();
  for (auto& source : sources()) {
    if (perNoteKey(source.key)) {
      groups[1].push_back(std::move(source));
    } else if (isExpressionSource(source.key)) {
      groups[0].push_back(std::move(source));
    } else if (source.key.rfind("macro:", 0) == 0) {
      groups[3].push_back(std::move(source));
    } else {
      const size_t slash = source.key.find('/', 4);
      const PatchModule* m = p.find(source.key.substr(4, slash - 4));
      if (m && p.partOf(*m) == playPart_) groups[2].push_back(std::move(source));
    }
  }
  // The expressive inputs first; the note's own wiring (pitch, gate) last.
  constexpr std::string_view firstInputs[] = {"note:vel", "note:press", "ctl:mod", "note:timbre", "ctl:expr"};
  const auto wiring = [](const std::string& key) { return key == "note:pitch" || key == "note:gate"; };
  auto priority = [&](const Src& src) {
    if (wiring(src.key)) return std::ptrdiff_t(100);
    return std::find(std::begin(firstInputs), std::end(firstInputs), src.key) - std::begin(firstInputs);
  };
  std::stable_sort(groups[0].begin(), groups[0].end(), [&](const Src& a, const Src& b) {
    return priority(a) < priority(b);
  });
  std::stable_sort(groups[2].begin(), groups[2].end(), [&](const Src& a, const Src& b) {
    auto rank = [&](const Src& src) { return src.group == L"Modulation" ? 0 : (src.group == L"Envelopes" ? 1 : 2); };
    return rank(a) < rank(b);
  });

  // A utility that feeds other links has its own graph but is not a final destination.
  const auto destinationCount = [](const std::vector<PlayLink>& links) {
    size_t count = 0;
    for (size_t i = 0; i < links.size(); ++i)
      if (i + 1 == links.size() || links[i + 1].via <= links[i].via) ++count;
    return count;
  };

  // Keep routed controls ahead of unused sources within each group.
  std::map<std::string, std::vector<PlayLink>> destinations;
  for (auto& list : groups) {
    for (const auto& src : list) destinations[src.key] = playReach(src.key);
    std::stable_partition(list.begin(), list.end(), [&](const Src& src) {
      return !destinations[src.key].empty() && !wiring(src.key);
    });
  }

  // Keep the selected graphs visible after assignment ends.
  std::string next = playRevealSource_.empty() ? playSource_ : playRevealSource_;
  if (!destinations.count(next))
    next = destinations.at("note:press").empty() ? groups[0].front().key : "note:press";
  const auto selectSource = [&](const std::string& key) {
    if (playSource_ == key) return;
    playSource_ = key;
    inputTrace_ = {};
    playRoutesScroll_ = 0;
  };
  selectSource(next);
  // The sources that reach the control under the pointer.
  std::set<std::string> lit;
  if (!hiTarget_.module.empty())
    for (const auto& link : playLinks(hiTarget_)) {
      lit.insert(keyOf(link.from));
      lit.insert(displayKey(link));
    }

  constexpr const wchar_t* titles[] = {L"MIDI INPUTS", L"PER-NOTE MIDI 2.0", L"MODULATORS", L"MACROS"};

  gfx.pushClip(rail);
  ui.setHitClip(rail);
  Rect body = rail;
  body.w -= 7;
  body.y -= playSourcesScroll_;
  for (size_t group = 0; group < groups.size(); ++group) {
    gfx.text(titles[group], cutTop(body, 23), Font::Header, th::dim);
    for (const auto& src : groups[group]) {
      const auto& key = src.key;
      const auto& links = destinations[key];
      const size_t moves = destinationCount(links);
      const Color color = srcColor(key);
      Rect row = cutTop(body, 31, 3);
      sourceAnchors_[key] = Anchor{row.r() - 2.f, row.cy(), 0.f, rail};
      if (key == playRevealSource_) {
        if (row.y < rail.y || row.b() > rail.b()) playSourcesScroll_ += row.y - rail.y;
        playRevealSource_.clear();
      }
      if (row.b() <= rail.y || row.y >= rail.b()) continue;
      const uint64_t srcId = id("play-source", hs(key));
      const bool hov = ui.hit(srcId, row);
      ui.pressedOn(srcId);
      if (ui.clickedOn(srcId)) {
        selectSource(key);
        if (armed_ == key) escape();
        else armAssignment(key);
      }
      const bool selected = playSource_ == key;
      const bool glow = hov || hiSource_ == key || lit.count(key);
      const bool bright = selected || glow || moves;
      gfx.fillRound(row, 4, selected ? alpha(color, 0.16f) : glow ? th::panelHi : th::inset);
      gfx.strokeRound(row, 4, selected ? color : glow ? alpha(color, 0.7f) : th::border);
      Rect label = row.inset(6, 0);
      const Rect badge = cutLeft(label, 29, 6).inset(0, 7);
      gfx.fillRound(badge, 3, alpha(color, bright ? 0.25f : 0.1f));
      gfx.text(sourceBadge(key), badge, Font::Tiny, bright ? th::text : th::dim, HA::C);
      if (moves) gfx.text(std::to_wstring(moves), cutRight(label, 16), Font::MonoBold, color, HA::R);
      gfx.text(src.label, label, Font::Label, bright ? th::text : th::dim);
      const float live = sourceValue(key, playPart_);
      const Rect meter{row.x + 5, row.b() - 4, row.w - 10, 2};
      gfx.fill(meter, th::border);
      if (std::isfinite(live)) {
        const bool bipolar = sourceBipolar(key);
        const float v = std::clamp(key == "note:pitch" ? live / 4.f : live, bipolar ? -1.f : 0.f, 1.f);
        const float w = v * meter.w * (bipolar ? 0.5f : 1.f);
        gfx.fill(Rect{(bipolar ? meter.cx() : meter.x) + std::min(0.f, w), meter.y, std::fabs(w), meter.h}, color);
      }
      if (hov) {
        hiSourceNext_ = key;
        ui.cursor = IDC_HAND;
        ui.tooltip(src.label + (group == 1 && !perNoteReceived(key) ? L"  ·  Not received yet" : L"") +
                   (armed_ == key ? L"  ·  Click to finish" : L"  ·  Click to view and assign"));
      }
    }
    if (group == 1) {
      const Rect add = cutTop(body, 22, 3);
      const uint64_t addId = id("play-add-pernote");
      if (add.b() > rail.y && add.y < rail.b()) {
        if (ui.button(addId, add, L"+ Add controller\x2026")) perNoteMenu(add);
        if (ui.isHot(addId)) ui.tooltip(L"List a per-note controller before your keyboard sends it");
      }
    }
    cutTop(body, 8);
  }
  ui.clearHitClip();
  gfx.popClip();
  scrollArea(ui, rail, rail.h - body.h, playSourcesScroll_);

  const auto& links = destinations.at(playSource_);
  const float live = sourceValue(playSource_, playPart_);
  drawSourceTrace(cutTop(r, std::clamp(r.h * 0.2f, 94.f, 178.f), 8), live);
  Rect heading = cutTop(r, 22, 5);
  gfx.text(L"DESTINATIONS", cutLeft(heading, 94), Font::Header, th::dim);
  gfx.text(std::to_wstring(destinationCount(links)), cutLeft(heading, 25), Font::MonoBold, srcColor(playSource_));
  if (!links.empty()) gfx.text(L"Drag vertically for depth", heading, Font::Small, th::dim, HA::R);
  sourceAnchors_[playSource_] = Anchor{r.r(), heading.cy(), 0, heading};
  drawDestinations(r, links);
}

void FrontPanel::drawSourceTrace(Rect r, float live) {
  const Color color = srcColor(playSource_);
  const bool bipolar = sourceBipolar(playSource_);
  const bool pitch = playSource_ == "note:pitch";
  // A per-note controller at rest looks the same as one that never arrives: say which it is.
  const bool unheard = perNoteKey(playSource_) && !perNoteReceived(playSource_);
  const bool available = std::isfinite(live) && !unheard;
  gfx.fillRound(r, 5, th::inset);
  gfx.strokeRound(r, 5, alpha(color, 0.45f));
  Rect body = r.inset(10, 7);
  Rect title = cutTop(body, 24, 5);
  const bool armed = armed_ == playSource_;
  if (ui.button(id("route-assign", hs(playSource_)), cutRight(title, 72, 6), armed ? L"Done" : L"+ Assign", armed)) {
    if (armed) escape();
    else armAssignment(playSource_);
  }
  const std::wstring value = !available ? L"--" : pitch ? fmt(L"%+.2f oct", live) : fmt(L"%.1f%%", live * 100);
  gfx.text(value, cutRight(title, pitch ? 72.f : 56.f, 4), Font::MonoBold, color, HA::R);
  const std::wstring label = sourceLabel(playSource_);
  gfx.text(label, title, gfx.textWidth(label, Font::Title) <= title.w ? Font::Title : Font::Bold, color);
  const Rect plot = body.inset(0, 3);
  const float base = bipolar ? plot.cy() : plot.b();
  for (int i = 1; i < 8; ++i) {
    const float x = plot.x + plot.w * float(i) / 8.f;
    gfx.line(x, plot.y, x, plot.b(), th::grid);
  }
  gfx.line(plot.x, base, plot.r(), base, th::borderHi);
  if (!available) {
    gfx.text(unheard ? L"Not received yet" : L"Assign to a knob to start monitoring", plot, Font::Label, th::dim, HA::C);
    return;
  }
  History& h = inputTrace_;
  h.v[h.at] = live;
  h.at = (h.at + 1) % h.v.size();
  h.seen = std::min(h.seen + 1, int(h.v.size()));
  std::array<D2D1_POINT_2F, std::tuple_size_v<decltype(h.v)>> points;
  for (int i = 0; i < h.seen; ++i) {
    const size_t age = size_t(h.seen - 1 - i);
    const float sample = h.v[(h.at + h.v.size() - 1 - age) % h.v.size()];
    const float v = std::clamp(pitch ? sample / 4.f : sample, bipolar ? -1.f : 0.f, 1.f);
    const float x = plot.r() - plot.w * float(age) / float(h.v.size() - 1);
    points[size_t(i)] = {x, base - v * (base - plot.y)};
  }
  if (h.seen > 1) gfx.polyline(points.data(), size_t(h.seen), color, 1.8f);
  const auto last = points[size_t(h.seen - 1)];
  gfx.fillCircle(last.x, last.y, 5.f, alpha(color, 0.28f));
  gfx.fillCircle(last.x, last.y, 2.8f, color);
  if (plot.contains(ui.in.mx, ui.in.my)) ui.tooltip(L"Recent source level for this part's focus voice");
}

void FrontPanel::drawDestinations(Rect r, const std::vector<PlayLink>& links) {
  const Color color = srcColor(playSource_);
  if (links.empty()) {
    gfx.fillRound(r, 5, th::inset);
    gfx.text(L"No destinations yet", Rect{r.x, r.cy() - 30, r.w, 22}, Font::Title, th::dim, HA::C);
    gfx.text(armed_.empty() ? L"Use + Assign, then click a knob or fader." : L"Click a knob or fader to add a route.",
             Rect{r.x, r.cy(), r.w, 22}, Font::Normal, th::dim, HA::C);
    return;
  }

  constexpr float gap = 8.f;
  const int cols = std::min(int(links.size()), std::max(1, int((r.w - 6 + gap) / 198.f)));
  const int rows = (int(links.size()) + cols - 1) / cols;
  const float width = (r.w - 6 + gap) / float(cols) - gap;
  const float height = std::clamp((r.h + gap) / float(rows) - gap, 168.f, 300.f);
  const float content = (height + gap) * float(rows) - gap;
  playRoutesScroll_ = std::min(playRoutesScroll_, std::max(0.f, content - r.h));

  gfx.pushClip(r);
  ui.setHitClip(r);
  for (size_t i = 0; i < links.size(); ++i) {
    const auto& link = links[i];
    const Rect card{r.x + float(i % cols) * (width + gap),
                    r.y + float(i / cols) * (height + gap) - playRoutesScroll_, width, height};
    if (card.b() <= r.y || card.y >= r.b()) continue;
    const bool selected = hiSource_ == playSource_ && hiLinkTo_ == link.to;
    gfx.fillRound(card, 5, selected ? mix(th::panelHi, color, 0.09f) : th::panelHi);
    gfx.strokeRound(card, 5, selected ? color : th::border);
    const Rect labelArea = drawLinkControls(link, card.inset(8, 7), true, hs("sources:" + playSource_));
    const PatchModule* dst = patch().find(link.to.module);
    const ModuleDef* d = dst ? findModule(dst->type) : nullptr;
    std::wstring module;
    // Keep the utility visible alongside its downstream controls.
    const bool hub = i + 1 < links.size() && links[i + 1].via > link.via;
    std::wstring name = linkTargetLabel(link, &module);
    if (hub) name = L"Through " + W(link.to.module);
    const uint64_t salt = hs(link.from.module + "/" + link.from.port + ">" + link.to.module + "/" + link.to.port);
    const uint64_t destId = id("play-reveal-target", salt);
    const PortSpec* port = link.cable && d ? endpointSpec(d, link.to.port, true) : nullptr;
    const int index = !d ? -1 : link.cable ? (port ? port->paramIndex : -1) : d->paramIndex(link.to.port);
    const bool canReveal = d && index >= 0 && (d->category != "I/O" || isEffect(*d) || d->type == "io.voice");
    const bool hov = ui.hit(destId, labelArea);
    ui.pressedOn(destId);
    if (hov) {
      hiSourceNext_ = playSource_;
      hiLinkToNext_ = link.to;
      gfx.fillRound(labelArea, 3, th::panelHi);
      if (canReveal) ui.cursor = IDC_HAND;
      ui.tooltip(module + L" · " + name + (canReveal ? L"  ·  Click to show it" : L""));
    }
    if (canReveal && ui.clickedOn(destId)) {
      escape();
      revealPlayTarget({link.to.module, d->params[size_t(index)].key});
      if (!link.cable) playEditSource_ = link.from;
    }
    const Rect text = labelArea.inset(2, 0);
    gfx.text(name, Rect{text.x, text.y, text.w, 18}, Font::Bold, th::text);
    gfx.text(module, Rect{text.x, text.y + 18, text.w, 15}, Font::Small, th::dim);
  }
  ui.clearHitClip();
  gfx.popClip();
  scrollArea(ui, r, content, playRoutesScroll_);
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
      if (link.scales) return false;  // feeds an input this knob scales; a route is separate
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
      const int added = addRoute(armed_, target.module, spec.key, kRouteDefault, scope);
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
  const float rad = envelope ? kEnvelopeKnobRadius : kPlayKnobRadius;
  const float cx = cell.cx(), cy = cell.y + (envelope ? kEnvelopeKnobY : kPlayKnobY);
  const Color baseColor = envelope ? th::category(d.category) : th::glass;
  float value = engine().param(m.id, spec.key);
  float norm = spec.toNorm(value);
  auto links = playLinks(target);
  knobAnchors_[m.id + "/" + spec.key] = Anchor{cx, cy, rad + 4.f, playClip_};
  const auto activeLink = [&](const PlayLink& link) {
    if (link.scales) return false;
    return playDetails_ == target && !playEditSource_.module.empty() ? link.from == playEditSource_
        : !armed_.empty() && playSourceMatches(link.from, armed_);
  };
  const bool editKnob = playDetails_ == target && !playEditSource_.module.empty();
  const bool canAssign = spec.modulatable && !armed_.empty();

  // A source lit elsewhere on the page (pointed at, or being assigned) haloes what it moves.
  const std::string& litKey = !hiSource_.empty() ? hiSource_ : armed_;
  const auto litBy = [&](const PlayLink& link) {
    return !litKey.empty() && (playSourceMatches(link.from, litKey) || displayKey(link) == litKey);
  };
  // A source reached through a utility wears its source's badge, marked with "›".
  const auto badgeOf = [&](const PlayLink& link) {
    const std::string shown = displayKey(link);
    return (link.effective < 0 ? std::wstring(L"\x2212") : std::wstring()) + sourceBadge(shown) +
           (shown != keyOf(link.from) ? L"\x203A" : L"");
  };
  if (std::any_of(links.begin(), links.end(), litBy)) {
    const Color c = srcColor(litKey);
    gfx.fillCircle(cx, cy, rad + 7.f, alpha(c, 0.12f));
    gfx.strokeCircle(cx, cy, rad + 7.f, alpha(c, 0.7f), 1.4f);
  }

  const Rect hit{cx - rad - 3, cy - rad - 3, 2 * rad + 6, 2 * rad + 6};
  if (dragPlayRoute(wid, hit, target, spec, links)) {
    const bool hov = ui.isHot(wid);
    const Color color = srcColor(editKnob ? keyOf(playEditSource_) : armed_);
    gfx.fillCircle(cx, cy, rad, hov ? th::panelHi : th::inset);
    gfx.arc(cx, cy, rad - 2, kA0, kA1, th::ghost, 3);
    gfx.arc(cx, cy, rad - 2, kA0, kA0 + (kA1 - kA0) * norm, baseColor, 2);
    gfx.strokeCircle(cx, cy, rad + 7, alpha(color, hov || editKnob ? 0.8f : 0.35f));
  } else {
    const auto drag = envelope ? KnobDrag::Envelope : KnobDrag::Standard;
    if (ui.knob(wid, cx, cy, rad, norm, spec.toNorm(spec.def), baseColor, false, ui.in.ctrl, drag)) {
      value = spec.fromNorm(norm);
      inst.setParam(m.id, spec.key, value);
    }
  }

  if (!links.empty()) {
    // One ring, a segment per source in its own colour. Amounts stack clockwise from the
    // knob's value; inverted ones stack anticlockwise.
    const float ring = rad + 4.f;
    const bool focused = std::any_of(links.begin(), links.end(), activeLink);
    gfx.arc(cx, cy, ring, kA0, kA1, alpha(th::ghost, 0.7f), 2.5f);
    float up = norm, down = norm;
    for (const auto& link : links) {
      if (link.scales) continue;  // it scales an input; it doesn't add to this value
      const bool faded = (!litKey.empty() && !litBy(link)) || (focused && !activeLink(link));
      const Color c = alpha(srcColor(displayKey(link)), faded ? 0.3f : 1.f);
      if (link.effective >= 0) {
        knobArc(gfx, cx, cy, ring, up, up + link.effective, c, 2.5f);
        up += link.effective;
      } else {
        knobArc(gfx, cx, cy, ring, down + link.effective, down, c, 2.5f);
        down += link.effective;
      }
    }
    const float live = engine().paramModulated(m.id, index);
    if (std::isfinite(live)) {
      const float a = kA0 + (kA1 - kA0) * std::clamp(live, 0.f, 1.f);
      gfx.fillCircle(cx + std::cos(a) * ring, cy + std::sin(a) * ring, 2.8f, th::text);
    }
    const auto selected = std::find_if(links.begin(), links.end(), activeLink);
    if (playDragTarget_ == target && ui.isActive(wid) && ui.in.down && selected != links.end() && !selected->cable)
      gfx.text(fmt(L"%+.0f%%", selected->depth * 100), {cx - 25, cy - 9, 50, 18}, Font::MonoSmall, th::text, HA::C);

    // Badges: which sources move this knob. Click one to scale or invert it.
    std::vector<float> widths;
    for (const auto& link : links) widths.push_back(std::max(18.f, gfx.textWidth(badgeOf(link), Font::Tiny) + 7.f));
    const float room = cell.w - 4.f;
    size_t fit = 0;
    float total = 0;
    for (size_t i = 0; i < widths.size(); ++i) {
      const float more = i + 1 < widths.size() ? 20.f : 0.f;  // leave room for "+n"
      if (total + widths[i] + (i ? 2.f : 0.f) + more > room && i > 0) break;
      total += widths[i] + (i ? 2.f : 0.f);
      fit = i + 1;
    }
    const bool overflow = fit < links.size();
    if (overflow) total += 20.f;
    float x = cx - total * 0.5f;
    const float y = cell.b() - kPlayBadgeH - 2.f;
    const bool open = playDetails_ == target;
    for (size_t i = 0; i < fit; ++i) {
      const PlayLink& link = links[i];
      const std::string key = displayKey(link);
      const Color c = srcColor(key);
      const Rect pill{x, y, widths[i], kPlayBadgeH};
      x += widths[i] + 2.f;
      const uint64_t badgeId =
          id("play-badge", salt ^ hs(link.from.module + "/" + link.from.port + ">" + link.to.port));
      const bool hov = ui.hit(badgeId, pill);
      ui.pressedOn(badgeId);
      const bool chosen = open && (link.cable ? false : link.from == playEditSource_);
      gfx.fillRound(pill, 3, alpha(c, hov || chosen ? 0.5f : litBy(link) ? 0.4f : 0.22f));
      if (hov || chosen) gfx.strokeRound(pill, 3, c);
      if (link.scales) {
        gfx.fillRound(pill, 3, th::panelHi);  // an input it scales: outlined, not filled
        gfx.strokeRound(pill, 3, alpha(c, hov || chosen ? 1.f : 0.7f));
      }
      gfx.text(badgeOf(link), pill, Font::Tiny, th::text, HA::C);
      if (hov) {
        hiSourceNext_ = key;
        hiLinkToNext_ = link.to;
        ui.cursor = IDC_HAND;
        std::wstring tip = playSourceLabel(link.from);
        if (key != keyOf(link.from)) tip = sourceLabel(key) + L" through " + tip;
        if (link.scales) tip += L" into " + linkTargetLabel(link) + L", which this knob scales";
        ui.tooltip(tip + fmt(L"  %+.0f%%", link.effective * 100) + (link.effective < 0 ? L" (inverted)" : L"") +
                   L"  ·  Click to scale or invert");
      }
      if (ui.clickedOn(badgeId)) {
        const bool close = open && (link.cable ? playEditSource_.module.empty() : link.from == playEditSource_);
        escape();
        playDetails_ = close ? PortRef{} : target;
        if (!close && !link.cable) playEditSource_ = link.from;
      }
    }
    if (overflow) {
      const Rect pill{x, y, 18.f, kPlayBadgeH};
      const uint64_t moreId = id("play-badge-more", salt);
      const bool hov = ui.hit(moreId, pill);
      ui.pressedOn(moreId);
      gfx.fillRound(pill, 3, hov ? th::borderHi : th::ghost);
      gfx.text(L"+" + std::to_wstring(links.size() - fit), pill, Font::Tiny, th::text, HA::C);
      if (hov) {
        ui.cursor = IDC_HAND;
        ui.tooltip(L"Show every source on this control");
      }
      if (ui.clickedOn(moreId)) {
        escape();
        playDetails_ = open ? PortRef{} : target;
      }
    }
    if (ui.isHot(wid)) hiTargetNext_ = target;
    if (ui.rightClickedOn(wid)) {
      const bool close = open;
      escape();
      playDetails_ = close ? PortRef{} : target;
      if (!close && !links.front().cable) playEditSource_ = links.front().from;
    }
  }
  const std::wstring scope = m.type == "io.final" ? playTargetScope(m, spec.key) : L"";
  if (envelope) {
    drawEnvelopeKnobLabel(d, spec, cell, wid, value);
  } else {
    const std::wstring label = scope.size() == 6 && scope.rfind(L"Part ", 0) == 0 ?
        W(spec.name) + L" · P" + scope.substr(5) : W(spec.name);
    gfx.text(label, {cell.x, cell.y + 38, cell.w, 12}, Font::Small, th::text, HA::C);
    gfx.text(paramText(d, spec, value), {cell.x, cell.y + 50, cell.w, 11}, Font::Tiny, th::dim, HA::C);
  }
  if (ui.isHot(wid)) {
    const wchar_t* action = editKnob || canAssign ? L" · Drag for depth" :
        envelope ? L" · Shift-drag for fine · Double-click to reset" : L" · Double-click to reset";
    const std::wstring scopedName = scope.empty() ? W(spec.name) : W(spec.name) + L" · " + scope;
    std::wstring tip = scopedName + L" · " + paramText(d, spec, value) + action;
    if (!links.empty()) tip += L" · Right-click to scale or invert its modulation";
    ui.tooltip(tip);
  }
}

float FrontPanel::playRouteDetailsHeight(const PatchModule& m) const {
  if (playDetails_.module != m.id) return 0;
  const auto links = playLinks(playDetails_);
  return links.empty() ? 0.f : 30.f + (kLinkDetailH + 2.f) * float(links.size());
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
  Rect header = cutTop(row, 20, 4);
  const Rect close = cutRight(header, 20, 0);
  const uint64_t closeId = id("play-close-routes", hs(m.id));
  const bool closeHot = ui.hit(closeId, close);
  ui.pressedOn(closeId);
  if (closeHot) {
    gfx.fillRound(close, 3, th::panelHi);
    ui.cursor = IDC_HAND;
    ui.tooltip(L"Close");
  }
  drawCrossGlyph(gfx, close, closeHot ? th::text : th::dim);
  gfx.text(W(d.params[size_t(param)].name), cutLeft(header, gfx.textWidth(W(d.params[size_t(param)].name), Font::Label) + 2),
           Font::Label, th::text);
  gfx.text(L"   scale  ·  invert", header, Font::Tiny, th::faint);
  if (ui.clickedOn(closeId)) {
    playDetails_ = {};
    escape();
    return;
  }
  for (const auto& link : links) {
    Rect line = cutTop(row, kLinkDetailH, 2);
    const std::string key = keyOf(link.from);
    const Color color = srcColor(displayKey(link));
    const bool selected = !link.cable && playEditSource_ == link.from;
    gfx.fillRound(line, 4, selected ? alpha(color, 0.14f) : th::panelHi);
    if (selected) gfx.strokeRound(line, 4, alpha(color, 0.6f));
    const Rect rest =
        drawLinkControls(link, line.inset(4, 0), false, hs("details:" + playDetails_.module + "/" + playDetails_.port));
    const std::wstring badge = sourceBadge(displayKey(link)) + (displayKey(link) != key ? L"\x203A" : L"");
    const Rect pill{rest.x, line.cy() - 7, std::max(24.f, gfx.textWidth(badge, Font::Tiny) + 9.f), 14};
    gfx.fillRound(pill, 3, alpha(color, 0.3f));
    gfx.text(badge, pill, Font::Tiny, th::text, HA::C);
    const Rect labelArea{pill.r() + 6, line.y, std::max(0.f, rest.r() - pill.r() - 6), line.h};
    std::wstring label = playSourceLabel(link.from);
    if (displayKey(link) != key) label = sourceLabel(displayKey(link)) + L" through " + label;
    if (link.scales) label += L" into " + linkTargetLabel(link);
    else if (link.cable) label += L" (cable)";
    const uint64_t sourceId =
        id("play-edit-route", hs(link.from.module + "/" + link.from.port + ">" + link.to.module + "/" + link.to.port));
    const bool hov = ui.hit(sourceId, labelArea);
    ui.pressedOn(sourceId);
    if (hov) {
      hiSourceNext_ = displayKey(link);
      hiLinkToNext_ = link.to;
      if (!link.cable) {
        ui.cursor = IDC_HAND;
        ui.tooltip(label + L"  ·  Select, then drag the knob for depth");
      }
    }
    gfx.text(label, labelArea, Font::Small, selected || hov ? th::text : th::dim);
    if (!link.cable && ui.clickedOn(sourceId)) {
      escape();
      playEditSource_ = link.from;
    }
  }
}

// ------------------------------------------------------------------ macros
void FrontPanel::drawMacros(Rect r) {
  const Patch& p = patch();
  const int hardwareBank = engine().macroPage();
  macroAnchors_.clear();  // only the bank on screen can anchor a link line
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
  // Macros that move the control under the pointer.
  std::set<std::string> lit;
  if (page_ == Play && !hiTarget_.module.empty())
    for (const auto& link : playLinks(hiTarget_)) lit.insert(keyOf(link.from));
  for (int k = 0; k < knobsPerBank; ++k) {
    const int i = bank * knobsPerBank + k;
    const Rect cell{r.x + w * float(k), r.y, w, r.h};
    const std::string key = "macro:" + std::to_string(i);
    const uint64_t wid = id("macro", uint64_t(i));
    const bool waiting = live && !engine().macroPickedUp(i);
    float value = engine().macro(i);
    if (armed_ == key) gfx.strokeCircle(cell.cx(), cy, radius + 4, th::mod, 2);
    else if (page_ == Play && (hiSource_ == key || lit.count(key)))
      gfx.strokeCircle(cell.cx(), cy, radius + 4, alpha(th::copper, 0.9f), 1.6f);
    if (page_ == Play) {
      macroAnchors_[key] = Anchor{cell.cx(), cy, radius + 4.f, Rect{}};
      if (ui.isHot(wid) || ui.isActive(wid)) {
        hiSourceNext_ = key;
        hiFromStripNext_ = true;
      }
    }
    const bool changed = ui.knob(wid, cell.cx(), cy, radius, value, 0, arc, waiting);
    if (changed || (ui.in.pressed && ui.isActive(wid))) inst.selectMacroFromUi(i);
    if (changed) inst.setMacro(i, value);
    if (inst.selectedMacro() == i) gfx.strokeCircle(cell.cx(), cy, radius + 2, th::text, 1);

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
namespace {

// Firmware with per-side play options names the second half's copy of a member
// "upper" + the member ("upperVelocityMode" for "velocityMode").
bool isUpperMember(const std::string& m) {
  return m.size() > 5 && m.compare(0, 5, "upper") == 0 && std::isupper(static_cast<unsigned char>(m[5]));
}

std::string baseMember(const std::string& m) {
  if (!isUpperMember(m)) return m;
  std::string b = m.substr(5);
  b[0] = char(std::tolower(static_cast<unsigned char>(b[0])));
  return b;
}

// Members about the pad as a whole rather than one half.
bool isGlobalMember(const std::string& m) { return m == "dinMirror"; }

// A schema property under another title.
Json titled(const Json& prop, const std::string& title) {
  Json p = prop;
  p.set("title", title);
  return p;
}

// Greedy word wrap, for the short notes.
std::vector<std::wstring> wrapText(Gfx& gfx, const std::wstring& s, Font f, float width) {
  std::vector<std::wstring> lines;
  std::wstring line;
  for (size_t i = 0; i < s.size();) {
    size_t e = s.find(L' ', i);
    if (e == std::wstring::npos) e = s.size();
    const std::wstring word = s.substr(i, e - i);
    const std::wstring trial = line.empty() ? word : line + L" " + word;
    if (!line.empty() && gfx.textWidth(trial, f) > width) {
      lines.push_back(line);
      line = word;
    } else {
      line = trial;
    }
    i = e + 1;
  }
  if (!line.empty()) lines.push_back(line);
  return lines;
}

}  // namespace

void FrontPanel::memberRow(Rect& body, const RemoteView& v, const std::string& res, const std::string& member,
                           const Json& prop, const Json& value, float labelW, RowStyle style) {
  RemoteDevices& devs = inst.devices();
  const bool dense = style != RowStyle::Roomy;
  const std::wstring title = W(prop["title"].asString(member));
  const std::wstring hint = memberHint(baseMember(member));
  Rect row = cutTop(body, dense ? 28.f : 30.f, dense ? 2.f : 4.f);
  Rect label = cutLeft(row, labelW, dense ? 6.f : 10.f);
  gfx.text(title, label, Font::Small, th::dim);
  if (dense && !hint.empty() && label.contains(ui.in.mx, ui.in.my)) ui.tooltip(hint);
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
    bool segment = opts.size() <= 5 && style != RowStyle::Narrow;
    if (segment && style == RowStyle::Dense) {  // only where every option's name fits
      float widest = 0;
      for (const auto& it : items) widest = std::max(widest, gfx.textWidth(it, Font::Small));
      segment = (widest + 14.f) * float(opts.size()) <= row.w;
    }
    if (segment)
      pick = ui.segmented(wid, cutLeft(row, std::min(row.w, float(opts.size()) * 96.f)), items, at);
    else
      pick = ui.dropdown(wid, cutLeft(row, std::min(row.w, 260.f)), at >= 0 ? items[size_t(at)] : W(cur), items, at);
    if (pick >= 0 && pick != at && canSet) set(Json(opts[size_t(pick)]));
  } else {
    gfx.text(value.isString() ? W(value.asString()) : W(value.dump()), row, Font::Mono, th::text);
  }
  if (!hint.empty() && !dense) {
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

  // The scale, the pads (the surface and the play options) and a third column
  // that ties the pads to the sound. A split gives the pads the room for a
  // list per half.
  const bool split = [&] {
    const std::string mode = v->resource(RemoteDevices::kSurface) ? v->surface["splitMode"].asString("off") : "off";
    return mode == "x" || mode == "y";
  }();
  float scaleW = (view.w - 24) / 3.f, padsW = scaleW;
  if (split) {
    scaleW = std::clamp(view.w * 0.28f, 340.f, 440.f);
    padsW = view.w - 24 - scaleW - std::clamp(view.w * 0.22f, 280.f, 340.f);
  }
  Rect c1 = cutLeft(view, scaleW, 12);
  Rect c2 = cutLeft(view, padsW, 12);

  {
    gfx.fillRound(c1, 6, th::panel);
    gfx.strokeRound(c1, 6, th::border);
    Rect body = c1.inset(14, 8);
    const RemoteResource* rr = v->resource(RemoteDevices::kScale);
    section(body, L"SCALE");
    if (!rr) {
      gfx.text(L"This device doesn't offer it.", cutTop(body, 20), Font::Small, th::faint);
    } else if (!v->scale.isObject()) {
      gfx.text(L"Waiting for its value...", cutTop(body, 20), Font::Small, th::faint);
    } else {
      const Json& value = v->scale;
      const bool tuned = value["tuning"].isNumber();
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
        memberRow(body, *v, RemoteDevices::kScale, kv.first, kv.second, value[kv.first], 130,
                  split ? RowStyle::Dense : RowStyle::Roomy);  // split: this column is narrower
      }
      if (!rr->canSet) gfx.text(L"Read only on this device.", cutTop(body, 20), Font::Small, th::faint);
    }
  }
  drawLaunchpadPads(c2, *v);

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
  for (const auto& line : wrapText(gfx,
                                   L"Pressure with Instant threshold starts at the first touch, "
                                   L"so a light hold already moves what pressure controls.",
                                   Font::Tiny, body.w))
    gfx.text(line, cutTop(body, 16), Font::Tiny, th::faint);
}

// The pads: the surface (palette and split) on top, then the play options. Not
// split, that is one list of the play options. Split, each half gets its own
// list under a coloured header: the lower or left half is the unprefixed
// members, the upper or right half the "upper" ones, and what is about the pad
// as a whole (the DIN mirror) comes once below both.
void FrontPanel::drawLaunchpadPads(Rect c, const RemoteView& v) {
  RemoteDevices& devs = inst.devices();
  gfx.fillRound(c, 6, th::panel);
  gfx.strokeRound(c, 6, th::border);
  Rect body = c.inset(14, 8);
  static const Json none;
  const RemoteResource* playRes = v.resource(RemoteDevices::kPlay);
  const RemoteResource* surfRes = v.resource(RemoteDevices::kSurface);
  const Json& playProps = playRes ? playRes->schema["properties"] : none;
  const Json& surfProps = surfRes ? surfRes->schema["properties"] : none;
  const std::string splitMode =
      surfRes && v.surface.isObject() ? v.surface["splitMode"].asString("off") : std::string("off");
  const bool split = splitMode == "x" || splitMode == "y";
  const int lowerCh = v.play["channel"].asInt(0), upperCh = v.surface["upperChannel"].asInt(0);

  // Small notes, wrapped to the width left of the labels.
  auto note = [&](Rect& area, const std::wstring& text, Color color, float indent) {
    for (const auto& line : wrapText(gfx, text, Font::Tiny, area.w - indent)) {
      Rect l = cutTop(area, 14);
      gfx.text(line, Rect{l.x + indent, l.y, l.w - indent, l.h}, Font::Tiny, color);
    }
    cutTop(area, 4);
  };

  // ---- the surface
  if (surfRes) {
    section(body, L"SURFACE");
    if (!v.surface.isObject()) {
      gfx.text(L"Waiting for its value...", cutTop(body, 20), Font::Small, th::faint);
    } else {
      if (surfProps["splitMode"].isObject()) {
        std::vector<std::string> opts;
        for (const auto& o : surfProps["splitMode"]["enum"].items())
          if (o.isString()) opts.push_back(o.asString());
        if (opts.empty()) opts = {"off", "x", "y"};
        // x puts the seam across the X axis (the halves are one above the other), y down the middle.
        auto nameOf = [](const std::string& o, bool wide) -> std::wstring {
          if (o == "off") return wide ? L"Whole grid" : L"Whole";
          if (o == "x") return wide ? L"Split: lower | upper" : L"Lower | upper";
          if (o == "y") return wide ? L"Split: left | right" : L"Left | right";
          return pretty(o);
        };
        Rect row = cutTop(body, 30, 4);
        gfx.text(L"Split mode", cutLeft(row, 130, 10), Font::Small, th::dim);
        float widest = 0;
        for (const auto& o : opts) widest = std::max(widest, gfx.textWidth(nameOf(o, true), Font::Small));
        const bool wide = widest + 16 <= row.w / float(opts.size());
        std::vector<std::wstring> items;
        int at = -1;
        for (size_t i = 0; i < opts.size(); ++i) {
          items.push_back(nameOf(opts[i], wide));
          if (opts[i] == splitMode) at = int(i);
        }
        const int pick = ui.segmented(id("lp", hs(std::string(RemoteDevices::kSurface) + "/splitMode") ^ v.muid),
                                      cutLeft(row, std::min(row.w, float(opts.size()) * 170.f)), items, at);
        if (pick >= 0 && pick != at && surfRes->canSet)
          devs.change(v.muid, RemoteDevices::kSurface, "splitMode", Json(opts[size_t(pick)]));
        if (splitMode == "off")
          note(body, L"One channel and palette for the whole grid.", th::faint, 140);
        else if (lowerCh > 0 && lowerCh == upperCh)
          note(body, L"Both halves are on channel " + std::to_wstring(lowerCh) + L", so they share notes.", th::warn, 140);
        else if (splitMode == "x")
          note(body, L"Rows 1-4 are the lower half, rows 5-8 the upper half.", th::faint, 140);
        else
          note(body, L"Columns 1-4 are the left half, columns 5-8 the right half.", th::faint, 140);
      }
      if (!split && surfProps.has("palette"))
        memberRow(body, v, RemoteDevices::kSurface, "palette", titled(surfProps["palette"], "Palette"),
                  v.surface["palette"], 130);
    }
  }

  // ---- the play options
  section(body, L"PADS");
  if (!playRes) {
    gfx.text(L"This device doesn't offer it.", cutTop(body, 20), Font::Small, th::faint);
    return;
  }
  if (!v.play.isObject()) {
    gfx.text(L"Waiting for its value...", cutTop(body, 20), Font::Small, th::faint);
    return;
  }
  // A row is 34 high, 54 with its hint; when they do not all fit, the rows go dense (the hints become tooltips).
  auto roomyHeight = [](const std::string& member) { return memberHint(baseMember(member)).empty() ? 34.f : 54.f; };
  if (!split) {
    float need = 24;  // with the note after the list
    for (const auto& kv : playProps.members())
      if (!isUpperMember(kv.first)) need += roomyHeight(kv.first);
    const RowStyle style = need <= body.h ? RowStyle::Roomy : RowStyle::Dense;
    for (const auto& kv : playProps.members()) {
      if (isUpperMember(kv.first)) continue;  // the other half's, shown only when split
      memberRow(body, v, RemoteDevices::kPlay, kv.first, kv.second, v.play[kv.first], 130, style);
    }
    if (!playRes->canSet) gfx.text(L"Read only on this device.", cutTop(body, 20), Font::Small, th::faint);
    return;
  }

  struct Row {
    std::string res, member;
    Json prop;
    const Json* value;
  };
  std::vector<Row> lower, upper, shared;
  bool upperPlay = false;  // firmware with per-side play options
  const std::string channelTitle = playProps["channel"]["title"].asString("MIDI channel");
  if (playProps.has("channel"))
    lower.push_back({RemoteDevices::kPlay, "channel", playProps["channel"], &v.play["channel"]});
  if (surfProps.has("palette"))
    lower.push_back({RemoteDevices::kSurface, "palette", titled(surfProps["palette"], "Palette"), &v.surface["palette"]});
  if (surfProps.has("upperChannel"))
    upper.push_back({RemoteDevices::kSurface, "upperChannel", titled(surfProps["upperChannel"], channelTitle),
                     &v.surface["upperChannel"]});
  if (surfProps.has("upperPalette"))
    upper.push_back({RemoteDevices::kSurface, "upperPalette", titled(surfProps["upperPalette"], "Palette"),
                     &v.surface["upperPalette"]});
  for (const auto& kv : playProps.members()) {
    const std::string& m = kv.first;
    if (isGlobalMember(m)) {
      shared.push_back({RemoteDevices::kPlay, m, kv.second, &v.play[m]});
    } else if (isUpperMember(m)) {
      upperPlay = true;
      if (surfProps.has(m)) continue;  // already listed from the surface
      // Titled after the member it copies, so both halves read the same.
      const Json& base = playProps[baseMember(m)];
      upper.push_back({RemoteDevices::kPlay, m, titled(kv.second, base["title"].asString(kv.second["title"].asString(m))),
                       &v.play[m]});
    } else if (m != "channel") {
      lower.push_back({RemoteDevices::kPlay, m, kv.second, &v.play[m]});
    }
  }

  const bool yAxis = splitMode == "y";
  const float gap = 12;
  const bool sideBySide = c.w >= 520;
  const float sideW = sideBySide ? (body.w - gap) / 2 : body.w;
  auto listHeight = [&](const std::vector<Row>& rows) {
    float h = 0;
    for (const auto& r : rows) h += roomyHeight(r.member);
    return h;
  };
  // Narrow lists take drop-downs; wider ones keep the hints if the height allows.
  const float roomyNeed = 32 + std::max(listHeight(lower), listHeight(upper)) +
                          (shared.empty() ? 0.f : 34 + listHeight(shared)) + 24;
  const RowStyle style = sideW < 480 ? RowStyle::Narrow : roomyNeed <= body.h ? RowStyle::Roomy : RowStyle::Dense;
  const float labelW = style == RowStyle::Narrow ? 110.f : 130.f;
  Rect second = body;
  Rect first = sideBySide ? cutLeft(second, sideW, gap) : body;  // stacked, the second list follows the first
  const float rowNeeds = style == RowStyle::Roomy ? 52.f : 32.f;  // a row, with its hint when roomy
  bool clipped = false;

  auto side = [&](Rect& col, const wchar_t* name, Color color, int channel, const std::vector<Row>& rows, bool oldNote) {
    Rect head = cutTop(col, 26, 6);
    gfx.fillRound(head, 13, alpha(color, 0.16f));
    gfx.strokeRound(head, 13, alpha(color, 0.85f));
    gfx.fillCircle(head.x + 13, head.cy(), 4, color);
    std::wstring t = name;
    if (channel > 0) t += L"  \x00B7  ch " + std::to_wstring(channel);
    gfx.text(t, Rect{head.x + 26, head.y, head.w - 30, head.h}, Font::Header, th::text);
    for (const auto& r : rows) {
      if (col.h < rowNeeds) {  // too little height: the rest would run out of the panel
        clipped = true;
        break;
      }
      memberRow(col, v, r.res, r.member, r.prop, *r.value, labelW, style);
    }
    if (oldNote) note(col, L"This firmware has one set of play options for both halves.", th::faint, 0);
  };
  side(first, yAxis ? L"LEFT" : L"LOWER", th::glass, lowerCh, lower, false);
  if (!sideBySide) cutTop(first, 8);
  Rect& secondCol = sideBySide ? second : first;
  side(secondCol, yAxis ? L"RIGHT" : L"UPPER", th::copper, upperCh, upper, !upperPlay);

  // ---- what is about the pad as a whole
  Rect rest = body;
  rest.y = std::max(first.y, secondCol.y);
  rest.h = c.b() - 8 - rest.y;
  if (!shared.empty() && rest.h > 70) {
    section(rest, L"BOTH HALVES");
    const RowStyle sharedStyle = rest.h > 54.f * float(shared.size()) + 24 ? RowStyle::Roomy : RowStyle::Dense;
    for (const auto& r : shared) memberRow(rest, v, r.res, r.member, r.prop, *r.value, labelW, sharedStyle);
  }
  if (!playRes->canSet) gfx.text(L"Read only on this device.", cutTop(rest, 20), Font::Small, th::faint);
  if (clipped) gfx.text(L"Not every setting fits: make the window larger.", cutTop(rest, 20), Font::Small, th::faint);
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
