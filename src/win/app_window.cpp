// AppWindow: Win32 window, Direct2D HWND render target, display-paced frame
// loop (DwmFlush), input -> immediate-mode Ui, and every panel of the editor.
// The window plumbing follows MIDI2Sound's MainWindow; the panels are new.

#include "win/app_window.h"

#include <dwmapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <utility>

#include "core/module.h"
#include "core/midi_clip_player.h"
#include "core/midi_file.h"
#include "core/patch.h"
#include "core/patch_layout.h"
#include "host/instrument.h"
#include "host/module_suggest.h"
#include "win/audio_out.h"
#include "win/front_panel.h"
#include "win/gfx.h"
#include "win/midi_io.h"
#include "win/monitor_view.h"
#include "win/ui.h"

namespace alembic::win {

using namespace ui;

namespace {

constexpr wchar_t kClassName[] = L"Alembic_MainWindow";
constexpr float kDesignW = 1600.f, kDesignH = 960.f;
constexpr float kMinW = 1280.f, kMinH = 760.f;

constexpr float kTopH = 54.f, kStripH = 38.f, kMacroH = 76.f, kKeyboardH = 94.f;
constexpr float kPaletteW = 196.f, kInspectorW = 360.f;
constexpr float kJackR = 5.5f;
constexpr float kMinCanvasZoom = 0.1f, kInitialCanvasZoom = 0.8f;
constexpr float kFocusInsetX = 12.f, kFocusInsetY = 8.f;

std::wstring W(const std::string& s) { return widen(s); }

std::wstring fmt(const wchar_t* f, double v) {
  wchar_t b[64];
  std::swprintf(b, 64, f, v);
  return b;
}

std::wstring recTime(double seconds) {
  const auto secs = static_cast<unsigned long long>(std::max(0.0, seconds));
  wchar_t text[32];
  std::swprintf(text, std::size(text), L"%llu:%02llu", secs / 60, secs % 60);
  return text;
}

bool writeBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return bool(out.flush());
}

bool isMidi1Extension(const std::filesystem::path& path) {
  const std::wstring ext = path.extension().wstring();
  return _wcsicmp(ext.c_str(), L".mid") == 0 || _wcsicmp(ext.c_str(), L".midi") == 0;
}

// Per-note bend, per-note controllers and per-note management have no .mid equivalent.
bool hasPerNoteExpression(const MidiClip& clip) {
  for (const auto& e : clip.events) {
    if (umpMt(e.packet) != 0x4) continue;
    const uint8_t op = umpStatus(e.packet);
    if (op == kOpRegPerNoteCtrl || op == kOpAsgPerNoteCtrl || op == kOpPerNoteBend || op == kOpPerNoteMgmt)
      return true;
  }
  return false;
}

std::wstring clipTime(double seconds) {
  const auto millis = static_cast<unsigned long long>(std::max(0.0, seconds) * 1000);
  wchar_t text[40];
  std::swprintf(text, std::size(text), L"%llu:%02llu.%01llu", millis / 60000, (millis / 1000) % 60,
                (millis / 100) % 10);
  return text;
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

const wchar_t* kindName(PortKind k) {
  switch (k) {
    case PortKind::Audio: return L"audio";
    case PortKind::Cv: return L"CV";
    case PortKind::Gate: return L"gate";
    case PortKind::Pitch: return L"pitch (V/oct)";
  }
  return L"";
}

// What each module's readouts mean (see the module definitions).
std::wstring readoutLabel(const std::string& type, int i) {
  if (type == "io.out" || type == "io.final") {
    static const wchar_t* n[] = {L"RMS L", L"RMS R", L"Peak L", L"Peak R"};
    if (i >= 0 && i < 4) return n[i];
    // Final Output: 4..11 are each channel's peak after its level, pan and mute.
    if (type == "io.final" && i < 4 + Patch::kFinalChannels) return L"Ch " + std::to_wstring(i - 3) + L" peak";
    return L"";
  }
  if (type == "io.analyzer") {
    static const wchar_t* n[] = {L"YIN pitch", L"Confidence", L"Zero-cross pitch", L"RMS", L"Peak"};
    return i < 5 ? n[i] : L"";
  }
  if (type == "seq.motion") {
    static const wchar_t* n[] = {L"State", L"Length"};
    return i < 2 ? n[i] : L"";
  }
  return L"Readout " + std::to_wstring(i + 1);
}

std::wstring readoutValue(const std::string& type, int i, float v) {
  if (type == "io.out" || type == "io.final") {
    const float db = 20.f * std::log10(std::max(v, 1e-6f));
    return v < 1e-5f ? L"-inf dB" : fmt(L"%.1f dB", db);
  }
  if (type == "io.analyzer") {
    if (i == 0 || i == 2) return v > 0 ? fmt(L"%.1f Hz", v) : L"-";
    if (i == 1) return fmt(L"%.2f", v);
    const float db = 20.f * std::log10(std::max(v, 1e-6f));
    return v < 1e-5f ? L"-inf dB" : fmt(L"%.1f dB", db);
  }
  if (type == "seq.motion") {
    if (i == 0) return v < 0.5f ? L"idle" : (v < 1.5f ? L"recording" : L"playing");
    return fmt(L"%.0f steps", v);
  }
  return fmt(L"%.3f", v);
}

D2D1_POINT_2F pt(float x, float y) { return D2D1::Point2F(x, y); }

bool hasSignalPorts(const std::vector<PortSpec>& ports) {
  return std::any_of(ports.begin(), ports.end(), [](const PortSpec& p) { return p.kind != PortKind::Audio; });
}

float focusControlsTop(const ModuleDef& d) {
  const size_t rows = std::max(audioPortCount(d.inputs), audioPortCount(d.outputs));
  return (hasSignalPorts(d.inputs) ? kPatchCardModBandHeight : 0.f) +
         kPatchCardHeaderHeight + float(rows) * kPatchCardAudioRowHeight;
}

float focusControlsBottom(const ModuleDef& d) {
  return patchCardHeight(d) - (hasSignalPorts(d.outputs) ? kPatchCardModBandHeight : 0.f);
}

D2D1_POINT_2F jackPosition(const ModuleDef& d, size_t index, bool input, float extraHeight = 0.f) {
  const PatchJackOffset o = patchJackOffset(d, index, input, extraHeight);
  return pt(o.x, o.y);
}

// Points away from the socket's module, so a cable leaves along the edge its socket sits on.
D2D1_POINT_2F jackNormal(PortKind kind, bool input) {
  const PatchPoint n = patchJackNormal(kind, input);
  return pt(n.x, n.y);
}

PatchPoint patchPoint(D2D1_POINT_2F p) { return {p.x, p.y}; }

// Cables are routed by patchCableRoute (core/patch_cable_route.h), which Tidy scores too.
using CablePath = PatchCablePath;

const char* kCategories[] = {"I/O",       "Sources",    "Physical", "Filters",    "Shapers", "Envelopes",
                             "Modulation", "Utility",    "Sequencing", "Effects", "Dynamics"};

int pcKeyOffset(WPARAM vk) {
  switch (vk) {
    case 'A': return 0;
    case 'W': return 1;
    case 'S': return 2;
    case 'E': return 3;
    case 'D': return 4;
    case 'F': return 5;
    case 'T': return 6;
    case 'G': return 7;
    case 'Y': return 8;
    case 'H': return 9;
    case 'U': return 10;
    case 'J': return 11;
    case 'K': return 12;
    default: return -1;
  }
}

bool isBlackKey(int note) {
  const int n = note % 12;
  return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

}  // namespace

struct AppWindow::Impl {
  AppServices sv;
  Instrument& inst;
  HWND hwnd = nullptr;
  Gfx gfx;
  Ui ui{gfx};
  ComPtr<ID2D1HwndRenderTarget> rt;
  ComPtr<ID2D1SolidColorBrush> brush;
  ID2D1RenderTarget* cur = nullptr;  // target being drawn this frame
  UINT dpi = 96;
  bool sizeMoving = false;
  bool comInit = false;
  UiTestOptions test;
  bool testMode = false;
  int framesRendered = 0;
  int exitCode = 0;
  double lastFrameTime = 0;

  // ---- editor state ----
  float panX = 30, panY = 20, zoom = 1.f;
  struct ModuleFocus {
    std::string module;
    uint64_t patchRevision = 0;
    float panX = 0, panY = 0, zoom = 1.f;
    float extraHeight = 0, scroll = 0;
    float canvasWidth = 0, canvasHeight = 0;
    bool pressedOutside = false;
    float pressX = 0, pressY = 0;
  } moduleFocus;
  // `selected` is the primary module (the inspector shows it); `selection` is every selected
  // module, primary included. syncSelection() keeps the two consistent with the patch.
  std::string selected;
  std::vector<std::string> selection;
  int selectedCable = -1;
  int tab = 0;  // 0 Module, 1 Patch, 2 MIDI-CI
  float inspectorScroll = 0, paletteScroll = 0;
  float inspectorContentH = 0, paletteContentH = 0;
  bool deferCommit = false;

  // Left-button gestures on the canvas. Panning lives on the right/middle buttons (panButton).
  enum class Drag { None, Marquee, Module, Amount, Cable, CableFromInput };
  Drag drag = Drag::None;
  std::string dragModule;    // the card grabbed; the whole selection moves with it
  float grabX = 0, grabY = 0;  // canvas point under the mouse at the press
  struct Grab {
    std::string id;
    float x, y;
  };
  std::vector<Grab> grabs;   // selected cards' positions at the press
  bool collapseOnClick = false;  // pressed a card inside a multi-selection: a plain click selects just it
  bool focusOnClick = false;
  uint64_t focusPressRevision = 0;
  float marqueeX = 0, marqueeY = 0;  // screen point where the marquee started
  bool marqueeAdd = false;           // Shift/Ctrl: add to the selection instead of replacing it
  PortRef dragPort;          // fixed end of a cable or the port whose Amount is being dragged
  bool amountInput = false;
  float amountAtPress = 0.f;
  bool amountWasSet = false;
  uint64_t amountPressRevision = 0;
  bool fineAmountDrag = false;
  int detachedCable = -1;    // cable lifted off its input, applied on release
  bool dragMoved = false;
  // Right or middle button held on the canvas. A right press that never moves past
  // kClickSlop is a right click (decided on release); otherwise both buttons pan.
  enum class PanButton { None, Right, Middle };
  PanButton panButton = PanButton::None;
  bool panning = false;
  float panStartX = 0, panStartY = 0, panPressX = 0, panPressY = 0;
  static constexpr float kClickSlop = 4.f;

  // The module chooser: a searchable list that opens on a right click (every module, by
  // category) or when a fresh cable is dropped on empty canvas (only modules with a compatible
  // port, most likely first, ranked from the factory presets by suggestModules()).
  struct Chooser {
    bool open = false;
    bool wire = false;        // opened by a dropped cable
    PortRef port;             // the dragged port (wire only)
    bool fromOutput = true;   // the dragged port is an output
    PortKind kind = PortKind::Audio;
    float sx = 0, sy = 0;     // screen point it opened at
    float dropX = 0, dropY = 0;  // the same point in canvas units: where the new module goes
    std::wstring filter;      // typed search text
    int hover = 0;            // index into the visible picks
    float scroll = 0;
    bool scrollToHover = false;
    std::vector<ModuleSuggestion> items;  // wire: ranked; canvas: registry order
    int suggested = 0;        // wire: how many items lead with preset evidence
    Rect rect;                // last frame's panel
  } chooser;
  struct ChooserRow {
    const ModuleSuggestion* item = nullptr;  // null: a section header
    std::wstring header;
  };

  struct Jack {
    std::string module;
    const PortSpec* spec;
    bool input;
    D2D1_POINT_2F pos;  // canvas units

    const std::string& port() const { return spec->key; }
    PortKind kind() const { return spec->kind; }
    D2D1_POINT_2F normal() const { return jackNormal(kind(), input); }

    Rect amountRect() const {
      constexpr float w = kPatchCardPortPitch - 6.f, h = 20.f;
      return {pos.x - w * 0.5f, input ? pos.y + 22.f : pos.y - 22.f - h, w, h};
    }

    Rect signalLabelRect() const {
      constexpr float w = kPatchCardPortPitch - 4.f;
      return {pos.x - w * 0.5f, input ? pos.y + 7.f : pos.y - 21.f, w, 14.f};
    }
  };
  std::vector<Jack> jacks;
  struct ParamRow {
    Rect r;
    std::string module, key;
  };
  std::vector<ParamRow> paramRows;  // last frame's inspector rows (mod-route drop targets)
  Rect canvasRect, inspectorRect, inspectorBody;

  // Meters.
  float peakL = 0, peakR = 0, cpuShown = 0;
  std::array<float, Patch::kFinalChannels> finalPeaks{};  // Final Output strips, decayed like peakL/R
  std::vector<std::string> pendingFrame;  // modules to frame once the Patch canvas first appears

  // Devices.
  std::vector<AudioDevice> audioDevices;
  std::vector<MidiEndpoint> midiEndpoints;
  std::vector<std::pair<std::string, uint16_t>> openInputs;  // what setInputSources got last
  std::wstring midiName;  // the chosen input's name, kept while it is gone
  double devicesAt = -100;
  // Note Ins already announced as silent (id + '\n' + source), so the status says it once.
  std::set<std::string> silentNoteIns;
  // The open Source popup's names, frozen with its rows (a device refresh mustn't move them).
  uint64_t sourcePopup = 0;
  std::vector<std::string> sourcePopupNames;

  // Keyboard.
  bool showKeyboard = false;
  int kbBase = 48;
  std::array<int, 256> pcNote{};
  int mouseNote = -1;
  float mouseNoteX = 0, mouseNoteY = 0;

  // Text editing (patch name).
  struct TextEdit {
    bool active = false;
    std::wstring text;
    std::function<void(const std::wstring&)> commit;
    uint64_t wid = 0;
  } edit;

  // Toast.
  std::wstring toast;
  double toastUntil = 0;
  double deleteArmedUntil = 0;

  // Offline audio (screenshot mode / no device).
  std::vector<float> offL, offR;
  std::wstring clipName, clipError;
  enum class ClipDialog { None, Open, SaveAs };
  ClipDialog clipDialog = ClipDialog::None;

  // Every page but Patch.
  std::unique_ptr<FrontPanel> front;
  // Endpoints we've sent MIDI-CI Discovery to (cleared when the MIDI selection changes).
  std::set<uint16_t> discovered;

  explicit Impl(AppServices s) : sv(std::move(s)), inst(*sv.inst) {
    pcNote.fill(-1);
    if (sv.midi) openInputs = sv.midi->openSources();
    FrontHost h;
    h.say = [this](std::wstring m, double secs) { say(std::move(m), secs); };
    h.deferCommit = [this] { deferCommit = true; };
    h.select = [this](const std::string& mid) {
      selected = mid;
      selectedCable = -1;
      tab = 0;
      inspectorScroll = 0;
    };
    h.findDevices = [this] { discoverEndpoints(true); };
    h.sourceName = [this](uint16_t src) { return sv.midi ? sv.midi->sourceName(src) : L"Source " + std::to_wstring(src); };
    h.noteInSource = [this](const PatchModule& m, Rect r) { noteInSourcePicker(m, r, 2); };
    h.addPreset = [this](int index) { return addPresetToPatch(index); };
    h.savePreset = [this] { savePreset(); };
    h.logsDir = sv.logsDir;
    front = std::make_unique<FrontPanel>(ui, inst, std::move(h));
  }

  // Probe open endpoints. In All inputs, a loopback could route our inquiry back into
  // Alembic and cause it to change its MUID while the hardware replies are in flight.
  void discoverEndpoints(bool again) {
    if (!sv.midi) return;
    if (again) discovered.clear();
    int asked = 0;
    for (const auto& e : midiEndpoints) {
      if (!e.canDiscover(sv.midiId)) continue;
      if (std::none_of(openInputs.begin(), openInputs.end(), [&](const auto& input) { return input.second == e.source; }))
        continue;
      if (!discovered.insert(e.source).second) continue;
      inst.devices().discover(e.source, 0);
      ++asked;
    }
    if (again) say(asked ? L"Asking " + std::to_wstring(asked) + L" MIDI endpoint(s) for MIDI-CI devices"
                         : L"No open MIDI endpoint can answer MIDI-CI (pick one under MIDI)", 4);
  }

  Engine& engine() { return inst.engine(); }
  const Patch& patch() const { return inst.engine().patch(); }

  void say(std::wstring s, double seconds = 3.5) {
    toast = std::move(s);
    toastUntil = ui.time + seconds;
  }

  // ---------------------------------------------------------------- target
  bool createTarget() {
    if (rt) return true;
    if (!hwnd) return false;
    RECT rc;
    GetClientRect(hwnd, &rc);
    const auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        float(dpi), float(dpi));
    const auto hprops = D2D1::HwndRenderTargetProperties(
        hwnd, D2D1::SizeU(UINT32(std::max<LONG>(1, rc.right)), UINT32(std::max<LONG>(1, rc.bottom))),
        D2D1_PRESENT_OPTIONS_IMMEDIATELY);
    if (FAILED(gfx.factory()->CreateHwndRenderTarget(props, hprops, &rt))) return false;
    if (FAILED(rt->CreateSolidColorBrush(th::text, &brush))) {
      rt.Reset();
      return false;
    }
    return true;
  }

  void discardTarget() {
    gfx.resetDeviceResources();
    brush.Reset();
    rt.Reset();
  }

  float toDip(int px) const { return float(px) * 96.f / float(dpi); }

  // ---------------------------------------------------------------- frame
  void update() {
    const double now = double(nowMicros()) / 1e6;
    ui.dt = float(std::clamp(now - lastFrameTime, 0.001, 0.1));
    lastFrameTime = now;
    ui.time = now;

    inst.tick();
    sv.clip->collectGarbage();
    if (inst.recorder().recording() && inst.recorder().full()) {
      stopRecording();
      say(L"Recording stopped: the take is full", 5);
    }
    // No audio thread (screenshot mode, or the device is stopped or lost):
    // render here so MIDI, meters and MIDI-CI keep working.
    if (sv.offlineAudio || !sv.audio || !sv.audio->status().running) {
      const int frames = int(std::lround(engine().sampleRate() * ui.dt));
      offL.resize(size_t(std::max(frames, 1)));
      offR.resize(offL.size());
      engine().process(offL.data(), offR.data(), int(offL.size()), sv.clip);
    }
    followMidiLink();
    if (now - devicesAt > 4.0) refreshDevices(now);
    announceSilentNoteIns();

    // The top meter follows the same bus as the Master strip on Play.
    const auto peaks = engine().masterPeaks();
    const float decay = std::exp(-ui.dt / 0.35f);
    peakL = std::max(peaks.left, peakL * decay);
    peakR = std::max(peaks.right, peakR * decay);
    cpuShown += (engine().cpuLoad() - cpuShown) * 0.15f;
  }

  void refreshDevices(double now) {
    devicesAt = now;
    if (sv.audio) audioDevices = AudioOut::devices();
    if (sv.midi) {
      midiEndpoints = sv.midi->endpoints();
      for (const auto& e : midiEndpoints)
        if (e.id == sv.midiId) midiName = e.name;
    }
    discoverEndpoints(false);
  }

  // Inputs come and go by themselves (MidiIo::maintain): tell the engine and the user.
  void followMidiLink() {
    MidiLinkChange change;
    if (!sv.midi || !sv.midi->maintain(&change)) return;
    const auto before = std::move(openInputs);
    openInputs = sv.midi->openSources();
    inst.setInputSources(openInputs);
    for (const uint16_t source : change.closed) {  // a device that comes back starts over
      inst.forgetSource(source);
      discovered.erase(source);
    }
    devicesAt = -100;

    using Inputs = std::vector<std::pair<std::string, uint16_t>>;
    auto notIn = [](const Inputs& a, const Inputs& b) {
      std::wstring names;
      for (const auto& x : a)
        if (std::none_of(b.begin(), b.end(), [&](const auto& y) { return y.second == x.second; }))
          names += (names.empty() ? L"" : L", ") + W(x.first);
      return names;
    };
    const std::wstring gone = notIn(before, openInputs), back = notIn(openInputs, before);
    if (!sv.midi->serviceRunning()) say(L"Windows\u2019 MIDI service stopped. Alembic reconnects when it runs again.", 8);
    else if (!gone.empty()) say(gone + L" disconnected. Alembic reconnects when it returns.", 6);
    else if (!back.empty()) say(back + L" connected", 4);
    else if (change.serviceRestarted && !openInputs.empty()) say(L"Windows\u2019 MIDI service restarted. MIDI is connected again.", 6);
  }

  // ---------------------------------------------------------------- Note In sources
  bool inputOpen(const std::string& name) const {
    return std::any_of(openInputs.begin(), openInputs.end(), [&](const auto& s) { return s.first == name; });
  }

  // "<name> not connected: this Note In is silent", or "" while it can hear its input.
  std::wstring silentText(const PatchModule& m) const {
    if (m.type != "io.note" || m.source.empty() || !inst.noteInSourceMissing(m.id)) return {};
    return W(m.source) + L" not connected: this Note In is silent";
  }

  // The status line says it once when a Note In's input goes missing.
  void announceSilentNoteIns() {
    std::set<std::string> now;
    for (const auto& m : patch().modules) {
      const std::wstring text = silentText(m);
      if (text.empty()) continue;
      std::string key = m.id + '\n' + m.source;
      if (!silentNoteIns.count(key)) say(text, 6);
      now.insert(std::move(key));
    }
    silentNoteIns = std::move(now);
  }

  // A Note In's Source: "Any input" or one MIDI input by name. A saved name that
  // isn't open is listed as "(not connected)". `m` may dangle once this edits the patch.
  void noteInSourcePicker(const PatchModule& m, Rect r, uint64_t salt) {
    const std::string mid = m.id, cur = m.source;
    std::vector<std::string> names{""};
    std::vector<std::wstring> items{L"Any input"};
    auto add = [&](const std::string& n) {
      if (n.empty() || std::find(names.begin(), names.end(), n) != names.end()) return;
      names.push_back(n);
      items.push_back(W(n) + (inputOpen(n) ? L"" : L" (not connected)"));
    };
    for (const auto& e : midiEndpoints) add(narrow(e.name));
    for (const auto& s : openInputs) add(s.first);
    add(cur);
    const size_t at = size_t(std::find(names.begin(), names.end(), cur) - names.begin());
    const uint64_t wid = id(mid + "/source", salt);
    const int pick = ui.dropdown(wid, r, L"Source: " + items[at], items, int(at));
    if (ui.isHot(wid)) ui.tooltip(L"The MIDI input this Note In listens to; Channel and Group narrow it further");
    // The popup keeps the rows of the frame it opened in: resolve a pick against those names.
    const std::vector<std::string>& rows = sourcePopup == wid ? sourcePopupNames : names;
    const std::string src = pick >= 0 && size_t(pick) < rows.size() ? rows[size_t(pick)] : cur;
    if (ui.menuOpen(wid)) {
      if (sourcePopup != wid) {
        sourcePopup = wid;  // it opened this frame, with these rows
        sourcePopupNames = names;
      }
    } else if (sourcePopup == wid) {
      sourcePopup = 0;
      sourcePopupNames.clear();
    }
    if (src == cur) return;
    PatchModule* e = engine().edit().find(mid);
    if (!e) return;
    e->source = src;
    inst.commitEdit();  // the engine resolves the name against the open inputs
    say(src.empty() ? W(mid) + L" listens to every MIDI input" : W(mid) + L" listens to " + W(src) + L" only");
  }

  // Note In on the canvas: what it listens to, and a warning while that input is missing.
  void drawNoteInBody(const PatchModule& m, const ModuleDef& d, const Rect& card, float bodyY) {
    const bool focused = m.id == moduleFocus.module;  // its controls cover the body
    if (!focused) {
      std::wstring what = m.source.empty() ? L"Any input" : W(m.source);
      const int ch = d.paramIndex("channel"), grp = d.paramIndex("group");
      if (ch >= 0) what += L"  ·  Ch " + W(d.params[size_t(ch)].format(engine().param(m.id, "channel")));
      if (grp >= 0 && engine().param(m.id, "group") > 0.5f)
        what += L"  ·  Group " + W(d.params[size_t(grp)].format(engine().param(m.id, "group")));
      gfx.text(what, Rect{card.x + 12.f, bodyY + 2.f, card.w - 24.f, 18.f}, Font::Small, th::dim);
    }
    const std::wstring warn = silentText(m);
    if (warn.empty()) return;
    const Rect line = focused ? Rect{card.x + 4.f, card.y - 22.f, card.w - 8.f, 18.f}
                              : Rect{card.x + 12.f, bodyY + 20.f, card.w - 24.f, 18.f};
    gfx.fillCircle(line.x + 4.f, line.cy(), 3.f, th::warn);
    gfx.text(warn, Rect{line.x + 13.f, line.y, line.w - 13.f, line.h}, Font::Small, th::warn);
  }

  HRESULT drawAll(ID2D1RenderTarget* target, ID2D1SolidColorBrush* b, float Wd, float Hd, bool capture) {
    cur = target;
    gfx.setTarget(target, b);
    gfx.beginFrame(uint64_t(framesRendered));
    target->BeginDraw();
    target->SetTransform(D2D1::Matrix3x2F::Identity());
    target->Clear(th::bg);
    if (!capture) ui.beginFrame();
    layout(Wd, Hd);
    if (!capture) {
      ui.endFrame();
      if (deferCommit && !ui.anyActive()) {
        deferCommit = false;
        inst.commitEdit();
      }
    }
    target->SetTransform(D2D1::Matrix3x2F::Identity());
    return target->EndDraw();
  }

  void render() {
    if (!hwnd || !createTarget()) return;
    update();
    const D2D1_SIZE_F sz = rt->GetSize();
    const bool drawingClip = front->page() == FrontPanel::Clip;
    const HRESULT hr = drawAll(rt.Get(), brush.Get(), sz.width, sz.height, false);
    if (hr == HRESULT(D2DERR_RECREATE_TARGET)) discardTarget();
    ++framesRendered;
    if (testMode && framesRendered == test.frames) {
      exitCode = capture() ? 0 : 3;
      DestroyWindow(hwnd);
      return;
    }
    // The picker is modal. Present Clip Player first so a shortcut from
    // another view shows the transport behind the dialog.
    if (front->page() == FrontPanel::Monitor && SUCCEEDED(hr) && front->monitorView().takeExportRequest())
      exportMonitorLog();
    if (front->page() != FrontPanel::Clip) {
      clipDialog = ClipDialog::None;
    } else if (drawingClip && SUCCEEDED(hr)) {
      const ClipDialog dialog = std::exchange(clipDialog, ClipDialog::None);
      if (dialog == ClipDialog::Open) openClip();
      if (dialog == ClipDialog::SaveAs) saveClipAs();
    }
  }

  bool capture() {
    const UINT Wp = UINT(test.width), Hp = UINT(test.height);
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
      return false;
    ComPtr<IWICBitmap> bmp;
    if (FAILED(wic->CreateBitmap(Wp, Hp, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp))) return false;
    const auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f, 96.f);
    ComPtr<ID2D1RenderTarget> wrt;
    if (FAILED(gfx.factory()->CreateWicBitmapRenderTarget(bmp.Get(), props, &wrt))) return false;
    ComPtr<ID2D1SolidColorBrush> b;
    if (FAILED(wrt->CreateSolidColorBrush(th::text, &b))) return false;
    gfx.resetDeviceResources();
    const float mx = ui.in.mx, my = ui.in.my;
    ui.in.mx = ui.in.my = -10000;
    const HRESULT hr = drawAll(wrt.Get(), b.Get(), float(Wp), float(Hp), true);
    ui.in.mx = mx;
    ui.in.my = my;
    gfx.resetDeviceResources();
    if (rt) gfx.setTarget(rt.Get(), brush.Get());
    if (FAILED(hr)) return false;

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromFilename(test.screenshotPath.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) return false;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(enc->CreateNewFrame(&frame, nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(Wp, Hp))) return false;
    WICPixelFormatGUID fmtGuid = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmtGuid))) return false;
    ComPtr<IWICBitmapSource> src = bmp;
    if (fmtGuid != GUID_WICPixelFormat32bppPBGRA) {
      ComPtr<IWICBitmapSource> conv;
      if (SUCCEEDED(WICConvertBitmapSource(fmtGuid, bmp.Get(), &conv))) src = conv;
    }
    if (FAILED(frame->WriteSource(src.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(enc->Commit());
  }

  // ---------------------------------------------------------------- layout
  void layout(float Wd, float Hd) {
    ui.screen = Rect{0, 0, Wd, Hd};
    if (!moduleFocus.module.empty() &&
        (front->page() != FrontPanel::PatchPage || moduleFocus.patchRevision != inst.patchLoadRevision()))
      restoreModuleFocus();
    front->beginFrame();
    Rect all{0, 0, Wd, Hd};
    Rect top = cutTop(all, kTopH);
    Rect strip = cutTop(all, kStripH);
    Rect bottom = cutBottom(all, kMacroH + (showKeyboard ? kKeyboardH : 0.f));
    chooserPreInput();
    if (front->page() == FrontPanel::PatchPage) {
      Rect left = cutLeft(all, kPaletteW);
      Rect right = cutRight(all, kInspectorW);
      const bool firstCanvas = canvasRect.w <= 0.f;
      canvasRect = all;
      inspectorRect = right;
      if (firstCanvas) {
        // A preset added before the canvas was ever shown is framed now.
        if (pendingFrame.empty()) fitView(true);
        else frameModules(std::exchange(pendingFrame, {}));
      }
      drawCanvas(all);
      drawPalette(left);
      drawInspector(right);
      drawChooser();  // after the canvas and side panels so it sits on top and takes the mouse
    } else {
      if (drag != Drag::None) drag = Drag::None;
      panButton = PanButton::None;
      if (front->page() == FrontPanel::Clip) drawClipTransport(all);
      else front->drawPage(all);
    }
    drawBottom(bottom);
    front->drawPageStrip(strip);
    drawTopBar(top);  // last: its drop-downs open over everything
    drawToast(all);
  }

  bool recording() const { return inst.recorder().recording(); }

  void startRecording() {
    if (recording()) return;
    sv.clip->stop();
    inst.recorder().start();
    say(L"Recording. Ctrl+R stops.");
  }

  // Stop, save the take to the Recordings folder and load it into the transport.
  void stopRecording() {
    if (!recording()) return;
    auto take = inst.stopRecording();
    if (!take) {
      say(L"Nothing was recorded");
      return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t stamp[64];
    std::swprintf(stamp, std::size(stamp), L"Take %04u-%02u-%02u %02u%02u%02u", unsigned(t.wYear), unsigned(t.wMonth),
                  unsigned(t.wDay), unsigned(t.wHour), unsigned(t.wMinute), unsigned(t.wSecond));
    bool saved = false;
    std::filesystem::path path;
    if (!sv.recordingsDir.empty()) {
      std::error_code ec;
      std::filesystem::create_directories(sv.recordingsDir, ec);
      path = sv.recordingsDir / (std::wstring(stamp) + L".midi2");
      for (int n = 2; std::filesystem::exists(path, ec); ++n)
        path = sv.recordingsDir / (std::wstring(stamp) + L" (" + std::to_wstring(n) + L").midi2");
      saved = writeBytes(path, writeMidiClip(*take));
    }
    sv.clip->load(std::move(take));
    clipError.clear();
    if (saved) {
      clipName = path.filename().wstring();
      say(L"Saved to Recordings\\" + clipName, 5);
    } else {
      clipName = std::wstring(stamp) + L" (unsaved)";
      say(L"Couldn’t save the take to the Recordings folder. Use Save As.", 6);
    }
  }

  void toggleRecording() {
    if (recording()) stopRecording();
    else startRecording();
  }

  void loadClip(const std::filesystem::path& path) {
    stopRecording();
    front->setPage(FrontPanel::Clip);
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto end = in.tellg();
    if (end < 0) {
      clipError = L"Couldn’t open " + path.filename().wstring();
      return;
    }
    if (static_cast<uintmax_t>(static_cast<std::streamoff>(end)) > std::numeric_limits<size_t>::max()) {
      clipError = L"This clip is too large to open.";
      return;
    }
    try {
      std::vector<uint8_t> bytes(static_cast<size_t>(end));
      in.seekg(0);
      if (!bytes.empty() && !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        clipError = L"Couldn’t read " + path.filename().wstring();
        return;
      }
      auto clip = std::make_shared<MidiClip>();
      std::string error;
      if (!parseMidiFile(bytes.data(), bytes.size(), *clip, error)) {
        clipError = path.filename().wstring() + L"  ·  " + W(error);
        return;
      }
      auto name = path.filename().wstring();
      sv.clip->load(std::move(clip));
      clipName.swap(name);
      clipError.clear();
    } catch (const std::bad_alloc&) {
      clipError = L"There isn’t enough memory to open this clip.";
    } catch (const std::length_error&) {
      clipError = L"This clip is too large to open.";
    }
  }

  void openClip() {
    stopRecording();
    ComPtr<IFileOpenDialog> dialog;
    const auto failed = [this] { clipError = L"Couldn’t open the MIDI file picker."; };
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
      failed();
      return;
    }
    const COMDLG_FILTERSPEC filters[] = {{L"MIDI files (*.mid; *.midi; *.midi2)", L"*.mid;*.midi;*.midi2"},
                                         {L"MIDI 2.0 Clip (*.midi2)", L"*.midi2"},
                                         {L"Standard MIDI File (*.mid; *.midi)", L"*.mid;*.midi"},
                                         {L"All files", L"*.*"}};
    dialog->SetTitle(L"Open MIDI File");
    dialog->SetFileTypes(UINT(std::size(filters)), filters);
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options)))
      dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_NOCHANGEDIR);
    const HRESULT shown = dialog->Show(hwnd);
    if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
    ComPtr<IShellItem> item;
    PWSTR file = nullptr;
    if (FAILED(shown) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &file))) {
      failed();
      return;
    }
    std::filesystem::path path(file);
    CoTaskMemFree(file);
    loadClip(path);
  }

  // The Monitor page's EXPORT: pick a file, then write what the list shows.
  void exportMonitorLog() {
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
      say(L"Couldn’t open the save dialog.");
      return;
    }
    const COMDLG_FILTERSPEC filters[] = {{L"CSV (*.csv)", L"*.csv"}};
    dialog->SetTitle(L"Export MIDI Log");
    dialog->SetFileTypes(UINT(std::size(filters)), filters);
    dialog->SetDefaultExtension(L"csv");
    dialog->SetFileName(MonitorView::exportFileName().c_str());
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options)))
      dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_NOCHANGEDIR);
    const HRESULT shown = dialog->Show(hwnd);
    if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
    ComPtr<IShellItem> item;
    PWSTR file = nullptr;
    if (FAILED(shown) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &file))) {
      say(L"Couldn’t open the save dialog.");
      return;
    }
    const std::filesystem::path path(file);
    CoTaskMemFree(file);
    std::wstring error;
    if (!front->monitorView().exportTo(path, &error)) say(error, 6);
  }

  void saveClipAs() {
    const MidiClip* clip = sv.clip->clip();
    if (!clip || recording()) return;
    ComPtr<IFileSaveDialog> dialog;
    const auto failed = [this] { clipError = L"Couldn’t open the save dialog."; };
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
      failed();
      return;
    }
    const COMDLG_FILTERSPEC filters[] = {{L"MIDI 2.0 Clip (*.midi2)", L"*.midi2"},
                                         {L"Standard MIDI File (*.mid)", L"*.mid"}};
    dialog->SetTitle(L"Save MIDI File");
    dialog->SetFileTypes(UINT(std::size(filters)), filters);
    dialog->SetFileTypeIndex(1);
    dialog->SetDefaultExtension(L"midi2");
    std::wstring stem = std::filesystem::path(clipName).stem().wstring();
    const auto unsaved = stem.find(L" (unsaved)");
    if (unsaved != std::wstring::npos) stem.erase(unsaved);
    if (!stem.empty()) dialog->SetFileName(stem.c_str());
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options)))
      dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_NOCHANGEDIR);
    const HRESULT shown = dialog->Show(hwnd);
    if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
    ComPtr<IShellItem> item;
    PWSTR file = nullptr;
    if (FAILED(shown) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &file))) {
      failed();
      return;
    }
    std::filesystem::path path(file);
    CoTaskMemFree(file);
    const bool midi1 = isMidi1Extension(path);
    if (!writeBytes(path, midi1 ? writeStandardMidiFile(*clip) : writeMidiClip(*clip))) {
      clipError = L"Couldn’t write " + path.filename().wstring();
      return;
    }
    clipError.clear();
    clipName = path.filename().wstring();
    if (midi1 && hasPerNoteExpression(*clip)) say(L"Saved. Per-note expression isn’t kept in .mid files.", 6);
    else say(L"Saved " + clipName);
  }

  void drawClipTransport(Rect bounds) {
    const bool narrow = bounds.w < 950;
    cutTop(bounds, 6);
    const Rect panel = cutTop(bounds, narrow ? 84.f : 52.f, 8).inset(12, 0);
    ui.panelBox(panel);
    Rect row = panel.inset(12, 10);
    Rect fileRow = narrow ? cutTop(row, 30, 6) : row;

    const bool rec = recording();
    const MidiClip* clip = rec ? nullptr : sv.clip->clip();
    const std::wstring_view status = rec ? L"Recording…" : clip ? std::wstring_view(clipName) : L"No file loaded";
    if (ui.button(id("clip-save"), cutRight(fileRow, 82, 6), L"Save As…", false, clip != nullptr))
      clipDialog = ClipDialog::SaveAs;
    if (clip && ui.isHot(id("clip-save"))) ui.tooltip(L"Save the loaded file as MIDI 2.0 or Standard MIDI");
    if (ui.chip(id("clip-rec"), cutRight(fileRow, 112, 12), rec ? L"Stop recording" : L"Record", rec, th::bad))
      toggleRecording();
    if (ui.isHot(id("clip-rec")))
      ui.tooltip(rec ? L"Stop and save the recording (Ctrl+R)" : L"Record what you play (Ctrl+R)");

    constexpr float openWidth = 78, infoGap = 10;
    const float infoWidth = narrow ? fileRow.w - openWidth - infoGap : std::min(row.w * 0.21f, 290.f);
    Rect info = cutLeft(fileRow, infoWidth, infoGap);
    gfx.text(L"MIDI FILE", cutTop(info, 14), Font::Header, th::copper);
    gfx.text(status, info, Font::Bold, rec ? th::bad : clip ? th::text : th::dim);
    const uint64_t fileInfo = id("clip-filename");
    if (clip && ui.hit(fileInfo, info)) ui.tooltip(clipName);

    if (ui.button(id("clip-open"), cutLeft(fileRow, openWidth, narrow ? 0.f : 14.f), L"Open…", !clip && !rec))
      clipDialog = ClipDialog::Open;
    if (ui.isHot(id("clip-open"))) ui.tooltip(L"Open a .mid, .midi or .midi2 file (Ctrl+O)");
    if (!narrow) row = fileRow;

    const bool playing = sv.clip->playing();
    if (ui.button(id("clip-play"), cutLeft(row, 65, 5), playing ? L"Pause" : L"Play", playing, clip != nullptr))
      sv.clip->toggle();
    if (clip && ui.isHot(id("clip-play"))) ui.tooltip(L"Play or pause the MIDI file (Space)");
    if (ui.button(id("clip-stop"), cutLeft(row, 52, 12), L"Stop", false, clip != nullptr)) sv.clip->stop();
    if (clip && ui.isHot(id("clip-stop"))) ui.tooltip(L"Stop playback and return to the start");

    const Rect time = cutRight(row, 124, 8);
    if (rec) {
      const double position = inst.recorder().elapsed(inst.clockMicros());
      gfx.text(L"Recording time starts with your first MIDI input", row, Font::Small, th::dim);
      gfx.text(clipTime(position), time, Font::Mono, th::bad, HA::R);
    } else if (clip) {
      double position = std::clamp(sv.clip->position(), 0.0, clip->duration);
      const Rect line{row.x + 5, row.cy() - 2, row.w - 10, 4};
      const uint64_t seek = id("clip-seek");
      const bool seekable = clip->duration > 0 && line.w > 0;
      const bool hot = seekable && ui.hit(seek, row);
      if (seekable) {
        if (hot) {
          ui.cursor = IDC_HAND;
          ui.tooltip(L"Click or drag to jump to a position in the file");
        }
        ui.pressedOn(seek);
        if (ui.isActive(seek) && (ui.in.down || ui.in.released)) {
          ui.cursor = IDC_SIZEWE;
          position = clip->duration * std::clamp((ui.in.mx - line.x) / line.w, 0.f, 1.f);
          if (ui.in.released) sv.clip->seek(position);
        }
      }
      gfx.fillRound(line, 2, th::border);
      const float w = seekable ? line.w * float(position / clip->duration) : 0.f;
      if (w > 0) gfx.fillRound({line.x, line.y, w, line.h}, 2, th::copper);
      if (seekable) gfx.fillCircle(line.x + w, row.cy(), hot ? 5.f : 4.f, th::copper);
      gfx.text(clipTime(position) + L" / " + clipTime(clip->duration), time, Font::Mono, th::dim, HA::R);
    }
    if (clipError.empty()) return;
    const Rect error = cutTop(bounds, 24, 6).inset(12, 0);
    gfx.fillRound(error, 4, alpha(th::bad, 0.10f));
    gfx.text(clipError, error.inset(10, 0), Font::Normal, th::bad);
  }

  // ---------------------------------------------------------------- top bar
  void drawTopBar(Rect r) {
    gfx.fill(r, th::panel);
    gfx.line(r.x, r.b() - 0.5f, r.r(), r.b() - 0.5f, th::border);
    Rect row = r.inset(12, 11);

    // Brand.
    Rect brand = cutLeft(row, 96, 10);
    gfx.fillCircle(brand.x + 9, brand.cy(), 6, th::copper);
    gfx.fillCircle(brand.x + 9, brand.cy(), 2.5f, th::panel);
    gfx.text(L"ALEMBIC", Rect{brand.x + 22, brand.y, brand.w - 22, brand.h}, Font::Bold, th::text);

    // Presets.
    PresetBank& bank = inst.presets();
    const int n = bank.size();
    const int prog = inst.program();
    if (ui.button(id("prev"), cutLeft(row, 28, 4), L"‹") && n > 0) inst.loadProgram((prog - 1 + n) % n);
    std::vector<std::wstring> names;
    names.reserve(size_t(n));
    for (int i = 0; i < n; ++i) {
      wchar_t num[16];
      std::swprintf(num, 16, L"%03d  ", i + 1);
      const Preset& p = bank.at(i);
      names.push_back(num + W(p.patch.name) + (p.factory ? L"" : L"   (user)"));
    }
    std::wstring label = W(patch().name);
    if (prog >= 0 && prog < n && bank.at(prog).patch.name != patch().name) label += L"  (edited)";
    const int pick = ui.dropdown(id("presets"), cutLeft(row, 210, 4), label, names, prog);
    if (pick >= 0) inst.loadProgram(pick);
    if (ui.button(id("next"), cutLeft(row, 28, 4), L"›") && n > 0) inst.loadProgram((prog + 1) % n);
    // "+": the same list, but the pick joins this patch as another part instead of replacing it.
    {
      const uint64_t addId = id("addpreset");
      const Rect addR = cutLeft(row, 28, 8);
      if (ui.button(addId, addR, L"+", false, n > 0)) ui.openMenu(addId, addR, names);
      if (ui.isHot(addId)) ui.tooltip(L"Add a preset to this patch on the next MIDI channel");
      const int add = ui.menuResult(addId);
      if (add >= 0 && add < n) addPresetToPatch(add);
    }
    if (ui.button(id("save"), cutLeft(row, 52, 16), L"Save", true)) savePreset();
    if (ui.isHot(id("save"))) ui.tooltip(L"Save as a user preset (Ctrl+S)");

    // Voice mode.
    static const std::vector<std::wstring> modes = {L"Poly", L"Mono", L"Legato", L"Drone"};
    const int mode = ui.segmented(id("mode"), cutLeft(row, 200, 16), modes, int(patch().voiceMode));
    if (mode >= 0 && mode != int(patch().voiceMode)) {
      engine().edit().voiceMode = VoiceMode(mode);
      inst.commitEdit();
    }

    // Right side, right to left. Device pickers need ~310 DIPs; the meter
    // and the stats give way first on narrow windows.
    const bool showRecording = recording() && front->page() != FrontPanel::Clip;
    const float core = 248.f + (showRecording ? 82.f : 0.f), pickers = 310.f;
    const bool showMeter = row.w >= core + pickers + 102, showStats = row.w >= core + pickers + 102 + 142;
    if (ui.button(id("panic"), cutRight(row, 60, 8), L"Panic")) {
      sv.clip->stop();
      engine().command(Command{CommandType::Panic, 0, 0});
      say(L"All notes off, every module reset");
    }
    if (ui.isHot(id("panic"))) ui.tooltip(L"All notes off and reset every module");
    if (showRecording) {
      const std::wstring recLabel = L"REC " + recTime(inst.recorder().elapsed(inst.clockMicros()));
      if (ui.chip(id("rec-chip"), cutRight(row, 74, 8), recLabel, true, th::bad)) front->setPage(FrontPanel::Clip);
      if (ui.isHot(id("rec-chip"))) ui.tooltip(L"Recording (Ctrl+R stops). Click to open Clip Player.");
    }
    if (showMeter) drawStereoMeter(cutRight(row, 90, 12));
    static const wchar_t* profileNames[] = {L"MPE", L"Knobs", L"Clock"};
    static const wchar_t* profileTips[] = {
        L"MPE profile: lower zone, 15 member channels, 48-semitone note bend",
        L"Hardware knob profile: CC 16-23 drive the macros, CC 24 flips the page",
        L"Clock profile: follow incoming MIDI clock, start and stop"};
    for (int i = 2; i >= 0; --i) {
      Rect c = cutRight(row, i == 0 ? 52 : 58, 4);
      const bool on = inst.profileOn(size_t(i));
      if (ui.chip(id("profile", uint64_t(i)), c, profileNames[i], on, th::ci)) inst.setProfileFromUi(size_t(i), !on);
      if (ui.isHot(id("profile", uint64_t(i)))) ui.tooltip(profileTips[i]);
    }
    cutRight(row, 0, 8);
    if (showStats) drawStats(cutRight(row, 130, 12));

    // Devices fill what is left.
    const float half = (row.w - 8) * 0.5f;
    if (half > 60) {
      Rect midiR = cutLeft(row, half, 8);
      Rect audioR = row;
      drawMidiPicker(midiR);
      drawAudioPicker(audioR);
    }
  }

  void drawStats(Rect r) {
    const int lanes = patch().lanes();
    const int voices = engine().activeVoices();
    Rect a = cutTop(r, r.h * 0.5f);
    const float cpu = cpuShown * 100.f;
    gfx.text(L"CPU", Rect{a.x, a.y, 34, a.h}, Font::Tiny, th::faint);
    Rect bar{a.x + 36, a.cy() - 2, a.w - 84, 4};
    gfx.fill(bar, th::ghost);
    gfx.fill(Rect{bar.x, bar.y, bar.w * std::clamp(cpuShown, 0.f, 1.f), bar.h},
             cpuShown > 0.8f ? th::bad : (cpuShown > 0.5f ? th::warn : th::ok));
    gfx.text(fmt(L"%.0f%%", cpu), Rect{a.r() - 44, a.y, 44, a.h}, Font::MonoSmall, th::dim, HA::R);
    gfx.text(L"VOICES", Rect{r.x, r.y, 44, r.h}, Font::Tiny, th::faint);
    for (int i = 0; i < std::min(lanes, 16); ++i)
      gfx.fill(Rect{r.x + 46 + float(i) * 5.5f, r.cy() - 3, 4, 6}, i < voices ? th::copper : th::ghost);
    const uint32_t ov = engine().overruns();
    if (ov > 0) gfx.text(fmt(L"%.0f late", double(ov)), Rect{r.r() - 50, r.y, 50, r.h}, Font::Tiny, th::warn, HA::R);
  }

  void drawStereoMeter(Rect r) {
    gfx.text(L"OUT", Rect{r.x, r.y, 26, r.h}, Font::Tiny, th::faint);
    Rect m{r.x + 28, r.y + 4, r.w - 28, r.h - 8};
    meterBar(Rect{m.x, m.y, m.w, m.h * 0.5f - 1}, peakL);
    meterBar(Rect{m.x, m.cy() + 1, m.w, m.h * 0.5f - 1}, peakR);
  }

  // A horizontal peak meter, -60..+3 dB; amber past -6 dB, red near full scale.
  void meterBar(Rect b, float v) {
    gfx.fill(b, th::inset);
    const float db = 20.f * std::log10(std::max(v, 1e-5f));
    const float x = std::clamp((db + 60.f) / 63.f, 0.f, 1.f);
    gfx.fillGradientH(Rect{b.x, b.y, b.w * x, b.h}, th::ok, v > 0.89f ? th::bad : (v > 0.5f ? th::warn : th::ok));
  }

  void drawMidiPicker(Rect r) {
    if (!sv.midi) {
      gfx.text(L"MIDI unavailable", r, Font::Small, th::faint);
      return;
    }
    std::vector<std::wstring> items{L"All MIDI inputs"};
    int checked = sv.midiId.empty() ? 0 : -1;
    for (size_t i = 0; i < midiEndpoints.size(); ++i) {
      const auto& e = midiEndpoints[i];
      items.push_back(e.name + L"   " + (e.nativeUmp ? L"MIDI 2.0" : L"MIDI 1.0") + (e.canSend ? L"" : L", no reply port"));
      if (e.id == sv.midiId) checked = int(i) + 1;
    }
    std::wstring label = L"MIDI: ";
    const bool serviceRunning = sv.midi->serviceRunning();
    if (!serviceRunning) {
      label = L"MIDI service stopped";
    } else if (sv.midiId.empty()) {
      label += L"all inputs (" + std::to_wstring(openInputs.size()) + L")";
    } else {
      std::wstring name = midiName.empty() ? sv.midiId : midiName;
      for (const auto& e : midiEndpoints)
        if (e.id == sv.midiId) name = e.name;
      label = openInputs.empty() ? L"Not connected: " + name : label + name;
    }
    const int pick = ui.dropdown(id("midi"), r, label, items, checked);
    if (ui.isHot(id("midi"))) ui.tooltip(L"Backend: " + sv.midi->backendName());
    if (pick >= 0) {
      const std::wstring idw = pick == 0 ? L"" : midiEndpoints[size_t(pick - 1)].id;
      std::wstring err;
      if (sv.switchMidi && !sv.switchMidi(idw, &err)) say(L"MIDI: " + err, 6);
      sv.midiId = idw;
      midiName = pick == 0 ? L"" : midiEndpoints[size_t(pick - 1)].name;
      openInputs = sv.midi->openSources();  // main published them to the instrument
      discovered.clear();
      discoverEndpoints(false);
    }
  }

  void drawAudioPicker(Rect r) {
    if (!sv.audio) {
      gfx.text(L"Audio unavailable", r, Font::Small, th::faint);
      return;
    }
    std::vector<std::wstring> items{L"System default output"};
    int checked = sv.audioId.empty() ? 0 : -1;
    for (size_t i = 0; i < audioDevices.size(); ++i) {
      items.push_back(audioDevices[i].name);
      if (audioDevices[i].id == sv.audioId) checked = int(i) + 1;
    }
    const AudioStatus st = sv.audio->status();
    std::wstring label = L"Audio: " + (st.running ? st.deviceName : std::wstring(L"stopped"));
    const int pick = ui.dropdown(id("audio"), r, label, items, checked);
    if (ui.isHot(id("audio"))) {
      wchar_t b[200];
      std::swprintf(b, 200, L"%ls, %.0f Hz, period %d frames, %llu glitches", st.format.c_str(), double(st.sampleRate),
                    st.periodFrames, static_cast<unsigned long long>(st.glitches));
      ui.tooltip(st.error.empty() ? std::wstring(b) : st.error);
    }
    if (pick >= 0) {
      const std::wstring idw = pick == 0 ? L"" : audioDevices[size_t(pick - 1)].id;
      std::wstring err;
      if (sv.switchAudio && !sv.switchAudio(idw, &err)) say(L"Audio: " + err, 6);
      sv.audioId = idw;
    }
  }

  void savePreset() {
    std::string err;
    const int at = inst.presets().saveUser(patch(), &err);
    if (at < 0)
      say(L"Couldn't save: " + W(err), 6);
    else
      say(L"Saved “" + W(patch().name) + L"” to " + inst.presets().userFolder().wstring());
  }

  // Top bar "+": merges preset `index` into this patch as more parts (Instrument::addPreset),
  // then selects what came in and frames it with the Final Output that mixes it.
  bool addPresetToPatch(int index) {
    if (index < 0 || index >= inst.presets().size()) return false;
    const std::wstring name = W(inst.presets().at(index).patch.name);
    std::set<std::string> before;
    for (const auto& m : patch().modules) before.insert(m.id);
    const PresetMerge r = inst.addPreset(index);
    if (!r.ok) {
      say(L"Couldn't add " + name + L": " + (r.error.empty() ? std::wstring(L"nothing changed") : W(r.error)), 6);
      return false;
    }
    // The merge committed a new module list: work from ids only.
    restoreModuleFocus();
    const Patch& p = patch();
    std::vector<std::string> added, framed;
    for (const auto& m : p.modules) {
      if (before.count(m.id)) continue;
      framed.push_back(m.id);
      if (m.type != "io.final") added.push_back(m.id);  // a new Final Output mixes both presets
    }
    if (const PatchModule* fin = p.finalOutput())
      if (std::find(framed.begin(), framed.end(), fin->id) == framed.end()) framed.push_back(fin->id);
    if (!added.empty()) {
      // Selected together, so one drag moves the whole preset (and Delete takes it out again).
      selection = added;
      setPrimary(p.find(r.firstNoteIn) ? r.firstNoteIn : added.front());
      selectedCable = -1;
    }
    frameModules(framed);
    std::wstring msg = L"Added " + name;
    if (r.channel > 0) msg += L" on channel " + std::to_wstring(r.channel);
    if (r.finalChannel >= 0)
      msg += (r.channel > 0 ? L", Final Output " : L" on Final Output ") + std::to_wstring(r.finalChannel + 1);
    if (!r.problems.empty())
      msg += L" (dropped " + std::to_wstring(r.problems.size()) +
             (r.problems.size() == 1 ? L" invalid item)" : L" invalid items)");
    say(msg, 5);
    return true;
  }

  // ---------------------------------------------------------------- canvas
  float cx(float x) const { return canvasRect.x + panX + x * zoom; }
  float cy(float y) const { return canvasRect.y + panY + y * zoom; }
  float toCanvasX(float sx) const { return (sx - canvasRect.x - panX) / zoom; }
  float toCanvasY(float sy) const { return (sy - canvasRect.y - panY) / zoom; }

  bool plainClick() const { return !ui.in.shift && !ui.in.ctrl && !ui.in.alt; }

  float cardExtraHeight(const PatchModule& m) const {
    return m.id == moduleFocus.module ? moduleFocus.extraHeight : 0.f;
  }

  Rect cardBounds(const PatchModule& m, const ModuleDef& d) const {
    return {m.x, m.y, patchCardWidth(d), patchCardHeight(d) + cardExtraHeight(m)};
  }

  Rect focusedControlsRect(const PatchModule& m, const ModuleDef& d) const {
    const float width = patchCardWidth(d) * zoom - 2.f * kFocusInsetX;
    if (width <= 0.f || d.params.empty()) return {};
    const float top = cy(m.y + focusControlsTop(d)) + kFocusInsetY;
    const float bottom = cy(m.y + focusControlsBottom(d) + cardExtraHeight(m)) - kFocusInsetY;
    return {cx(m.x) + kFocusInsetX, top, width, std::max(0.f, bottom - top)};
  }

  void frameFocusedModule(const PatchModule& m, const ModuleDef& d) {
    constexpr float pad = 24.f, minControls = 150.f;
    const float w = patchCardWidth(d), baseH = patchCardHeight(d);
    const float contentH = canvasRect.h - 40.f;
    const float maxH = std::max(1.f, contentH - 2.f * pad);
    const float maxZoom = std::clamp((canvasRect.w - 2.f * pad) / w, kMinCanvasZoom, 2.f);
    const float wanted = front->focusedControlsHeight(d, w * maxZoom - 2.f * kFocusInsetX);
    const float spare = focusControlsBottom(d) - focusControlsTop(d);
    if (wanted > 0.f) {
      const float chrome = baseH - spare;
      const float reserve = std::min(wanted, minControls) + 2.f * kFocusInsetY;
      zoom = std::clamp((maxH - reserve) / chrome, kMinCanvasZoom, maxZoom);
      const float width = w * zoom - 2.f * kFocusInsetX;
      const float preferred = front->focusedControlsHeight(d, width) + 2.f * kFocusInsetY;
      const float available = maxH - chrome * zoom;
      moduleFocus.extraHeight = std::max(0.f, std::min(preferred, available) / zoom - spare);
    } else {
      zoom = std::clamp(maxH / baseH, kMinCanvasZoom, maxZoom);
      moduleFocus.extraHeight = 0.f;
    }
    moduleFocus.canvasWidth = canvasRect.w;
    moduleFocus.canvasHeight = canvasRect.h;
    panX = canvasRect.w * 0.5f - (m.x + w * 0.5f) * zoom;
    panY = contentH * 0.5f - (m.y + (baseH + moduleFocus.extraHeight) * 0.5f) * zoom;
  }

  void focusModule(const std::string& mid) {
    const PatchModule* m = patch().find(mid);
    const ModuleDef* d = m ? findModule(m->type) : nullptr;
    if (!d) return;
    moduleFocus = {mid, inst.patchLoadRevision(), panX, panY, zoom};
    frameFocusedModule(*m, *d);
  }

  void restoreModuleFocus() {
    if (moduleFocus.module.empty()) return;
    ui.dismissPopup();
    panX = moduleFocus.panX;
    panY = moduleFocus.panY;
    zoom = moduleFocus.zoom;
    moduleFocus = {};
  }

  const PatchModule* focusedModule() const {
    return moduleFocus.module.empty() ? nullptr : patch().find(moduleFocus.module);
  }

  void refreshModuleFocus() {
    if (moduleFocus.module.empty()) return;
    const PatchModule* m = focusedModule();
    const ModuleDef* d = m ? findModule(m->type) : nullptr;
    if (!d || moduleFocus.patchRevision != inst.patchLoadRevision()) {
      restoreModuleFocus();
    } else if (moduleFocus.canvasWidth != canvasRect.w || moduleFocus.canvasHeight != canvasRect.h) {
      frameFocusedModule(*m, *d);
    }
  }

  void trackFocusClick() {
    const PatchModule* m = focusedModule();
    const ModuleDef* d = m ? findModule(m->type) : nullptr;
    if (!d) return;
    if (ui.in.pressed) {
      moduleFocus.pressedOutside = false;
      if (!plainClick() || chooser.open || ui.mouseBlocked()) return;
      const float sx = ui.in.mx, sy = ui.in.my;
      const Rect card = cardBounds(*m, *d);
      if (canvasRect.contains(sx, sy) && card.contains(toCanvasX(sx), toCanvasY(sy))) return;
      const Jack* jack = jackAt(sx, sy, false);
      if (!jack) jack = jackAt(sx, sy, true);
      if (jack && jack->module == m->id) return;
      moduleFocus.pressedOutside = true;
      moduleFocus.pressX = sx;
      moduleFocus.pressY = sy;
    }
    if (moduleFocus.pressedOutside) {
      const float moved = std::hypot(ui.in.mx - moduleFocus.pressX, ui.in.my - moduleFocus.pressY);
      if (!plainClick() || moved > kClickSlop) moduleFocus.pressedOutside = false;
    }
  }

  const Jack* jackAt(float sx, float sy, bool wantInput) const {
    if (!canvasRect.contains(sx, sy)) return nullptr;
    const float x = toCanvasX(sx), y = toCanvasY(sy);
    const PatchModule* card = cardAt(sx, sy);
    const Jack* best = nullptr;
    float bestD = std::clamp(7.f / zoom, 9.f, 15.f);
    const Jack* foreground = nullptr;
    float foregroundD = bestD;
    for (auto it = jacks.rbegin(); it != jacks.rend(); ++it) {
      const Jack& j = *it;
      if (j.input != wantInput) continue;
      const float d = std::hypot(j.pos.x - x, j.pos.y - y);
      if (j.module == moduleFocus.module && d < foregroundD) {
        foregroundD = d;
        foreground = &j;
      }
      if (card && card->id != j.module) continue;
      if (d < bestD) {
        bestD = d;
        best = &j;
      }
    }
    return foreground ? foreground : best;
  }

  // The signal port whose Amount knob (amount) or label is under the mouse. Only a plugged
  // port has a knob; over an unplugged one's empty slot the press goes to the card.
  const Jack* signalPortAt(float sx, float sy, bool amount) const {
    const PatchModule* card = cardAt(sx, sy);
    if (!card) return nullptr;
    const float x = toCanvasX(sx), y = toCanvasY(sy);
    for (const auto& j : jacks) {
      if (j.module != card->id || j.kind() == PortKind::Audio) continue;
      if (amount && !jackConnected(j)) continue;
      const Rect r = amount ? j.amountRect() : j.signalLabelRect();
      if (r.contains(x, y)) return &j;
    }
    return nullptr;
  }

  const Jack* findJack(const std::string& module, const std::string& port, bool input) const {
    for (const auto& j : jacks)
      if (j.input == input && j.module == module && j.port() == port) return &j;
    return nullptr;
  }

  void buildJacks() {
    jacks.clear();
    for (const auto& m : patch().modules) {
      const ModuleDef* d = findModule(m.type);
      if (!d) continue;
      for (bool input : {true, false}) {
        const auto& ports = input ? d->inputs : d->outputs;
        for (size_t i = 0; i < ports.size(); ++i) {
          const auto pos = jackPosition(*d, i, input, cardExtraHeight(m));
          jacks.push_back({m.id, &ports[i], input, pt(m.x + pos.x, m.y + pos.y)});
        }
      }
    }
  }

  std::vector<PathPiece> cablePieces;  // drawCable's scratch

  // One stroke over the whole route, so halos, dashes and the flow animation run on
  // round corners unbroken.
  void drawCable(const CablePath& path, Color color, float width, ID2D1StrokeStyle* style = nullptr) {
    if (path.empty()) return;
    cablePieces.clear();
    for (const auto& s : path) cablePieces.push_back({pt(s.c1.x, s.c1.y), pt(s.c2.x, s.c2.y), pt(s.b.x, s.b.y), s.line});
    gfx.strokePath(pt(path.front().a.x, path.front().a.y), cablePieces.data(), cablePieces.size(), color, width, style);
  }

  // The card a socket sits on, which its cable is routed around.
  bool jackCard(const Jack& j, PatchRect& card) const {
    const PatchModule* m = patch().find(j.module);
    const ModuleDef* d = m ? findModule(m->type) : nullptr;
    if (!d) return false;
    const Rect r = cardBounds(*m, *d);
    card = {r.x, r.y, r.w, r.h};
    return true;
  }

  // Every card, for cables to steer round, and the routes made among them: both kept
  // until a card is added, removed, moved or resized, so a still patch routes nothing.
  mutable std::vector<PatchRect> cableObstacles;
  mutable uint64_t cableObstaclesKey = 0;
  mutable std::unordered_map<std::string, CablePath> cableRoutes;  // "from\x1fport\x1fto\x1fport"
  const std::vector<PatchRect>& allCards() const {
    const Patch& p = patch();
    uint64_t key = 1469598103934665603ull ^ p.modules.size();
    const auto mixIn = [&key](size_t v) { key = (key ^ v) * 1099511628211ull; };
    for (const auto& m : p.modules) {
      mixIn(std::hash<std::string>{}(m.id));
      mixIn(std::hash<std::string>{}(m.type));
      mixIn(std::hash<float>{}(m.x));
      mixIn(std::hash<float>{}(m.y));
      mixIn(std::hash<float>{}(cardExtraHeight(m)));
    }
    if (key != cableObstaclesKey || cableObstacles.empty()) {
      cableObstaclesKey = key;
      cableObstacles.clear();
      cableRoutes.clear();
      for (const auto& m : p.modules)
        if (const ModuleDef* d = findModule(m.type)) {
          const Rect r = cardBounds(m, *d);
          cableObstacles.push_back({r.x, r.y, r.w, r.h});
        }
    }
    return cableObstacles;
  }

  // A cable from output `from` to input `to`, as drawn, hit tested and scored by Tidy.
  CablePath cableBetween(const Jack& from, const Jack& to) const {
    const auto& cards = allCards();
    std::string key = from.module + '\x1f' + from.port() + '\x1f' + to.module + '\x1f' + to.port();
    const auto it = cableRoutes.find(key);
    // (Jacks are rebuilt once a frame, so a cached route must also start and end on them.)
    if (it != cableRoutes.end() && !it->second.empty() && it->second.front().a.x == from.pos.x &&
        it->second.front().a.y == from.pos.y && it->second.back().b.x == to.pos.x && it->second.back().b.y == to.pos.y)
      return it->second;
    PatchRect a, b;
    const bool hasA = jackCard(from, a), hasB = jackCard(to, b);
    CablePath path = patchCableRoute(patchPoint(from.pos), patchPoint(from.normal()), patchPoint(to.pos),
                                     patchPoint(to.normal()), hasA ? &a : nullptr, hasB ? &b : nullptr,
                                     patchCableLane(from.module, from.port()), cards.data(), cards.size());
    if (cableRoutes.size() > 4096) cableRoutes.clear();
    cableRoutes.insert_or_assign(std::move(key), path);
    return path;
  }

  // The cable being dragged: its free end arrives facing the fixed socket, or as the
  // socket under the mouse would. Over a socket it is the cable a drop would make.
  CablePath looseCable(const Jack& fixed, D2D1_POINT_2F free, const Jack* target = nullptr) const {
    if (target) return fixed.input ? cableBetween(*target, fixed) : cableBetween(fixed, *target);
    PatchRect card;
    const PatchRect* own = jackCard(fixed, card) ? &card : nullptr;
    const PatchPoint looseNormal = patchPoint(jackNormal(fixed.kind(), !fixed.input));
    const auto& cards = allCards();
    if (fixed.input)
      return patchCableRoute(patchPoint(free), looseNormal, patchPoint(fixed.pos), patchPoint(fixed.normal()), nullptr,
                             own, 0, cards.data(), cards.size());
    return patchCableRoute(patchPoint(fixed.pos), patchPoint(fixed.normal()), patchPoint(free), looseNormal, own,
                           nullptr, patchCableLane(fixed.module, fixed.port()), cards.data(), cards.size());
  }

  void drawGrid(const Rect& r) {
    const float step = 40.f * zoom;
    if (step < 8) return;
    const float ox = std::fmod(panX, step), oy = std::fmod(panY, step);
    for (float x = r.x + ox; x < r.r(); x += step) gfx.line(x, r.y, x, r.b(), th::grid);
    for (float y = r.y + oy; y < r.b(); y += step) gfx.line(r.x, y, r.r(), y, th::grid);
  }

  void drawCanvas(Rect r) {
    const uint64_t cid = id("canvas");
    refreshModuleFocus();
    buildJacks();
    syncSelection();
    const Patch& p = patch();
    const bool hadFocus = focusedModule() != nullptr;
    bool overControls = false;
    if (const PatchModule* m = focusedModule()) {
      if (const ModuleDef* d = findModule(m->type))
        overControls = r.contains(ui.in.mx, ui.in.my) && focusedControlsRect(*m, *d).contains(ui.in.mx, ui.in.my);
    }
    const bool hot = !overControls && ui.hit(cid, r);

    // ---- input ----
    trackFocusClick();
    if (drag == Drag::Amount && amountPressRevision != inst.patchLoadRevision()) drag = Drag::None;
    if (hot && ui.in.wheel != 0 && drag == Drag::None && panButton == PanButton::None) {
      const float before = zoom;
      zoom = std::clamp(zoom * std::pow(1.12f, ui.in.wheel), kMinCanvasZoom, 2.0f);
      // Keep the point under the mouse still.
      const float mx = ui.in.mx - r.x, my = ui.in.my - r.y;
      panX = mx - (mx - panX) * zoom / before;
      panY = my - (my - panY) * zoom / before;
      ui.in.wheel = 0;
    }
    if (hot && ui.pressedOn(cid)) beginCanvasDrag(p);
    if (ui.isActive(cid) && (ui.in.down || (ui.in.released && drag == Drag::Amount))) continueCanvasDrag();
    if (drag != Drag::None && dragMoved) moduleFocus.pressedOutside = false;
    if (drag == Drag::Module && dragMoved) buildJacks();
    if (drag != Drag::None && (ui.in.released || !ui.in.down)) endCanvasDrag();
    panGesture(p, hot);
    if (moduleFocus.pressedOutside && ui.in.released) restoreModuleFocus();
    const PatchModule* focus = focusedModule();
    if (hadFocus != (focus != nullptr)) buildJacks();
    const Jack* hotAmount = nullptr;
    if (hot && drag == Drag::None && !panning) {
      hotAmount = signalPortAt(ui.in.mx, ui.in.my, true);
      if (hotAmount) {
        ui.cursor = IDC_SIZENS;
        ui.tooltip(W(hotAmount->spec->name) + L" Amount · Drag up/down · Double-click for 0%");
      } else {
        const Jack* j = jackAt(ui.in.mx, ui.in.my, false);
        if (!j) j = jackAt(ui.in.mx, ui.in.my, true);
        if (j) ui.cursor = IDC_HAND;
        if (!j) j = signalPortAt(ui.in.mx, ui.in.my, false);
        if (j) ui.tooltip(W(j->spec->name) + L"  ·  " + kindName(j->kind()) + (j->input ? L" in" : L" out"));
      }
    }

    // ---- draw ----
    gfx.fill(r, th::bg);
    gfx.pushClip(r);
    drawGrid(r);
    const D2D1::Matrix3x2F canvasTransform =
        D2D1::Matrix3x2F::Scale(zoom, zoom) * D2D1::Matrix3x2F::Translation(r.x + panX, r.y + panY);
    cur->SetTransform(canvasTransform);

    // Hovering a card (or one of its sockets) brings its cables forward and dims the rest,
    // the way focus does, so one module's wiring can be read out of a busy patch.
    std::string hoverModule;
    if (!focus && hot && drag == Drag::None && !panning && !chooser.open) {
      if (const Jack* j = jackAt(ui.in.mx, ui.in.my, false)) hoverModule = j->module;
      else if (const Jack* k = jackAt(ui.in.mx, ui.in.my, true)) hoverModule = k->module;
      else if (const PatchModule* m = cardAt(ui.in.mx, ui.in.my)) hoverModule = m->id;
    }
    const auto isRelated = [&](const std::string& from, const std::string& to) {
      if (focus) return from == focus->id || to == focus->id;
      return hoverModule.empty() || from == hoverModule || to == hoverModule;
    };
    const bool dimming = focus || !hoverModule.empty();
    // Draw order: dimmed first, then longest to shortest, so short local cables stay on
    // top of long runs and highlighted ones are on top of everything.
    struct Order {
      size_t index;
      bool front;
      float length;
    };
    auto drawOrder = [&](size_t count, auto ends) {
      std::vector<Order> order;
      order.reserve(count);
      for (size_t i = 0; i < count; ++i) {
        const auto [a, b, front] = ends(i);
        if (!a || !b) continue;
        order.push_back({i, front, std::hypot(b->pos.x - a->pos.x, b->pos.y - a->pos.y)});
      }
      std::stable_sort(order.begin(), order.end(), [](const Order& x, const Order& y) {
        return x.front != y.front ? !x.front : x.length > y.length;
      });
      return order;
    };
    struct Ends {
      const Jack* a;
      const Jack* b;
      bool front;
    };

    // Older modulation routes end at the same parameter socket as a regular CV cable.
    const auto routeEnds = [&](size_t i) {
      const ModRoute& mr = p.mods[i];
      const bool sel = mr.to.module == selected || mr.from.module == selected;
      return Ends{findJack(mr.from.module, mr.from.port, false), findJack(mr.to.module, paramPortKey(mr.to.port), true),
                  sel || (dimming && isRelated(mr.from.module, mr.to.module))};
    };
    const auto drawRoute = [&](const Order& o) {
      const ModRoute& mr = p.mods[o.index];
      const auto [a, b, front] = routeEnds(o.index);
      const bool sel = mr.to.module == selected || mr.from.module == selected;
      const bool related = isRelated(mr.from.module, mr.to.module);
      const Color color = alpha(th::mod, related ? (sel || (dimming && related) ? 0.9f : 0.55f) : 0.2f);
      drawCable(cableBetween(*a, *b), color, sel ? 2.f : 1.5f, gfx.dashed());
      const float x = b->pos.x, y = b->pos.y;
      gfx.line(x - 3.5f, y - 10.f, x, y - 6.f, color, 1.5f);
      gfx.line(x + 3.5f, y - 10.f, x, y - 6.f, color, 1.5f);
    };

    // Cables lie under the card bodies; sockets and Amount controls are drawn over both.
    const float flowPhase = float(std::fmod(ui.time * 0.8, 1.0));
    const auto cableEnds = [&](size_t i) {
      const Cable& c = p.cables[i];
      if (int(i) == detachedCable && dragMoved) return Ends{nullptr, nullptr, false};
      return Ends{findJack(c.from.module, c.from.port, false), findJack(c.to.module, c.to.port, true),
                  int(i) == selectedCable || (dimming && isRelated(c.from.module, c.to.module))};
    };
    const auto drawPatchCable = [&](const Order& o) {
      const Cable& c = p.cables[o.index];
      const auto [a, b, front] = cableEnds(o.index);
      const CablePath curve = cableBetween(*a, *b);
      const Color col = kindColor(a->kind());
      const bool sel = int(o.index) == selectedCable;
      const bool related = isRelated(c.from.module, c.to.module);
      drawCable(curve, alpha(th::bg, 0.8f), sel ? 6.f : 4.5f);
      drawCable(curve, sel ? th::text : alpha(col, related ? 0.9f : 0.25f), sel ? 3.f : 2.f);
      if (related && a->kind() == PortKind::Audio && engine().activeVoices() > 0)
        drawCable(curve, alpha(th::text, 0.25f), 1.f, gfx.flow(flowPhase));
    };

    // Layers, bottom to top: wiring, cards, sockets (with labels and Amount knobs), then a cable
    // being dragged. In focus everything else sits under a dim overlay and the focused module's
    // own wiring lies above it, under its card, still reaching the dimmed modules' sockets.
    const auto drawWiring = [&](bool focusWiring) {
      const auto keep = [&](const std::string& from, const std::string& to) {
        return !focus || (from == focus->id || to == focus->id) == focusWiring;
      };
      for (const Order& o : drawOrder(p.mods.size(), routeEnds))
        if (keep(p.mods[o.index].from.module, p.mods[o.index].to.module)) drawRoute(o);
      for (const Order& o : drawOrder(p.cables.size(), cableEnds))
        if (keep(p.cables[o.index].from.module, p.cables[o.index].to.module)) drawPatchCable(o);
    };
    drawWiring(false);

    // Cards. While a marquee is out, show what releasing it would select.
    const bool marquee = drag == Drag::Marquee && dragMoved;
    const std::vector<std::string> hits = marquee ? marqueeHits() : std::vector<std::string>{};
    for (const auto& m : p.modules) {
      if (&m == focus) continue;
      const bool inMarquee = std::find(hits.begin(), hits.end(), m.id) != hits.end();
      drawCard(m, marquee ? inMarquee || (marqueeAdd && isSelected(m.id)) : isSelected(m.id), m.id == hoverModule);
    }
    for (const auto& j : jacks)
      if (!focus || j.module != focus->id)
        if (const PatchModule* m = p.find(j.module)) drawJack(j, *m, hotAmount == &j);
    if (focus) {
      gfx.fill({toCanvasX(r.x), toCanvasY(r.y), r.w / zoom, r.h / zoom}, alpha(th::bg, 0.47f));
      drawWiring(true);
      // Light up the dimmed sockets the focused module's cables and routes plug into.
      const auto seatFarEnd = [&](const PortRef& from, const std::string& toModule, const std::string& toPort) {
        const bool fromFocus = from.module == focus->id;
        if (fromFocus == (toModule == focus->id)) return;
        if (const Jack* j = fromFocus ? findJack(toModule, toPort, true) : findJack(from.module, from.port, false))
          drawSocket(*j, true);
      };
      for (size_t i = 0; i < p.cables.size(); ++i) {
        const Cable& c = p.cables[i];
        if (int(i) != detachedCable || !dragMoved) seatFarEnd(c.from, c.to.module, c.to.port);
      }
      for (const ModRoute& mr : p.mods) seatFarEnd(mr.from, mr.to.module, paramPortKey(mr.to.port));
      drawCard(*focus, true);
      for (const auto& j : jacks)
        if (j.module == focus->id) drawJack(j, *focus, hotAmount == &j);
      // Its controls are drawn in screen space; a cable being dragged still goes over them.
      cur->SetTransform(D2D1::Matrix3x2F::Identity());
      if (const ModuleDef* d = findModule(focus->type)) {
        const Rect view = focusedControlsRect(*focus, *d);
        const float left = std::max(r.x, view.x), top = std::max(r.y, view.y);
        const Rect visible{left, top, std::min(r.r(), view.r()) - left, std::min(r.b(), view.b()) - top};
        if (visible.w > 0.f && visible.h > 0.f) {
          const PatchModule copy = *focus;
          front->drawFocusedControls(copy, *d, view, visible, moduleFocus.scroll);
        }
      }
      cur->SetTransform(canvasTransform);
    }

    // Cable being dragged.
    if ((drag == Drag::Cable || drag == Drag::CableFromInput) && (detachedCable < 0 || dragMoved)) {
      const Jack* fixed = findJack(dragPort.module, dragPort.port, drag == Drag::CableFromInput);
      if (fixed) {
        const Jack* target = jackAt(ui.in.mx, ui.in.my, !fixed->input);
        const D2D1_POINT_2F m = target ? target->pos : pt(toCanvasX(ui.in.mx), toCanvasY(ui.in.my));
        const bool overInspector = inspectorRect.contains(ui.in.mx, ui.in.my);
        drawCable(looseCable(*fixed, m, target), overInspector ? th::mod : kindColor(fixed->kind()), 2.5f);
      }
    }
    // A dropped cable waiting on the chooser: dashed, to where the new module will go.
    if (chooser.open && chooser.wire) {
      if (const Jack* fixed = findJack(chooser.port.module, chooser.port.port, !chooser.fromOutput)) {
        const D2D1_POINT_2F m = pt(chooser.dropX, chooser.dropY);
        drawCable(looseCable(*fixed, m), alpha(kindColor(fixed->kind()), 0.8f), 2.f, gfx.dashed());
        gfx.fillCircle(m.x, m.y, 3.5f, kindColor(fixed->kind()));
      }
    }

    cur->SetTransform(D2D1::Matrix3x2F::Identity());

    // Marquee, in screen space over the cards.
    if (marquee) {
      const Rect mr{std::min(marqueeX, ui.in.mx), std::min(marqueeY, ui.in.my), std::fabs(ui.in.mx - marqueeX),
                    std::fabs(ui.in.my - marqueeY)};
      gfx.fill(mr, alpha(th::copper, 0.08f));
      gfx.stroke(mr, alpha(th::copper, 0.85f), 1.f);
    }

    // Canvas overlay: hints and tools.
    Rect tools{r.x + 10, r.b() - 34, 360, 24};
    if (ui.button(id("tidy"), cutLeft(tools, 60, 6), L"Tidy")) {
      restoreModuleFocus();
      autoLayout(engine().edit());
      inst.commitEdit();
    }
    if (ui.isHot(id("tidy"))) ui.tooltip(L"Lay the modules out left to right by signal flow");
    if (ui.button(id("fit"), cutLeft(tools, 60, 6), L"Fit")) {
      restoreModuleFocus();
      fitView();
    }
    gfx.text(fmt(L"%.0f%%", zoom * 100), cutLeft(tools, 44, 6), Font::MonoSmall, th::faint);
    if (p.modules.empty())
      gfx.text(L"Click a module on the left to add it", r, Font::Normal, th::faint, HA::C);
    else
      gfx.text(moduleFocus.module.empty() ? L"Click a selected module to focus · Drag between sockets to patch · Right-drag to pan"
                                         : L"Click outside the module or press Esc to exit focus",
               Rect{r.x + 220, r.b() - 34, r.w - 230, 24}, Font::Tiny, th::faint, HA::R);
    gfx.popClip();
  }

  void drawCard(const PatchModule& m, bool sel, bool hover = false) {
    const ModuleDef* d = findModule(m.type);
    if (!d) return;
    const Rect r = cardBounds(m, *d);
    const Color cat = th::category(d->category);
    // Cards lie on top of the cables: a soft wide shadow plus a tighter, darker one lift them
    // off the wiring underneath.
    gfx.fillRound(Rect{r.x - 1.f, r.y + 1.f, r.w + 2.f, r.h + 4.f}, 8.f, rgb(0x000000, 0.22f));
    gfx.fillRound(Rect{r.x + 1.f, r.y + 2.f, r.w, r.h + 1.f}, 6.f, rgb(0x000000, 0.4f));
    gfx.fillRound(r, 6, th::panel);
    gfx.strokeRound(r, 6, sel ? th::copper : hover ? th::borderHi : th::border, sel ? 2.f : 1.f);
    const float headY = r.y + (hasSignalPorts(d->inputs) ? kPatchCardModBandHeight : 0.f);
    Rect head{r.x + 2.f, headY + 1.f, r.w - 4.f, kPatchCardHeaderHeight - 2.f};
    gfx.fillRound(head, 4.f, alpha(cat, 0.16f));
    gfx.fill(Rect{head.x, head.y + 5.f, 3.f, head.h - 10.f}, cat);
    gfx.text(W(d->name), Rect{head.x + 10.f, head.y, head.w - 88.f, head.h}, Font::Bold, th::text);
    const bool global = patch().rateOf(m) == Rate::Global;
    const float idRight = global ? 19.f : 8.f;
    gfx.text(W(m.id), Rect{head.r() - idRight - 58.f, head.y, 58.f, head.h}, Font::Tiny, th::dim, HA::R);
    if (global) gfx.fillCircle(head.r() - 9.f, head.cy(), 2.5f, th::glass);
    if (m.type == "io.note") drawNoteInBody(m, *d, r, headY + kPatchCardHeaderHeight);
  }

  // A socket is plugged when a cable ends there (one lifted off an input mid-drag doesn't
  // count) or a modulation route starts there (outputs) or ends on its parameter (inputs).
  // Drawing and hit testing both ask this, so an unplugged port's Amount knob is neither
  // drawn nor grabbable.
  bool jackConnected(const Jack& j) const {
    const Patch& p = patch();
    for (size_t i = 0; i < p.cables.size(); ++i) {
      if (int(i) == detachedCable && dragMoved) continue;
      const PortRef& end = j.input ? p.cables[i].to : p.cables[i].from;
      if (end.module == j.module && end.port == j.port()) return true;
    }
    if (!j.input)
      return std::any_of(p.mods.begin(), p.mods.end(), [&](const ModRoute& route) {
        return route.from.module == j.module && route.from.port == j.port();
      });
    if (j.spec->paramIndex < 0) return false;
    const PatchModule* m = p.find(j.module);
    const ModuleDef* d = m ? findModule(m->type) : nullptr;
    if (!d) return false;
    const std::string& key = d->params[size_t(j.spec->paramIndex)].key;
    return std::any_of(p.mods.begin(), p.mods.end(), [&](const ModRoute& route) {
      return route.to.module == j.module && route.to.port == key;
    });
  }

  // Inputs are holes ringed in their kind's colour, outputs are solid. A plugged socket glows
  // in the cable's colour (an input shows the plug's tip); an unplugged one is quieter.
  void drawSocket(const Jack& j, bool connected) {
    const float x = j.pos.x, y = j.pos.y;
    const Color color = kindColor(j.kind());
    if (connected) gfx.fillCircle(x, y, kJackR + 2.5f, alpha(color, 0.2f));
    if (j.input) {
      gfx.fillCircle(x, y, kJackR, th::inset);
      gfx.strokeCircle(x, y, kJackR, connected ? color : alpha(color, 0.6f), 1.5f);
      if (connected) gfx.fillCircle(x, y, 2.6f, color);
    } else {
      gfx.fillCircle(x, y, kJackR, connected ? color : mix(color, th::panel, 0.4f));
      gfx.fillCircle(x, y, 2.2f, th::bg);
    }
  }

  void drawJack(const Jack& j, const PatchModule& m, bool amountHot) {
    const float x = j.pos.x, y = j.pos.y;
    const bool connected = jackConnected(j);
    drawSocket(j, connected);
    if (j.kind() == PortKind::Audio) {
      const float w = patchCardWidth(*findModule(m.type)) * 0.5f - 16.f;
      gfx.text(W(j.spec->name), Rect{j.input ? x + 11.f : x - 11.f - w, y - 8.f, w, 16.f},
               Font::Small, connected ? th::text : th::dim, j.input ? HA::L : HA::R);
      return;
    }
    gfx.text(W(j.spec->name), j.signalLabelRect(), Font::Small, connected ? th::text : th::dim, HA::C);
    // Unplugged, an Amount would scale nothing: the knob appears once something is patched in.
    if (connected) drawAmountKnob(j, m, amountHot);
  }

  // The Amount knob: a faint track over the whole -100..+100% range, the value as an arc in
  // the port's colour out of 0% at the top, and a pointer.
  void drawAmountKnob(const Jack& j, const PatchModule& m, bool amountHot) {
    const Rect amount = j.amountRect();
    const bool active = drag == Drag::Amount && amountInput == j.input && dragPort.module == m.id &&
                        dragPort.port == j.port();
    const float value = m.portAmount(j.port(), j.input);
    const bool highlighted = amountHot || active;
    const Color color = kindColor(j.kind());
    constexpr float radius = 8.f, pi = 3.14159265f;
    constexpr float zeroAngle = -pi * 0.5f, sweep = pi * 0.75f;
    const float knobX = amount.x + 10.f, knobY = amount.cy();
    const float angle = zeroAngle + value * sweep;
    gfx.arc(knobX, knobY, radius, zeroAngle - sweep, zeroAngle + sweep, highlighted ? th::borderHi : th::ghost, 2.f);
    gfx.line(knobX, knobY - radius - 1.5f, knobX, knobY - radius + 1.5f, th::faint, 1.f);  // 0% mark
    gfx.arc(knobX, knobY, radius, zeroAngle, angle, highlighted ? color : alpha(color, 0.85f), 2.f);
    gfx.fillCircle(knobX, knobY, radius - 2.5f, highlighted ? th::panelHi : th::inset);
    gfx.line(knobX, knobY, knobX + std::cos(angle) * (radius - 3.f), knobY + std::sin(angle) * (radius - 3.f),
             value == 0.f ? th::dim : th::text, 1.5f, gfx.roundCap());
    gfx.text(value == 0.f ? L"0%" : fmt(L"%+.0f%%", value * 100.f),
             Rect{amount.x + 21.f, amount.y, amount.w - 21.f, amount.h}, Font::MonoSmall,
             highlighted ? th::text : th::dim, HA::C);
  }

  // The cable under the mouse where it is visible. Cables run under the cards, so on a card a
  // press belongs to the card; only the focused module's own wiring lies over the dimmed cards.
  int visibleCableAt(float sx, float sy) {
    const int c = cableAt(sx, sy);
    const PatchModule* card = c >= 0 ? cardAt(sx, sy) : nullptr;
    if (!card) return c;
    const PatchModule* focus = focusedModule();
    if (!focus || card == focus) return -1;
    const Cable& cable = patch().cables[size_t(c)];
    return cable.from.module == focus->id || cable.to.module == focus->id ? c : -1;
  }

  const PatchModule* cardAt(float sx, float sy) const {
    const float x = toCanvasX(sx), y = toCanvasY(sy);
    const Patch& p = patch();
    if (const PatchModule* focus = focusedModule()) {
      if (const ModuleDef* d = findModule(focus->type))
        if (cardBounds(*focus, *d).contains(x, y)) return focus;
    }
    for (auto it = p.modules.rbegin(); it != p.modules.rend(); ++it) {
      const ModuleDef* d = findModule(it->type);
      if (!d) continue;
      if (cardBounds(*it, *d).contains(x, y)) return &*it;
    }
    return nullptr;
  }

  int cableAt(float sx, float sy) {
    const Patch& p = patch();
    const float x = toCanvasX(sx), y = toCanvasY(sy);
    int best = -1;
    float bestD = 6.f / zoom;
    for (size_t i = 0; i < p.cables.size(); ++i) {
      const Jack* a = findJack(p.cables[i].from.module, p.cables[i].from.port, false);
      const Jack* b = findJack(p.cables[i].to.module, p.cables[i].to.port, true);
      if (!a || !b) continue;
      const float d = patchCableDistance(cableBetween(*a, *b), {x, y});
      if (d < bestD) {
        bestD = d;
        best = int(i);
      }
    }
    return best;
  }

  // ---- selection ----
  bool isSelected(const std::string& mid) const {
    return std::find(selection.begin(), selection.end(), mid) != selection.end();
  }

  void setPrimary(const std::string& mid) {
    selected = mid;
    tab = 0;
    inspectorScroll = 0;
  }

  void selectOnly(const std::string& mid) {
    selection.assign(1, mid);
    setPrimary(mid);
  }

  void clearSelection() {
    selection.clear();
    selected.clear();
  }

  void selectAll() {
    selection.clear();
    for (const auto& m : patch().modules) selection.push_back(m.id);
    if (!isSelected(selected)) selected = selection.empty() ? std::string() : selection.front();
  }

  // The patch changes underneath us (preset load, undo, MIDI-CI, the inspector's Remove), and
  // FrontHost::select / --select set `selected` directly: drop ids that are gone, and treat a
  // primary that isn't in the selection as "select only that one".
  void syncSelection() {
    const Patch& p = patch();
    selection.erase(std::remove_if(selection.begin(), selection.end(), [&](const std::string& s) { return !p.find(s); }),
                    selection.end());
    if (!selected.empty() && !p.find(selected)) selected.clear();
    if (!selected.empty() && !isSelected(selected)) selection.assign(1, selected);
    if (selected.empty() && !selection.empty()) selected = selection.front();
  }

  // Cards touched by the marquee, in patch order.
  std::vector<std::string> marqueeHits() {
    const float x0 = toCanvasX(std::min(marqueeX, ui.in.mx)), x1 = toCanvasX(std::max(marqueeX, ui.in.mx));
    const float y0 = toCanvasY(std::min(marqueeY, ui.in.my)), y1 = toCanvasY(std::max(marqueeY, ui.in.my));
    std::vector<std::string> out;
    for (const auto& m : patch().modules) {
      const ModuleDef* d = findModule(m.type);
      if (!d) continue;
      const Rect bounds = cardBounds(m, *d);
      if (bounds.x < x1 && bounds.r() > x0 && bounds.y < y1 && bounds.b() > y0)
        out.push_back(m.id);
    }
    return out;
  }

  void endMarquee() {
    if (!dragMoved) {
      // A plain click on empty canvas clears the selection; Shift/Ctrl+click leaves it alone.
      if (!marqueeAdd) clearSelection();
      return;
    }
    const std::vector<std::string> hits = marqueeHits();
    if (!marqueeAdd) selection.clear();
    for (const auto& h : hits)
      if (!isSelected(h)) selection.push_back(h);
    const std::string primary =
        marqueeAdd && !selected.empty() ? selected : (hits.empty() ? std::string() : hits.front());
    if (primary.empty())
      selected.clear();
    else if (primary != selected)
      setPrimary(primary);
  }

  // Remember where every selected card starts so the group moves as one.
  void startGroupDrag(const std::string& mid) {
    drag = Drag::Module;
    dragModule = mid;
    grabX = toCanvasX(ui.in.mx);
    grabY = toCanvasY(ui.in.my);
    grabs.clear();
    for (const auto& s : selection)
      if (const PatchModule* m = patch().find(s)) grabs.push_back({s, m->x, m->y});
  }

  // ---- module chooser ----
  void openChooserAt(float sx, float sy) {
    chooser.open = true;
    chooser.sx = sx;
    chooser.sy = sy;
    chooser.dropX = std::round(toCanvasX(sx) / 5.f) * 5.f;
    chooser.dropY = std::round(toCanvasY(sy) / 5.f) * 5.f;
    chooser.filter.clear();
    chooser.hover = 0;
    chooser.scroll = 0;
    chooser.scrollToHover = false;
    chooser.rect = Rect{sx, sy, 0, 0};
  }

  // Right click (no drag) on the canvas, not on a cable: every module, by category.
  void openCanvasChooser(float sx, float sy) {
    openChooserAt(sx, sy);
    chooser.wire = false;
    chooser.items.clear();
    chooser.suggested = 0;
    for (const char* cat : kCategories)
      for (const auto& d : moduleRegistry())
        if (d.category == cat) chooser.items.push_back(ModuleSuggestion{&d, {}, 0, 0});
  }

  // A fresh cable from `port` (an output if fromOutput, else an input) was dropped on empty canvas:
  // only modules it can plug into, the ones the presets use most for this port first.
  void openWireChooser(const PortRef& port, bool fromOutput, float sx, float sy) {
    const PatchModule* m = patch().find(port.module);
    const ModuleDef* d = m ? findModule(m->type) : nullptr;
    if (!d) return;
    const auto& ports = fromOutput ? d->outputs : d->inputs;
    const auto it = std::find_if(ports.begin(), ports.end(), [&](const PortSpec& ps) { return ps.key == port.port; });
    if (it == ports.end()) return;
    openChooserAt(sx, sy);
    chooser.wire = true;
    chooser.port = port;
    chooser.fromOutput = fromOutput;
    chooser.kind = it->kind;
    chooser.items = suggestModules(m->type, port.port, fromOutput, &patch());
    // Only the head of the ranking is "suggested"; the rest stays in rank order below it.
    chooser.suggested = std::min(suggestedCount(chooser.items), 8);
  }

  void closeChooser() { chooser.open = false; }

  static std::wstring lower(std::wstring s) {
    for (auto& c : s) c = wchar_t(towlower(c));
    return s;
  }

  // What the list shows this frame. With no search text: sections (Suggested / Compatible for a
  // cable, categories for a right click). With text: a flat list, name-prefix matches first.
  std::vector<ChooserRow> chooserRows() const {
    std::vector<ChooserRow> rows;
    if (chooser.filter.empty()) {
      if (chooser.wire) {
        for (size_t i = 0; i < chooser.items.size(); ++i) {
          if (i == 0 && chooser.suggested > 0) rows.push_back({nullptr, L"Suggested"});
          if (int(i) == chooser.suggested)
            rows.push_back({nullptr, chooser.suggested > 0 ? L"Also compatible" : L"Compatible"});
          rows.push_back({&chooser.items[i], {}});
        }
      } else {
        std::string cat;
        for (const auto& it : chooser.items) {
          if (it.def->category != cat) {
            cat = it.def->category;
            rows.push_back({nullptr, W(cat)});
          }
          rows.push_back({&it, {}});
        }
      }
      return rows;
    }
    const std::wstring f = lower(chooser.filter);
    std::vector<ChooserRow> later;
    for (const auto& it : chooser.items) {
      const std::wstring name = lower(W(it.def->name));
      if (name.rfind(f, 0) == 0)
        rows.push_back({&it, {}});
      else if (name.find(f) != std::wstring::npos || lower(W(it.def->type)).find(f) != std::wstring::npos ||
               lower(W(it.def->category)).find(f) != std::wstring::npos)
        later.push_back({&it, {}});
    }
    rows.insert(rows.end(), later.begin(), later.end());
    return rows;
  }

  static int pickCount(const std::vector<ChooserRow>& rows) {
    int n = 0;
    for (const auto& r : rows) n += r.item ? 1 : 0;
    return n;
  }

  // Clicks outside the open chooser close it and are swallowed, like a popup. Runs before the
  // page draws so the canvas never sees that click.
  void chooserPreInput() {
    if (!chooser.open) return;
    if (front->page() != FrontPanel::PatchPage) {
      closeChooser();
      return;
    }
    if (chooser.rect.contains(ui.in.mx, ui.in.my)) return;
    if (ui.in.pressed || ui.in.rpressed || ui.in.mpressed) {
      closeChooser();
      ui.in.pressed = ui.in.rpressed = ui.in.mpressed = false;
    }
  }

  void drawChooser() {
    if (!chooser.open) return;
    const std::vector<ChooserRow> rows = chooserRows();
    const int picks = pickCount(rows);
    chooser.hover = picks > 0 ? std::clamp(chooser.hover, 0, picks - 1) : 0;

    constexpr float kW = 270, kSearchH = 34, kTitleH = 22, kItemH = 22, kMaxListH = 396;
    const float listH = std::min(kMaxListH, std::max(kItemH, float(rows.size()) * kItemH) + 6);
    const float h = kTitleH + kSearchH + listH;
    Rect r{chooser.sx, chooser.sy, kW, h};
    // Inside the canvas: flip left/up when there is no room.
    const Rect area = canvasRect.inset(6);
    if (r.r() > area.r()) r.x = chooser.sx - kW;
    if (r.b() > area.b()) r.y = std::max(area.y, area.b() - h);
    r.x = std::clamp(r.x, area.x, std::max(area.x, area.r() - kW));
    chooser.rect = r;

    const uint64_t pid = id("chooser");
    ui.hit(pid, r);  // the panel itself takes the mouse so the canvas under it doesn't
    gfx.fillRound(Rect{r.x + 2, r.y + 4, r.w, r.h}, 7, rgb(0x000000, 0.45f));
    gfx.fillRound(r, 7, th::panelHi);
    gfx.strokeRound(r, 7, th::borderHi);

    // Title: what it's for.
    Rect title = Rect{r.x + 12, r.y + 4, r.w - 24, kTitleH};
    std::wstring what = L"Add module";
    if (chooser.wire) {
      const PatchModule* m = patch().find(chooser.port.module);
      const ModuleDef* d = m ? findModule(m->type) : nullptr;
      std::wstring pname = W(chooser.port.port);
      if (d)
        for (const auto& ps : chooser.fromOutput ? d->outputs : d->inputs)
          if (ps.key == chooser.port.port) pname = W(ps.name);
      what = (chooser.fromOutput ? L"Patch " : L"Feed ") + W(chooser.port.module) + L" › " + pname +
             (chooser.fromOutput ? L" into…" : L" from…");
    }
    gfx.fillCircle(title.x + 4, title.cy(), 3.5f, chooser.wire ? kindColor(chooser.kind) : th::copper);
    gfx.text(what, Rect{title.x + 14, title.y, title.w - 14, title.h}, Font::Small, th::dim);

    // Search field (always focused: typing goes here while the chooser is open).
    Rect search{r.x + 8, r.y + kTitleH + 4, r.w - 16, kSearchH - 8};
    gfx.fillRound(search, 4, th::inset);
    gfx.strokeRound(search, 4, th::copper);
    const bool caret = std::fmod(ui.time, 1.0) < 0.55;
    if (chooser.filter.empty())
      gfx.text(std::wstring(caret ? L"│" : L" ") + L"Type to search", search.inset(8, 0), Font::Normal, th::faint);
    else
      gfx.text(chooser.filter + (caret ? L"│" : L""), search.inset(8, 0), Font::Normal, th::text);

    // List.
    Rect list{r.x + 4, search.b() + 4, r.w - 8, r.b() - search.b() - 8};
    const float contentH = float(rows.size()) * kItemH;
    if (list.contains(ui.in.mx, ui.in.my) && ui.in.wheel != 0) {
      chooser.scroll -= ui.in.wheel * kItemH * 3;
      ui.in.wheel = 0;
    }
    if (chooser.scrollToHover) {
      int pick = -1;
      for (size_t i = 0; i < rows.size(); ++i) {
        if (!rows[i].item) continue;
        if (++pick == chooser.hover) {
          const float top = float(i) * kItemH, bot = top + kItemH;
          // Keep the header above the first pick visible too.
          const float want = pick == 0 ? 0.f : top;
          if (want < chooser.scroll) chooser.scroll = want;
          if (bot > chooser.scroll + list.h) chooser.scroll = bot - list.h;
          break;
        }
      }
      chooser.scrollToHover = false;
    }
    chooser.scroll = std::clamp(chooser.scroll, 0.f, std::max(0.f, contentH - list.h));

    gfx.pushClip(list);
    ui.setHitClip(list);
    if (picks == 0)
      gfx.text(chooser.items.empty() ? L"Nothing can plug in here" : L"No module matches",
               Rect{list.x + 10, list.y, list.w - 20, kItemH}, Font::Small, th::faint);
    int pick = -1;
    const ModuleSuggestion* chosen = nullptr;
    for (size_t i = 0; i < rows.size(); ++i) {
      const ChooserRow& row = rows[i];
      const Rect it{list.x, list.y + float(i) * kItemH - chooser.scroll, list.w, kItemH};
      if (row.item) ++pick;
      if (it.b() < list.y || it.y > list.b()) continue;
      if (!row.item) {
        gfx.text(row.header, Rect{it.x + 8, it.y + 2, it.w - 12, it.h}, Font::Header, th::faint);
        continue;
      }
      const ModuleDef& d = *row.item->def;
      const uint64_t wid = id(d.type, 0xC405E);
      const bool hov = ui.hit(wid, it);
      ui.pressedOn(wid);
      if (hov && (ui.in.mx != lastChooserMx || ui.in.my != lastChooserMy)) chooser.hover = pick;
      const bool lit = pick == chooser.hover;
      if (lit) gfx.fillRound(it, 3, alpha(th::copper, 0.22f));
      gfx.fill(Rect{it.x + 8, it.cy() - 3, 6, 6}, th::category(d.category));
      // A singleton already in the patch (or Note In at its limit): picking it selects that one.
      const bool present = atLimit(patch(), d);
      gfx.text(W(d.name), Rect{it.x + 22, it.y, it.w - 110, it.h}, Font::Normal,
               present ? th::faint : (lit ? th::text : th::dim));
      if (chooser.wire) {
        // Which jack on it the cable will use.
        std::wstring pn = W(row.item->port);
        for (const auto& ps : chooser.fromOutput ? d.inputs : d.outputs)
          if (ps.key == row.item->port) pn = W(ps.name);
        gfx.text(chooser.fromOutput ? L"→ " + pn : pn + L" →", Rect{it.r() - 96, it.y, 88, it.h}, Font::Tiny,
                 lit ? th::dim : th::faint, HA::R);
      } else if (!chooser.filter.empty()) {
        gfx.text(W(d.category), Rect{it.r() - 96, it.y, 88, it.h}, Font::Tiny, th::faint, HA::R);
      }
      if (hov) {
        ui.cursor = IDC_HAND;
        if (!d.help.empty()) ui.tooltip(W(d.help));
      }
      if (ui.clickedOn(wid)) chosen = row.item;
    }
    gfx.popClip();
    ui.clearHitClip();
    lastChooserMx = ui.in.mx;
    lastChooserMy = ui.in.my;

    // Scroll hint.
    if (contentH > list.h) {
      const float th_ = std::max(18.f, list.h * list.h / contentH);
      const float ty = list.y + (list.h - th_) * (chooser.scroll / (contentH - list.h));
      gfx.fillRound(Rect{list.r() - 3, ty, 3, th_}, 1.5f, th::borderHi);
    }
    if (chosen) pickChooser(*chosen);
  }
  float lastChooserMx = -1, lastChooserMy = -1;

  // The hovered pick, for Enter.
  const ModuleSuggestion* chooserHovered() const {
    const std::vector<ChooserRow> rows = chooserRows();
    int pick = -1;
    for (const auto& r : rows)
      if (r.item && ++pick == chooser.hover) return r.item;
    return nullptr;
  }

  // Adds the module where the chooser opened and, for a dropped cable, patches it in.
  void pickChooser(const ModuleSuggestion& s) {
    const ModuleDef& d = *s.def;
    const Chooser c = chooser;
    closeChooser();
    float x = c.dropX, y = c.dropY;
    if (c.wire) {
      // Put the new module's jack right where the cable was dropped.
      const int index = c.fromOutput ? d.inputIndex(s.port) : d.outputIndex(s.port);
      if (index < 0) return;
      const auto jack = jackPosition(d, size_t(index), c.fromOutput);
      x -= jack.x;
      y -= jack.y;
    }
    std::function<void(Patch&, const std::string&)> wire;
    if (c.wire)
      wire = [c, port = s.port](Patch& p, const std::string& mid) {
        const PortRef from = c.fromOutput ? c.port : PortRef{mid, port};
        const PortRef to = c.fromOutput ? PortRef{mid, port} : c.port;
        // An input takes one cable.
        p.cables.erase(std::remove_if(p.cables.begin(), p.cables.end(), [&](const Cable& k) { return k.to == to; }),
                       p.cables.end());
        p.cables.push_back(Cable{from, to});
      };
    // A module patched from (or into) another joins that module's part.
    addModule(d, true, x, y, wire, c.wire ? c.port.module : std::string());
  }

  // Keys while the chooser is open: it owns the keyboard (so typing doesn't play notes).
  bool chooserKey(WPARAM wp) {
    if (!chooser.open) return false;
    const int picks = pickCount(chooserRows());
    switch (wp) {
      case VK_ESCAPE: closeChooser(); break;
      case VK_RETURN:
        if (const ModuleSuggestion* s = chooserHovered()) pickChooser(*s);
        break;
      case VK_DOWN:
      case VK_UP:
      case VK_NEXT:
      case VK_PRIOR: {
        const int step = wp == VK_DOWN ? 1 : wp == VK_UP ? -1 : wp == VK_NEXT ? 10 : -10;
        if (picks > 0) chooser.hover = std::clamp(chooser.hover + step, 0, picks - 1);
        chooser.scrollToHover = true;
        break;
      }
      case VK_HOME:
        chooser.hover = 0;
        chooser.scrollToHover = true;
        break;
      case VK_END:
        chooser.hover = std::max(0, picks - 1);
        chooser.scrollToHover = true;
        break;
      default: break;  // characters arrive through WM_CHAR
    }
    return true;
  }

  void chooserChar(wchar_t ch) {
    if (ch == 8) {
      if (!chooser.filter.empty()) chooser.filter.pop_back();
    } else if (ch >= 32 && chooser.filter.size() < 32) {
      chooser.filter.push_back(ch);
    } else {
      return;
    }
    chooser.hover = 0;
    chooser.scroll = 0;
  }

  // ---- canvas gestures ----

  // Right/middle button on the canvas: dragging pans. A right press released within kClickSlop is
  // a right click, decided on release; nothing happens on the right press itself.
  void panGesture(const Patch& p, bool hot) {
    if (panButton == PanButton::None && drag == Drag::None && hot) {
      if (ui.in.mpressed)
        panButton = PanButton::Middle;
      else if (ui.in.rpressed)
        panButton = PanButton::Right;
      if (panButton != PanButton::None) {
        panning = panButton == PanButton::Middle;
        panPressX = ui.in.mx;
        panPressY = ui.in.my;
        panStartX = panX - ui.in.mx;
        panStartY = panY - ui.in.my;
      }
    }
    if (panButton == PanButton::None) return;
    const bool right = panButton == PanButton::Right;
    if (!panning && std::hypot(ui.in.mx - panPressX, ui.in.my - panPressY) > kClickSlop) panning = true;
    if (panning) {
      panX = panStartX + ui.in.mx;
      panY = panStartY + ui.in.my;
      ui.cursor = IDC_SIZEALL;
    }
    if (right ? ui.in.rreleased || !ui.in.rdown : ui.in.mreleased || !ui.in.mdown) {
      const bool click = right && !panning;
      panButton = PanButton::None;
      panning = false;
      if (click) rightClick(p);
    }
  }

  void beginCanvasDrag(const Patch& p) {
    dragMoved = false;
    collapseOnClick = false;
    focusOnClick = false;
    if (const Jack* j = signalPortAt(ui.in.mx, ui.in.my, true)) {
      if (const PatchModule* m = p.find(j->module)) {
        if (ui.in.dbl) {
          engine().setPortAmount(j->module, j->port(), j->input, 0.f);
          return;
        }
        drag = Drag::Amount;
        dragPort = {j->module, j->port()};
        amountInput = j->input;
        amountAtPress = m->portAmount(j->port(), j->input);
        amountWasSet = (amountInput ? m->inputAmounts : m->outputAmounts).count(j->port()) != 0;
        amountPressRevision = inst.patchLoadRevision();
        fineAmountDrag = ui.in.shift;
      }
      return;
    }
    if (const Jack* j = jackAt(ui.in.mx, ui.in.my, false)) {
      drag = Drag::Cable;
      dragPort = {j->module, j->port()};
      return;
    }
    if (const Jack* j = jackAt(ui.in.mx, ui.in.my, true)) {
      for (size_t i = 0; i < p.cables.size(); ++i)
        if (p.cables[i].to.module == j->module && p.cables[i].to.port == j->port()) {
          // Lift the cable off this input and carry it from its source.
          detachedCable = int(i);
          drag = Drag::Cable;
          dragPort = p.cables[i].from;
          return;
        }
      drag = Drag::CableFromInput;
      dragPort = {j->module, j->port()};
      return;
    }
    const int c = visibleCableAt(ui.in.mx, ui.in.my);
    if (c >= 0) {
      selectedCable = c;
      return;
    }
    if (const PatchModule* m = cardAt(ui.in.mx, ui.in.my)) {
      const std::string mid = m->id;
      selectedCable = -1;
      focusOnClick = plainClick() && moduleFocus.module.empty() && selected == mid && selection.size() == 1;
      if (focusOnClick) focusPressRevision = inst.patchLoadRevision();
      if (ui.in.shift || ui.in.ctrl) {
        // Shift/Ctrl+click toggles the card. Adding it also lets this press drag the group.
        if (isSelected(mid)) {
          selection.erase(std::find(selection.begin(), selection.end(), mid));
          if (selected == mid) {
            if (selection.empty())
              selected.clear();
            else
              setPrimary(selection.back());
          }
          return;
        }
        selection.push_back(mid);
        setPrimary(mid);
      } else if (isSelected(mid) && selection.size() > 1) {
        // Keep the group so it can be dragged; a click without moving collapses it on release.
        setPrimary(mid);
        collapseOnClick = true;
      } else {
        selectOnly(mid);
      }
      startGroupDrag(mid);
      return;
    }
    selectedCable = -1;
    drag = Drag::Marquee;
    marqueeX = ui.in.mx;
    marqueeY = ui.in.my;
    marqueeAdd = ui.in.shift || ui.in.ctrl;
  }

  void continueCanvasDrag() {
    const float dx = ui.in.mx - ui.dragStartX, dy = ui.in.my - ui.dragStartY;
    if ((drag == Drag::Amount ? std::fabs(dy) : std::hypot(dx, dy)) > 3.f) dragMoved = true;
    switch (drag) {
      case Drag::Module: {
        if (!dragMoved) break;
        // Snap the grabbed card to the 5-unit grid and move every selected card by that same
        // delta, so the group keeps its shape. Positions are layout only: no recompile while dragging.
        float ax = 0, ay = 0;
        for (const auto& g : grabs)
          if (g.id == dragModule) {
            ax = g.x;
            ay = g.y;
          }
        const float dx = std::round((ax + toCanvasX(ui.in.mx) - grabX) / 5.f) * 5.f - ax;
        const float dy = std::round((ay + toCanvasY(ui.in.my) - grabY) / 5.f) * 5.f - ay;
        Patch& ep = engine().edit();
        for (const auto& g : grabs)
          if (PatchModule* m = ep.find(g.id)) {
            m->x = g.x + dx;
            m->y = g.y + dy;
          }
        ui.cursor = IDC_SIZEALL;
        break;
      }
      case Drag::Amount: {
        ui.cursor = IDC_SIZENS;
        if (!dragMoved) break;
        const float value = amountAtPress - dy / (fineAmountDrag ? 600.f : 75.f);
        float amount = std::clamp(std::round(value * 100.f) / 100.f, -1.f, 1.f);
        if (!fineAmountDrag && std::fabs(value) < 0.025f) amount = 0.f;
        if (dy == 0.f) amount = amountAtPress;
        engine().setPortAmount(dragPort.module, dragPort.port, amountInput, amount);
        break;
      }
      case Drag::Cable:
      case Drag::CableFromInput: ui.cursor = IDC_HAND; break;
      default: break;
    }
  }

  void endCanvasDrag() {
    const Drag d = drag;
    drag = Drag::None;
    if (d == Drag::Amount) return;
    if (d == Drag::Marquee) {
      endMarquee();
      return;
    }
    if (d == Drag::Module) {
      if (dragMoved) {
        inst.commitEdit();
      } else if (collapseOnClick) {
        selectOnly(dragModule);
      } else if (focusOnClick && ui.in.released && plainClick() && focusPressRevision == inst.patchLoadRevision()) {
        const bool stayedPut = std::hypot(ui.in.mx - ui.dragStartX, ui.in.my - ui.dragStartY) <= kClickSlop;
        const PatchModule* m = cardAt(ui.in.mx, ui.in.my);
        if (stayedPut && m && m->id == dragModule) focusModule(dragModule);
      }
      collapseOnClick = false;
      focusOnClick = false;
      grabs.clear();
      return;
    }
    // A fresh cable (from an output, or from an empty input) dropped on bare canvas asks for a
    // module to finish the connection. A cable lifted off an input just goes away (below).
    if (!dragMoved) {
      detachedCable = -1;
      return;
    }
    const float sx = ui.in.mx, sy = ui.in.my;
    const bool fresh = d == Drag::CableFromInput || (d == Drag::Cable && detachedCable < 0);
    const bool onEmptyCanvas = canvasRect.contains(sx, sy) && !inspectorRect.contains(sx, sy) &&
                               !jackAt(sx, sy, false) && !jackAt(sx, sy, true) && !cardAt(sx, sy);
    const bool askChooser = fresh && onEmptyCanvas;
    Patch& p = engine().edit();
    bool changed = false;
    if (d == Drag::Cable || d == Drag::CableFromInput) {
      if (detachedCable >= 0 && detachedCable < int(p.cables.size())) {
        p.cables.erase(p.cables.begin() + detachedCable);
        changed = true;
      }
      detachedCable = -1;
      if (d == Drag::Cable && inspectorRect.contains(ui.in.mx, ui.in.my)) {
        for (const auto& row : paramRows)
          if (row.r.contains(ui.in.mx, ui.in.my)) {
            bool exists = false;
            for (const auto& mr : p.mods)
              if (mr.from == dragPort && mr.to.module == row.module && mr.to.port == row.key) exists = true;
            if (!exists) {
              p.mods.push_back(ModRoute{dragPort, PortRef{row.module, row.key}, 0.25f});
              p.enableModRouteAmounts(p.mods.back());
              say(L"Modulating " + W(row.module) + L" › " + W(row.key) + L" from " + W(dragPort.module) +
                  L" (depth 25%)");
              changed = true;
            }
          }
      } else {
        const Jack* j = jackAt(ui.in.mx, ui.in.my, d == Drag::Cable);
        if (j) {
          const PortRef from = d == Drag::Cable ? dragPort : PortRef{j->module, j->port()};
          const PortRef to = d == Drag::Cable ? PortRef{j->module, j->port()} : dragPort;
          // An input takes one cable: the new one replaces any already there.
          p.cables.erase(std::remove_if(p.cables.begin(), p.cables.end(), [&](const Cable& c) { return c.to == to; }),
                         p.cables.end());
          p.cables.push_back(Cable{from, to});
          changed = true;
        }
      }
    }
    if (changed) {
      selectedCable = -1;
      inst.commitEdit();
    }
    detachedCable = -1;
    if (askChooser) openWireChooser(dragPort, d == Drag::Cable, sx, sy);
  }

  // A right click (released without dragging): on a visible cable it removes the cable (not one
  // hidden under a card); anywhere else on the canvas it opens the module chooser, selecting the
  // card under the mouse first.
  void rightClick(const Patch& p) {
    if (signalPortAt(ui.in.mx, ui.in.my, true)) return;
    const int c = visibleCableAt(ui.in.mx, ui.in.my);
    if (c >= 0 && c < int(p.cables.size())) {
      engine().edit().cables.erase(engine().edit().cables.begin() + c);
      selectedCable = -1;
      inst.commitEdit();
      say(L"Cable removed");
      return;
    }
    if (const PatchModule* m = cardAt(ui.in.mx, ui.in.my))
      if (!isSelected(m->id)) selectOnly(m->id);
    openCanvasChooser(ui.in.mx, ui.in.my);
  }

  void fitView(bool initial = false) { frameModules({}, initial); }

  // Pans and zooms so these modules fill the canvas (every module when `ids` is empty).
  void frameModules(const std::vector<std::string>& ids, bool initial = false) {
    const Patch& p = patch();
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const auto& m : p.modules) {
      if (!ids.empty() && std::find(ids.begin(), ids.end(), m.id) == ids.end()) continue;
      const ModuleDef* d = findModule(m.type);
      x0 = std::min(x0, m.x);
      y0 = std::min(y0, m.y);
      x1 = std::max(x1, m.x + (d ? patchCardWidth(*d) : 240.f));
      y1 = std::max(y1, m.y + (d ? patchCardHeight(*d) : 70.f));
    }
    if (canvasRect.w <= 0.f) {  // no canvas yet: frame these when it first appears
      pendingFrame = ids;
      return;
    }
    if (x1 <= x0 || y1 <= y0) return;  // nothing to frame
    const float pad = 40;
    const float availableW = canvasRect.w - 2 * pad, availableH = canvasRect.h - 2 * pad - 30;
    const float overviewZoom = std::min(availableW / (x1 - x0), availableH / (y1 - y0));
    zoom = initial && overviewZoom < 0.65f ? kInitialCanvasZoom : std::clamp(overviewZoom, kMinCanvasZoom, 1.4f);
    panX = pad - x0 * zoom + std::max(0.f, availableW - (x1 - x0) * zoom) * 0.5f;
    panY = pad - y0 * zoom;
  }

  void deleteSelection() {
    Patch& p = engine().edit();
    if (selectedCable >= 0 && selectedCable < int(p.cables.size())) {
      p.cables.erase(p.cables.begin() + selectedCable);
      selectedCable = -1;
      inst.commitEdit();
      return;
    }
    syncSelection();
    if (selection.empty()) return;
    if (selection.size() == 1) {
      removeModule(selection.front());
      return;
    }
    // Copy: eraseModule() edits the patch, and the ids are what we're removing.
    const std::vector<std::string> doomed = selection;
    for (const auto& mid : doomed) eraseModule(p, mid);
    clearSelection();
    inst.commitEdit();
    say(L"Removed " + std::to_wstring(doomed.size()) + L" modules");
  }

  void removeModule(const std::string& mid) {
    eraseModule(engine().edit(), mid);
    if (selected == mid) selected.clear();
    inst.commitEdit();
    say(L"Removed " + W(mid));
  }

  // Takes a module out of the patch with its cables and mod routes (no commit).
  static void eraseModule(Patch& p, const std::string& mid) {
    p.modules.erase(std::remove_if(p.modules.begin(), p.modules.end(), [&](const PatchModule& m) { return m.id == mid; }),
                    p.modules.end());
    p.cables.erase(std::remove_if(p.cables.begin(), p.cables.end(),
                                  [&](const Cable& c) { return c.from.module == mid || c.to.module == mid; }),
                   p.cables.end());
    p.mods.erase(std::remove_if(p.mods.begin(), p.mods.end(),
                                [&](const ModRoute& r) { return r.from.module == mid || r.to.module == mid; }),
                 p.mods.end());
  }

  // Picking it adds nothing: a singleton already in the patch, or Note In at Patch::kMaxNoteIns.
  static bool atLimit(const Patch& p, const ModuleDef& d) {
    if (d.type == "io.note") return int(p.noteIns().size()) >= Patch::kMaxNoteIns;
    return d.singleton && std::any_of(p.modules.begin(), p.modules.end(),
                                      [&](const PatchModule& m) { return m.type == d.type; });
  }

  // The part a new module joins: that of `anchor` (the module a dropped cable belongs to), else of
  // the selected module. Empty for the first part, so a one-part patch saves exactly as before.
  std::string partFor(const Patch& p, const std::string& anchor) const {
    const PatchModule* m = p.find(anchor.empty() ? selected : anchor);
    if (!m) return {};
    const std::string part = p.partOf(*m);
    const std::vector<std::string> ins = p.noteIns();
    return ins.empty() || part == ins.front() ? std::string() : part;
  }

  // Adds a module at (x, y) in canvas units, or in the middle of the view when !at. `wire`, if
  // given, cables it in before its note inputs are auto-wired (so those skip what it patched).
  // It joins the part of `anchor` (or of the selected module); a Note In starts a new part.
  void addModule(const ModuleDef& d, bool at = false, float x = 0, float y = 0,
                 const std::function<void(Patch&, const std::string&)>& wire = {}, const std::string& anchor = {}) {
    Patch& p = engine().edit();
    const bool noteIn = d.type == "io.note";
    if (atLimit(p, d)) {
      for (auto it = p.modules.rbegin(); it != p.modules.rend(); ++it)
        if (it->type == d.type) {
          selected = it->id;
          break;
        }
      tab = 0;
      say(noteIn ? L"A patch holds up to " + std::to_wstring(Patch::kMaxNoteIns) + L" Note Ins; selected the last one"
                 : W(d.name) + L" can only appear once; selected the one in the patch");
      return;
    }
    if (!at) {
      // Drop it at the middle of the view, nudged so repeated adds don't stack.
      const float n = float(p.modules.size() % 5) * 18.f;
      x = std::round((toCanvasX(canvasRect.cx()) - patchCardWidth(d) * 0.5f + n) / 5.f) * 5.f;
      y = std::round((toCanvasY(canvasRect.cy()) - patchCardHeight(d) * 0.5f + n) / 5.f) * 5.f;
    }
    std::string mid;
    if (noteIn) {
      // Its own channel; the first Note In moves from All to channel 1 (Patch::addNoteIn).
      mid = p.addNoteIn(x, y);
      if (mid.empty()) return;
    } else {
      PatchModule m;
      const size_t dot = d.type.find('.');
      m.id = p.uniqueId(dot == std::string::npos ? d.type : d.type.substr(dot + 1));
      m.type = d.type;
      m.x = x;
      m.y = y;
      m.part = partFor(p, anchor);
      mid = m.id;
      p.modules.push_back(std::move(m));
    }
    if (wire) wire(p, mid);
    // Cable the note into it (pitch, gate, velocity) from its part's Note In, visibly, like a
    // patch cord you can pull out.
    const int wired = p.wireNoteInputs(mid);
    const size_t parts = p.noteIns().size();
    // Several Outputs reach the sound card only through the Final Output: a second Output (or
    // one added beside a Final Output) gets a channel there, adding the Final Output if needed.
    // A Final Output added by hand takes in the Outputs already there, so none falls silent.
    int finalChannel = -1;
    if (d.type == "io.out" || d.type == "io.final") {
      const bool otherOutput = std::any_of(p.modules.begin(), p.modules.end(), [&](const PatchModule& o) {
        return o.type == "io.out" && o.id != mid;
      });
      if (d.type == "io.final" || p.finalOutput() || otherOutput) {
        p.ensureFinalOutput();
        if (d.type == "io.out") finalChannel = p.finalChannelOf(mid);
      }
    }
    selected = mid;
    selectedCable = -1;
    tab = 0;
    inspectorScroll = 0;
    inst.commitEdit();
    if (wired > 0)
      say(L"Added " + W(d.name) + L" with " + std::to_wstring(wired) + (wired == 1 ? L" note cable" : L" note cables") +
          L" (pull them out to play it differently)");
    else if (noteIn && parts > 1)
      say(L"Added " + W(mid) + L", a new part on its own channel: set its Source, Channel and Group", 5);
    else if (finalChannel >= 0)
      say(L"Added " + W(mid) + L" on Final Output channel " + std::to_wstring(finalChannel + 1), 4);
  }

  // ---------------------------------------------------------------- palette
  void drawPalette(Rect r) {
    gfx.fill(r, th::panel);
    gfx.line(r.r() - 0.5f, r.y, r.r() - 0.5f, r.b(), th::border);
    Rect head = cutTop(r, 30);
    gfx.text(L"MODULES", head.inset(14, 0), Font::Header, th::dim);
    gfx.text(std::to_wstring(moduleRegistry().size()), head.inset(14, 0), Font::MonoSmall, th::faint, HA::R);
    const bool over = r.contains(ui.in.mx, ui.in.my) && !ui.mouseBlocked();
    gfx.pushClip(r);
    ui.setHitClip(r);
    float y = r.y - paletteScroll;
    for (const char* cat : kCategories) {
      const Color col = th::category(cat);
      gfx.fill(Rect{r.x + 14, y + 9, 6, 6}, col);
      gfx.text(W(cat), Rect{r.x + 26, y, r.w - 30, 24}, Font::Small, th::faint);
      y += 24;
      for (const auto& d : moduleRegistry()) {
        if (d.category != cat) continue;
        const Rect row{r.x + 8, y, r.w - 16, 21};
        if (row.b() > r.y && row.y < r.b()) {
          const uint64_t wid = id(d.type, 77);
          const bool hov = ui.hit(wid, row);
          ui.pressedOn(wid);
          if (hov) {
            gfx.fillRound(row, 3, th::panelHi);
            ui.tooltip(W(d.help.empty() ? d.name : d.help) + L"   [rpDSPx86: " + W(d.wraps) + L"]");
            ui.cursor = IDC_HAND;
          }
          gfx.text(W(d.name), Rect{row.x + 18, row.y, row.w - 22, row.h}, Font::Normal, hov ? th::text : th::dim);
          if (d.rate == Rate::Global && !d.rateSelectable)
            gfx.text(L"●", Rect{row.r() - 16, row.y, 12, row.h}, Font::Tiny, alpha(th::glass, 0.6f), HA::R);
          if (ui.clickedOn(wid)) addModule(d);
        }
        y += 21;
      }
      y += 6;
    }
    gfx.popClip();
    ui.clearHitClip();
    paletteContentH = y + paletteScroll - r.y;
    if (over && ui.in.wheel != 0) {
      paletteScroll = std::clamp(paletteScroll - ui.in.wheel * 60.f, 0.f, std::max(0.f, paletteContentH - r.h));
      ui.in.wheel = 0;
    }
    paletteScroll = std::clamp(paletteScroll, 0.f, std::max(0.f, paletteContentH - r.h));
  }

  // ---------------------------------------------------------------- inspector
  void drawInspector(Rect r) {
    gfx.fill(r, th::panel);
    gfx.line(r.x + 0.5f, r.y, r.x + 0.5f, r.b(), th::border);
    Rect tabs = cutTop(r, 40).inset(12, 8);
    static const std::vector<std::wstring> names = {L"Module", L"Patch", L"MIDI-CI"};
    const int t = ui.segmented(id("tabs"), tabs, names, tab);
    if (t >= 0 && t != tab) {
      tab = t;
      inspectorScroll = 0;
    }
    const bool over = r.contains(ui.in.mx, ui.in.my) && !ui.mouseBlocked();
    paramRows.clear();
    inspectorBody = r;
    gfx.pushClip(r);
    ui.setHitClip(r);
    Rect body{r.x + 14, r.y - inspectorScroll, r.w - 28, 100000};
    const float start = body.y;
    if (tab == 0)
      moduleTab(body);
    else if (tab == 1)
      patchTab(body);
    else
      ciTab(body);
    inspectorContentH = body.y - start + 20;
    gfx.popClip();
    ui.clearHitClip();
    if (over && ui.in.wheel != 0) {
      inspectorScroll -= ui.in.wheel * 60.f;
      ui.in.wheel = 0;
    }
    inspectorScroll = std::clamp(inspectorScroll, 0.f, std::max(0.f, inspectorContentH - r.h));
  }

  void section(Rect& body, std::wstring_view title) {
    cutTop(body, 8);
    Rect h = cutTop(body, 20);
    gfx.text(title, h, Font::Header, th::faint);
    gfx.line(h.x, h.b() - 1, h.r(), h.b() - 1, th::border);
    cutTop(body, 6);
  }

  std::wstring finalFeed(const Patch& p, const PatchMixerChannel& channel) {
    const auto name = [&](const std::string& id) {
      std::wstring s = W(id);
      const PatchModule* src = p.find(id);
      const std::string part = src && src->type == "io.out" ? p.partOf(*src) : std::string();
      if (!part.empty()) {
        const int ch = int(std::lround(engine().param(part, "channel")));
        s += ch > 0 ? L" · ch " + std::to_wstring(ch) : std::wstring(L" · all channels");
      }
      return s;
    };
    if (channel.left.empty()) return name(channel.right);
    if (channel.right.empty() || channel.right == channel.left) return name(channel.left);
    return name(channel.left) + L" / " + name(channel.right);
  }

  // A level slider's text: "-inf" at the bottom of the range (silent), else dB.
  static std::wstring levelText(const ParamSpec& s, float v) {
    return v <= s.min + 0.05f ? std::wstring(L"-inf dB") : fmt(L"%.1f dB", v);
  }

  // One of the mixer's sliders: edits like the PARAMETERS rows (setParam, no commit) and, when
  // the parameter is modulatable, takes a dropped cable as a mod route.
  void mixerSlider(const ModuleDef& d, const std::string& mid, int index, Rect r, std::wstring_view label) {
    if (index < 0) return;
    const ParamSpec& s = d.params[size_t(index)];
    float norm = s.toNorm(engine().param(mid, s.key));
    float modDepth = 0;
    for (const auto& mr : patch().mods)
      if (mr.to.module == mid && mr.to.port == s.key) modDepth += mr.depth;
    const float shown = s.fromNorm(norm);
    std::wstring text;
    if (s.key.rfind("pan", 0) == 0)
      text = std::fabs(shown) < 0.005f ? std::wstring(L"C") : fmt(shown < 0 ? L"L %.0f" : L"R %.0f", std::fabs(shown) * 100);
    else if (s.key == "ratio")
      text = fmt(L"%.1f:1", shown);
    else if (s.unit == "ms")
      text = fmt(shown < 10 ? L"%.1f ms" : L"%.0f ms", shown);
    else if (s.key == "thresh" || s.key == "makeup")
      text = fmt(L"%.1f dB", shown);
    else
      text = levelText(s, shown);
    if (ui.slider(id(mid + "/" + s.key, 20), r, norm, s.toNorm(s.def), label, text, th::glass, modDepth))
      inst.setParam(mid, s.key, s.fromNorm(norm));
    if (!s.modulatable) return;
    if (r.y >= inspectorBody.y && r.b() <= inspectorBody.b()) paramRows.push_back({r, mid, s.key});
    if (drag == Drag::Cable && r.contains(ui.in.mx, ui.in.my)) gfx.strokeRound(r, 3, th::mod, 1.5f);
  }

  void mixerToggle(const ModuleDef& d, const std::string& mid, int index, Rect r, std::wstring_view label, Color c) {
    if (index < 0) return;
    const ParamSpec& s = d.params[size_t(index)];
    const bool on = engine().param(mid, s.key) > 0.5f;
    // Own salt: the focused front-panel card uses salt 9 for the same param.
    if (ui.chip(id(mid + "/" + s.key, 21), r, label, on, c)) inst.setParam(mid, s.key, on ? 0.f : 1.f);
  }

  void finalMixer(Rect& body, const ModuleDef& d, const std::string& mid) {
    section(body, L"MIXER INPUTS");
    const float decay = std::exp(-ui.dt / 0.35f);
    for (const auto& channel : patch().mixerChannels()) {
      if (channel.module != mid || channel.input < 0) continue;
      const int k = channel.input;
      const std::string n = std::to_string(k + 1);
      Rect strip = cutTop(body, 42, 8);
      Rect head = cutTop(strip, 16, 2);
      Rect num = cutLeft(head, 18, 6);
      gfx.fillRound(num, 3, alpha(th::copper, 0.25f));
      gfx.text(std::to_wstring(k + 1), num, Font::MonoSmall, th::text, HA::C);
      float& peak = finalPeaks[size_t(k)];
      peak = std::max(engine().readout(mid, 4 + k), peak * decay);
      const Rect meter = cutRight(head, 90, 6);
      meterBar(Rect{meter.x, meter.cy() - 2.5f, meter.w, 5}, peak);
      gfx.text(readoutValue("io.final", 4 + k, peak), cutRight(head, 56, 4), Font::MonoSmall, th::dim, HA::R);
      gfx.text(finalFeed(patch(), channel), head, Font::Small, th::text);
      Rect ctl = cutTop(strip, 24);
      const Rect mute = cutRight(ctl, 54, 6);
      const Rect pan = cutRight(ctl, 84, 6);
      mixerSlider(d, mid, d.paramIndex("lvl" + n), ctl, L"Level");
      mixerSlider(d, mid, d.paramIndex("pan" + n), pan, L"Pan");
      mixerToggle(d, mid, d.paramIndex("mute" + n), mute, L"Mute", th::bad);
    }
    gfx.text(L"Cable an Output’s L and R into a channel’s inputs (“3 L”, “3 R”) to mix it in", cutTop(body, 18),
             Font::Tiny, th::faint);

    section(body, L"BUS COMPRESSOR");
    Rect compRow = cutTop(body, 26, 6);
    mixerToggle(d, mid, d.paramIndex("comp"), cutRight(compRow, 96, 6), L"Compressor", th::glass);
    mixerSlider(d, mid, d.paramIndex("thresh"), compRow, L"Threshold");
    compRow = cutTop(body, 26, 6);
    const float half = (compRow.w - 6) / 2;
    mixerSlider(d, mid, d.paramIndex("ratio"), cutLeft(compRow, half, 6), L"Ratio");
    mixerSlider(d, mid, d.paramIndex("makeup"), compRow, L"Makeup");
    compRow = cutTop(body, 26, 6);
    mixerSlider(d, mid, d.paramIndex("atk"), cutLeft(compRow, half, 6), L"Attack");
    mixerSlider(d, mid, d.paramIndex("rel"), compRow, L"Release");

    section(body, L"OUTPUT TRIM");
    Rect row = cutTop(body, 26, 6);
    mixerToggle(d, mid, d.paramIndex("clip"), cutRight(row, 96, 6), L"Soft clip", th::glass);
    mixerSlider(d, mid, d.paramIndex("vol"), row, L"Volume");
    const float l = engine().readout(mid, 2), r = engine().readout(mid, 3);
    Rect m = cutTop(body, 14, 4);
    gfx.text(L"L", cutLeft(m, 12, 4), Font::Tiny, th::faint);
    meterBar(Rect{m.x, m.cy() - 3, m.w, 6}, l);
    m = cutTop(body, 14, 4);
    gfx.text(L"R", cutLeft(m, 12, 4), Font::Tiny, th::faint);
    meterBar(Rect{m.x, m.cy() - 3, m.w, 6}, r);
    gfx.text(L"Double-click resets · Shift drags finely · Ctrl+wheel nudges", cutTop(body, 18), Font::Tiny, th::faint);
  }

  void moduleTab(Rect& body) {
    const Patch& p = patch();
    const PatchModule* m = p.find(selected);
    const ModuleDef* d = m ? findModule(m->type) : nullptr;
    if (!m || !d) {
      cutTop(body, 20);
      gfx.text(L"Select a module on the canvas.", cutTop(body, 20), Font::Normal, th::dim);
      gfx.text(L"Each one is an rpDSPx86 block or recipe;", cutTop(body, 18), Font::Small, th::faint);
      gfx.text(L"hover the list on the left to see which.", cutTop(body, 18), Font::Small, th::faint);
      return;
    }
    const std::string mid = m->id;
    const Color cat = th::category(d->category);
    cutTop(body, 6);
    Rect t = cutTop(body, 26);
    gfx.fill(Rect{t.x, t.y + 6, 3, 14}, cat);
    gfx.text(W(d->name), Rect{t.x + 10, t.y, t.w - 10, t.h}, Font::Title, th::text);
    gfx.text(W(mid) + L"  ·  " + W(d->type), cutTop(body, 18), Font::MonoSmall, th::faint);
    if (!d->help.empty()) gfx.text(W(d->help), cutTop(body, 18), Font::Small, th::dim);
    Rect wraps = cutTop(body, 18);
    gfx.text(L"rpDSPx86: " + W(d->wraps), wraps, Font::Small, alpha(th::copper, 0.85f));

    if (d->rateSelectable) {
      cutTop(body, 8);
      static const std::vector<std::wstring> rates = {L"Per voice", L"Once (global)"};
      const int cur = m->global ? 1 : 0;
      const int pick = ui.segmented(id("rate", std::hash<std::string>{}(mid)), cutTop(body, 24), rates, cur);
      if (pick >= 0 && pick != cur) {
        engine().edit().find(mid)->global = pick == 1;
        inst.commitEdit();
        m = nullptr;  // sanitize() rebuilt the module list
      }
    } else {
      gfx.text(d->rate == Rate::Global ? L"Runs once for the whole patch" : L"Runs per voice", cutTop(body, 18),
               Font::Tiny, th::faint);
    }

    // `m` may dangle from here: the rate switch above commits, and sanitize() rebuilds the
    // module list. Re-find by id, and don't use `note` after the picker (it commits too).
    if (const PatchModule* note = d->type == "io.note" ? p.find(mid) : nullptr) {
      const std::wstring warn = silentText(*note);
      section(body, L"MIDI INPUT");
      noteInSourcePicker(*note, cutTop(body, 26, 4), 1);
      if (!warn.empty()) {
        Rect w = cutTop(body, 20);
        gfx.fillRound(w, 3, alpha(th::warn, 0.10f));
        gfx.fillCircle(w.x + 8, w.cy(), 3, th::warn);
        gfx.text(warn, Rect{w.x + 17, w.y, w.w - 21, w.h}, Font::Small, th::warn);
      }
      gfx.text(L"Each Note In is a part: its own input, channel and voices", cutTop(body, 18), Font::Tiny,
               th::faint);
    }

    if (d->type == "io.final") {
      finalMixer(body, *d, mid);
    } else if (!d->params.empty()) {
      section(body, L"PARAMETERS");
      for (const auto& spec : d->params) {
        Rect row = cutTop(body, 26, 4);
        const float v = engine().param(mid, spec.key);
        float norm = spec.toNorm(v);
        float modDepth = 0;
        for (const auto& mr : p.mods)
          if (mr.to.module == mid && mr.to.port == spec.key) modDepth += mr.depth;
        const uint64_t wid = id(mid + "/" + spec.key, 3);
        if (ui.slider(wid, row, norm, spec.toNorm(spec.def), W(spec.name), paramText(*d, spec, spec.fromNorm(norm)),
                      th::glass, modDepth))
          inst.setParam(mid, spec.key, spec.fromNorm(norm));
        if (!spec.modulatable) continue;  // not a mod-route drop target
        if (row.y >= inspectorBody.y && row.b() <= inspectorBody.b()) paramRows.push_back({row, mid, spec.key});
        if (drag == Drag::Cable && row.contains(ui.in.mx, ui.in.my)) gfx.strokeRound(row, 3, th::mod, 1.5f);
      }
      gfx.text(L"Double-click resets · Shift drags finely · Ctrl+wheel nudges", cutTop(body, 18), Font::Tiny,
               th::faint);
    }

    // The Final Output's per-channel peaks (4..11) are on its mixer strips.
    const int readouts = d->type == "io.final" ? std::min(d->readouts, 4) : d->readouts;
    if (readouts > 0) {
      section(body, L"READOUTS");
      for (int i = 0; i < readouts; ++i) {
        Rect row = cutTop(body, 20);
        gfx.text(readoutLabel(d->type, i), row, Font::Small, th::dim);
        gfx.text(readoutValue(d->type, i, engine().readout(mid, i)), row, Font::Mono, th::text, HA::R);
      }
    }

    // Modulation into and out of this module.
    std::vector<size_t> routes;
    for (size_t i = 0; i < p.mods.size(); ++i)
      if (p.mods[i].to.module == mid || p.mods[i].from.module == mid) routes.push_back(i);
    section(body, L"MODULATION");
    if (routes.empty()) {
      gfx.text(L"Drag a cable from any output onto a parameter above.", cutTop(body, 18), Font::Small, th::faint);
    }
    int removeAt = -1;
    for (size_t i : routes) {
      const ModRoute& mr = p.mods[i];
      Rect row = cutTop(body, 24, 4);
      Rect x = cutRight(row, 22, 4);
      float norm = (mr.depth + 1.f) * 0.5f;
      const std::wstring label = W(mr.from.module) + L"." + W(mr.from.port) + L" › " +
                                 (mr.to.module == mid ? W(mr.to.port) : W(mr.to.module) + L"." + W(mr.to.port));
      if (ui.slider(id("mod", i * 977 + std::hash<std::string>{}(mr.to.port)), row, norm, 0.5f, label,
                    fmt(L"%+.0f%%", (norm * 2 - 1) * 100), th::mod)) {
        engine().edit().mods[i].depth = std::clamp(norm * 2.f - 1.f, -1.f, 1.f);
        deferCommit = true;
      }
      if (ui.button(id("modx", i), x, L"×")) removeAt = int(i);
    }
    if (removeAt >= 0) {
      engine().edit().mods.erase(engine().edit().mods.begin() + removeAt);
      inst.commitEdit();
    }

    section(body, L"");
    if (ui.button(id("remove", std::hash<std::string>{}(mid)), cutTop(body, 26), L"Remove module")) removeModule(mid);
  }

  void patchTab(Rect& body) {
    Patch& p = engine().edit();
    section(body, L"PATCH");
    // Name: click to edit in place.
    Rect nameR = cutTop(body, 28, 6);
    const uint64_t nameId = id("name");
    if (edit.active && edit.wid == nameId) {
      gfx.fillRound(nameR, 4, th::inset);
      gfx.strokeRound(nameR, 4, th::copper);
      const bool caret = std::fmod(ui.time, 1.0) < 0.6;
      gfx.text(edit.text + (caret ? L"│" : L""), nameR.inset(8, 0), Font::Bold, th::text);
    } else {
      if (ui.button(nameId, nameR, W(p.name))) {
        edit.active = true;
        edit.wid = nameId;
        edit.text = W(p.name);
        edit.commit = [this](const std::wstring& s) {
          if (s.empty()) return;
          engine().edit().name = narrow(s);
          inst.commitEdit();
        };
      }
      if (ui.isHot(nameId)) ui.tooltip(L"Click to rename (Enter to keep, Esc to cancel)");
    }
    gfx.text(L"Category: " + W(p.category) + L"   ·   " + std::to_wstring(p.modules.size()) + L" modules, " +
                 std::to_wstring(p.cables.size()) + L" cables, " + std::to_wstring(p.mods.size()) + L" mod routes",
             cutTop(body, 18), Font::Small, th::faint);

    section(body, L"VOICES");
    {
      float n = float(p.polyphony - 1) / float(kMaxLanes - 1);
      if (ui.slider(id("poly"), cutTop(body, 26, 4), n, 7.f / 15.f, L"Polyphony", std::to_wstring(p.polyphony))) {
        p.polyphony = 1 + int(std::lround(n * float(kMaxLanes - 1)));
        deferCommit = true;
      }
      float g = std::sqrt(std::clamp(p.glide / 2.f, 0.f, 1.f));
      if (ui.slider(id("glide"), cutTop(body, 26, 4), g, 0, L"Glide", fmt(L"%.0f ms", p.glide * 1000))) {
        p.glide = g * g * 2.f;
        engine().command(Command{CommandType::SetGlide, 0, p.glide});
        deferCommit = true;
      }
      float b = (p.bendRange - 1.f) / 47.f;
      if (ui.slider(id("bend"), cutTop(body, 26, 4), b, 1.f / 47.f, L"Pitch bend range",
                    fmt(L"±%.0f st", p.bendRange))) {
        p.bendRange = std::round(1.f + b * 47.f);
        engine().command(Command{CommandType::SetBendRange, 0, p.bendRange});
        deferCommit = true;
      }
    }

    section(body, L"CLOCK");
    {
      float t = (p.tempo - 20.f) / 280.f;
      const bool ext = engine().externalClock();
      if (ui.slider(id("tempo"), cutTop(body, 26, 4), t, 100.f / 280.f, ext ? L"Tempo (following MIDI clock)" : L"Tempo",
                    fmt(L"%.1f BPM", ext ? engine().tempo() : p.tempo))) {
        p.tempo = std::round((20.f + t * 280.f) * 2.f) / 2.f;
        engine().command(Command{CommandType::SetTempo, 0, p.tempo});
        deferCommit = true;
      }
      Rect row = cutTop(body, 26, 4);
      const bool running = engine().running();
      if (ui.button(id("transport"), cutLeft(row, 90, 8), running ? L"Stop" : L"Play", !running))
        engine().command(Command{running ? CommandType::TransportStop : CommandType::TransportPlay, 0, 0});
      gfx.text(fmt(L"beat %.2f", engine().beatPosition()), row, Font::MonoSmall, th::dim);
    }

    section(body, L"PRESET FILES");
    {
      Rect row = cutTop(body, 26, 6);
      if (ui.button(id("save2"), cutLeft(row, 150, 8), L"Save as user preset", true)) savePreset();
      const int prog = inst.program();
      const bool user = prog >= 0 && prog < inst.presets().size() && !inst.presets().at(prog).factory;
      const bool armed = ui.time < deleteArmedUntil;
      if (ui.button(id("deluser"), row, armed ? L"Click again to delete" : L"Delete user preset", false, user)) {
        if (!armed) {
          deleteArmedUntil = ui.time + 3;
        } else {
          std::string err;
          deleteArmedUntil = 0;
          if (inst.presets().removeUser(prog, &err))
            say(L"Deleted the preset file");
          else
            say(L"Couldn't delete: " + W(err), 6);
        }
      }
      gfx.text(inst.presets().userFolder().wstring(), cutTop(body, 18), Font::Tiny, th::faint);
    }
  }

  void ciTab(Rect& body) {
    ci::Responder& r = inst.ci();
    section(body, L"MIDI-CI RESPONDER");
    auto kv = [&](const std::wstring& k, const std::wstring& v) {
      Rect row = cutTop(body, 20);
      gfx.text(k, row, Font::Small, th::dim);
      gfx.text(v, row, Font::Mono, th::text, HA::R);
    };
    wchar_t muid[32];
    std::swprintf(muid, 32, L"0x%07X", r.muid());
    kv(L"MUID", muid);
    kv(L"Device", L"7D 00 00 · family 0002 · model 0001");
    kv(L"Peers seen", std::to_wstring(r.peerCount()));
    kv(L"Messages received", std::to_wstring(r.received()));
    kv(L"Rejected (NAK)", std::to_wstring(r.rejected()));
    kv(L"Subscribers: parameters", std::to_wstring(r.subscriberCount("X-ParamValues")));
    kv(L"Subscribers: patch", std::to_wstring(r.subscriberCount("X-Patch")));
    kv(L"Subscribers: program list", std::to_wstring(r.subscriberCount("ProgramList")));
    if (sv.midi) kv(L"Transport", sv.midi->backendName());

    section(body, L"PROFILES");
    static const wchar_t* names[] = {L"MPE (lower zone)", L"Hardware macro knobs", L"Follow MIDI clock"};
    for (int i = 0; i < 3; ++i) {
      Rect row = cutTop(body, 26, 4);
      const bool on = inst.profileOn(size_t(i));
      if (ui.chip(id("ciprof", uint64_t(i)), cutLeft(row, 200, 8), names[i], on, th::ci))
        inst.setProfileFromUi(size_t(i), !on);
      gfx.text(on ? L"enabled" : L"disabled", row, Font::Small, on ? th::ok : th::faint, HA::R);
    }

    section(body, L"PROPERTY EXCHANGE RESOURCES");
    for (const wchar_t* res : {L"ResourceList", L"DeviceInfo", L"ChannelList", L"ProgramList", L"ChCtrlList",
                               L"X-ModuleCatalog", L"X-Patch", L"X-ParamValues"})
      gfx.text(res, cutTop(body, 17), Font::MonoSmall, th::dim);

    section(body, L"TRAFFIC");
    const auto log = inst.ciLog();
    if (log.empty()) gfx.text(L"Nothing yet. A MIDI-CI initiator will show up here.", cutTop(body, 18), Font::Small, th::faint);
    const size_t first = log.size() > 60 ? log.size() - 60 : 0;
    for (size_t i = log.size(); i-- > first;) {
      const auto& e = log[i];
      Rect row = cutTop(body, 18);
      gfx.text(e.outgoing ? L"→" : L"←", Rect{row.x, row.y, 14, row.h}, Font::Small,
               e.outgoing ? th::copper : th::ci);
      wchar_t pre[32];
      std::swprintf(pre, 32, L"%02X  %07X", e.subId2, e.peerMuid);
      gfx.text(pre, Rect{row.x + 16, row.y, 92, row.h}, Font::MonoSmall, th::faint);
      gfx.text(W(e.text), Rect{row.x + 110, row.y, row.w - 110, row.h}, Font::Small, th::dim);
    }
  }

  // ---------------------------------------------------------------- bottom
  void drawBottom(Rect r) {
    gfx.fill(r, th::panel);
    gfx.line(r.x, r.y + 0.5f, r.r(), r.y + 0.5f, th::border);
    Rect macros = cutTop(r, kMacroH).inset(14, 6);
    Rect controls = cutRight(macros, 116, 14);
    const Rect toggle{controls.x, controls.cy() - 14, controls.w, 28};
    const uint64_t keysId = id("keyboard-visibility");
    const bool wasVisible = showKeyboard;
    if (ui.button(keysId, toggle, wasVisible ? L"Hide keys" : L"On-screen keys")) {
      showKeyboard = !wasVisible;
      if (!showKeyboard) releaseMouseNote();
    }
    if (ui.isHot(keysId)) ui.tooltip(L"Play with the mouse, or use A W S E D F T G Y H U J K and Z / X for octave.");
    front->drawMacros(macros);
    if (wasVisible && showKeyboard) drawKeyboard(r.inset(14, 4));
  }

  void drawKeyboard(Rect r) {
    Rect info = cutLeft(r, 92, 8);
    gfx.text(L"KEYS", Rect{info.x, info.y + 4, info.w, 16}, Font::Header, th::dim);
    gfx.text(L"Octave " + std::to_wstring(kbBase / 12 - 1), Rect{info.x, info.y + 24, info.w, 14}, Font::Small,
             th::faint);
    gfx.text(L"Z X shift", Rect{info.x, info.y + 40, info.w, 14}, Font::Tiny, th::faint);
    gfx.text(engine().mpe() ? L"MPE on" : L"MIDI 2.0", Rect{info.x, info.y + 54, info.w, 14}, Font::Tiny, th::ci);

    const int first = kbBase - 12, last = kbBase + 36;  // four octaves around the PC-key octave
    int whites = 0;
    for (int n = first; n <= last; ++n)
      if (!isBlackKey(n)) ++whites;
    const float ww = r.w / float(whites);
    std::vector<std::pair<int, Rect>> keys;
    int wi = 0;
    for (int n = first; n <= last; ++n) {
      if (isBlackKey(n)) continue;
      keys.push_back({n, Rect{r.x + float(wi) * ww, r.y, ww - 1, r.h}});
      ++wi;
    }
    wi = 0;
    for (int n = first; n <= last; ++n) {
      if (isBlackKey(n)) {
        keys.push_back({n, Rect{r.x + float(wi) * ww - ww * 0.32f, r.y, ww * 0.64f, r.h * 0.6f}});
      } else {
        ++wi;
      }
    }
    const uint64_t kid = id("keyboard");
    ui.hit(kid, r);
    // Black keys are drawn last, so test them first.
    auto noteAt = [&](float x, float y) {
      for (auto it = keys.rbegin(); it != keys.rend(); ++it)
        if (it->second.contains(x, y)) return it->first;
      return -1;
    };
    if (ui.pressedOn(kid)) {
      const int n = noteAt(ui.in.mx, ui.in.my);
      if (n >= 0 && n <= 127) {
        Rect kr;
        for (auto& k : keys)
          if (k.first == n) kr = k.second;
        const float vel = std::clamp(0.3f + 0.7f * (ui.in.my - kr.y) / kr.h, 0.05f, 1.f);
        mouseNote = n;
        mouseNoteX = ui.in.mx;
        mouseNoteY = ui.in.my;
        inst.receiveUmp(m2NoteOn(0, uint8_t(n), uint16_t(vel * 65535)));
      }
    }
    if (mouseNote >= 0 && ui.isActive(kid) && ui.in.down) {
      // Per-note expression: up = pressure, sideways = per-note pitch (2 semitones per key width).
      const float pressure = std::clamp((mouseNoteY - ui.in.my) / 60.f, 0.f, 1.f);
      const float semis = std::clamp((ui.in.mx - mouseNoteX) / ww * 2.f, -48.f, 48.f);
      inst.receiveUmp(m2PolyPressure(0, uint8_t(mouseNote), fromUnit(pressure)));
      inst.receiveUmp(m2PerNoteBend(0, uint8_t(mouseNote), fromBipolar(semis / 48.f)));
      ui.cursor = IDC_SIZEALL;
    }
    if (!ui.in.down || ui.in.released) releaseMouseNote();

    for (const auto& [n, kr] : keys) {
      const bool held = n == mouseNote || std::find(pcNote.begin(), pcNote.end(), n) != pcNote.end();
      const bool black = isBlackKey(n);
      Color c = black ? rgb(0x1B1F27) : rgb(0xC9CED8);
      if (held) c = black ? th::copper : mix(c, th::copper, 0.7f);
      gfx.fillRound(kr, 3, c);
      if (!black) gfx.strokeRound(kr, 3, th::border);
      if (n % 12 == 0 && !black)
        gfx.text(L"C" + std::to_wstring(n / 12 - 1), Rect{kr.x, kr.b() - 16, kr.w, 14}, Font::Tiny, th::faint, HA::C);
      if (n >= kbBase && n <= kbBase + 12 && !black)
        gfx.fill(Rect{kr.x + kr.w * 0.5f - 2, kr.b() - 22, 4, 4}, alpha(th::copper, 0.7f));
    }
  }

  void drawToast(Rect canvas) {
    const std::wstring msg = !toast.empty() && ui.time < toastUntil ? toast : std::wstring();
    if (msg.empty()) return;
    const float w = std::min(canvas.w - 40, gfx.textWidth(msg, Font::Normal) + 32);
    Rect t{canvas.x + (canvas.w - w) * 0.5f, canvas.y + 14, w, 32};
    gfx.fillRound(t, 6, th::panelHi);
    gfx.strokeRound(t, 6, alpha(th::copper, 0.7f));
    gfx.text(msg, t.inset(16, 0), Font::Normal, th::text, HA::C);
  }

  // ---------------------------------------------------------------- input
  void mouseAt(LPARAM lp, WPARAM wp) {
    ui.in.mx = toDip(GET_X_LPARAM(lp));
    ui.in.my = toDip(GET_Y_LPARAM(lp));
    ui.in.shift = (wp & MK_SHIFT) != 0;
    ui.in.ctrl = (wp & MK_CONTROL) != 0;
  }

  // Keep the capture while any button is still held (e.g. left released mid right-drag).
  void releaseCaptureIfIdle() {
    if (!ui.in.down && !ui.in.rdown && !ui.in.mdown && GetCapture() == hwnd) ReleaseCapture();
  }

  void keyboardNote(int note, bool on) {
    if (note < 0 || note > 127) return;
    inst.receiveUmp(on ? m2NoteOn(0, uint8_t(note), uint16_t(0.75f * 65535)) : m2NoteOff(0, uint8_t(note)));
  }

  void releaseMouseNote() {
    if (mouseNote < 0) return;
    inst.receiveUmp(m2PerNoteBend(0, uint8_t(mouseNote), fromBipolar(0)));
    keyboardNote(mouseNote, false);
    mouseNote = -1;
  }

  void releaseAllKeys() {
    for (int& n : pcNote)
      if (n >= 0) {
        keyboardNote(n, false);
        n = -1;
      }
    releaseMouseNote();
  }

  bool keyDown(WPARAM wp, LPARAM lp) {
    if (edit.active) {
      if (wp == VK_RETURN) {
        edit.active = false;
        if (edit.commit) edit.commit(edit.text);
      } else if (wp == VK_ESCAPE) {
        edit.active = false;
      }
      return true;
    }
    if (chooserKey(wp)) return true;
    if (front->handlePageShortcut(wp)) return true;
    if (wp == VK_ESCAPE) {
      if (ui.dismissPopup()) return true;
      if (front->escape()) return true;
      // First Escape cancels a gesture in progress; with nothing going on it clears the selection.
      const bool busy = drag != Drag::None || panButton != PanButton::None;
      if (drag == Drag::Module && dragMoved) {  // put the cards back where they were
        for (const auto& g : grabs)
          if (PatchModule* m = engine().edit().find(g.id)) {
            m->x = g.x;
            m->y = g.y;
          }
      }
      if (drag == Drag::Amount && dragMoved && amountPressRevision == inst.patchLoadRevision()) {
        const bool restored = engine().setPortAmount(dragPort.module, dragPort.port, amountInput, amountAtPress);
        if (restored && !amountWasSet) {
          PatchModule* m = engine().edit().find(dragPort.module);
          (amountInput ? m->inputAmounts : m->outputAmounts).erase(dragPort.port);
        }
      }
      grabs.clear();
      drag = Drag::None;
      panButton = PanButton::None;
      panning = false;
      detachedCable = -1;
      selectedCable = -1;
      if (!busy && front->page() == FrontPanel::PatchPage) {
        if (moduleFocus.module.empty()) clearSelection();
        else restoreModuleFocus();
      }
      return true;
    }
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    if (ctrl && wp == 'O') {
      if (!(lp & (1 << 30))) {
        ui.dismissPopup();
        front->setPage(FrontPanel::Clip);
        clipDialog = ClipDialog::Open;
      }
      return true;
    }
    if (ctrl && wp == 'R') {
      if (!(lp & (1 << 30))) toggleRecording();
      return true;
    }
    if (!ctrl && front->page() == FrontPanel::Clip && wp == VK_SPACE && !recording()) {
      if (!(lp & (1 << 30))) sv.clip->toggle();
      return true;
    }
    if (ctrl && wp == 'S') {
      savePreset();
      return true;
    }
    if (ctrl && wp == 'A' && front->page() == FrontPanel::PatchPage) {
      selectAll();
      return true;
    }
    if (wp == VK_DELETE || wp == VK_BACK) {
      if (front->page() == FrontPanel::PatchPage) deleteSelection();
      return true;
    }
    if (lp & (1 << 30)) return true;  // auto-repeat never retriggers
    if (ctrl || GetKeyState(VK_MENU) < 0) return false;
    const int off = pcKeyOffset(wp);
    if (off >= 0 && wp < 256 && pcNote[wp] < 0) {
      const int note = kbBase + off;
      if (note <= 127) {
        keyboardNote(note, true);
        pcNote[wp] = note;
      }
    } else if (wp == 'Z' && kbBase >= 24) {
      kbBase -= 12;
    } else if (wp == 'X' && kbBase + 36 <= 127) {
      kbBase += 12;
    }
    return true;
  }

  LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
    const bool inputOk = !testMode;
    switch (msg) {
      case WM_SIZE:
        if (rt) rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        if (sizeMoving) render();
        return 0;
      case WM_DPICHANGED: {
        dpi = HIWORD(wp);
        if (rt) rt->SetDpi(float(dpi), float(dpi));
        const RECT* s = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd, nullptr, s->left, s->top, s->right - s->left, s->bottom - s->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
      }
      case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        const UINT d = hwnd ? GetDpiForWindow(hwnd) : dpi;
        RECT r{0, 0, LONG(kMinW * float(d) / 96.f), LONG(kMinH * float(d) / 96.f)};
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, d);
        mmi->ptMinTrackSize.x = r.right - r.left;
        mmi->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
      }
      case WM_ENTERSIZEMOVE:
        sizeMoving = true;
        SetTimer(hwnd, 1, 16, nullptr);
        return 0;
      case WM_EXITSIZEMOVE:
        sizeMoving = false;
        KillTimer(hwnd, 1);
        return 0;
      case WM_TIMER:
        if (sizeMoving) render();
        return 0;
      case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        if (sizeMoving) render();
        return 0;
      }
      case WM_ERASEBKGND: return 1;
      case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
          SetCursor(LoadCursorW(nullptr, ui.cursor));
          return TRUE;
        }
        break;
      case WM_MOUSEMOVE:
        if (inputOk) mouseAt(lp, wp);
        return 0;
      case WM_LBUTTONDOWN:
      case WM_LBUTTONDBLCLK:
        if (!inputOk) return 0;
        mouseAt(lp, wp);
        SetCapture(hwnd);
        SetFocus(hwnd);
        if (edit.active) {  // clicking elsewhere keeps the edit
          edit.active = false;
          if (edit.commit) edit.commit(edit.text);
        }
        ui.in.down = true;
        ui.in.pressed = true;
        if (msg == WM_LBUTTONDBLCLK) ui.in.dbl = true;
        return 0;
      case WM_LBUTTONUP:
        if (!inputOk) return 0;
        mouseAt(lp, wp);
        ui.in.down = false;
        ui.in.released = true;
        releaseCaptureIfIdle();
        return 0;
      // Right and middle buttons capture too, so a pan or a right click finishes off the window.
      // CS_DBLCLKS turns a quick second press into *DBLCLK, which is just another press here.
      case WM_RBUTTONDOWN:
      case WM_RBUTTONDBLCLK:
        if (!inputOk) return 0;
        mouseAt(lp, wp);
        SetCapture(hwnd);
        SetFocus(hwnd);
        ui.in.rdown = true;
        ui.in.rpressed = true;
        return 0;
      case WM_RBUTTONUP:
        if (!inputOk) return 0;
        mouseAt(lp, wp);
        ui.in.rdown = false;
        ui.in.rreleased = true;
        releaseCaptureIfIdle();
        return 0;
      case WM_MBUTTONDOWN:
      case WM_MBUTTONDBLCLK:
        if (!inputOk) return 0;
        mouseAt(lp, wp);
        SetCapture(hwnd);
        SetFocus(hwnd);
        ui.in.mdown = true;
        ui.in.mpressed = true;
        return 0;
      case WM_MBUTTONUP:
        if (!inputOk) return 0;
        mouseAt(lp, wp);
        ui.in.mdown = false;
        ui.in.mreleased = true;
        releaseCaptureIfIdle();
        return 0;
      case WM_CAPTURECHANGED:
        // Lost the mouse to another window: every held button counts as released.
        if (reinterpret_cast<HWND>(lp) == hwnd) return 0;
        if (ui.in.down) {
          ui.in.down = false;
          ui.in.released = true;
        }
        if (ui.in.rdown) {
          ui.in.rdown = false;
          ui.in.rreleased = true;
        }
        if (ui.in.mdown) {
          ui.in.mdown = false;
          ui.in.mreleased = true;
        }
        return 0;
      case WM_MOUSEWHEEL: {
        if (!inputOk) return 0;
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        ui.in.mx = toDip(p.x);
        ui.in.my = toDip(p.y);
        ui.in.shift = (GET_KEYSTATE_WPARAM(wp) & MK_SHIFT) != 0;
        ui.in.ctrl = (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) != 0;
        ui.in.wheel += float(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA;
        return 0;
      }
      case WM_KEYDOWN:
        if (!inputOk) return 0;
        ui.in.shift = GetKeyState(VK_SHIFT) < 0;
        ui.in.ctrl = GetKeyState(VK_CONTROL) < 0;
        if (keyDown(wp, lp)) return 0;
        break;
      case WM_SYSKEYDOWN:
        if (inputOk && wp == VK_F10 && !(lp & (1 << 29)) && keyDown(wp, lp)) return 0;
        break;
      case WM_CHAR:
        if (!edit.active && chooser.open) {
          chooserChar(wchar_t(wp));
        } else if (edit.active) {
          if (wp == 8) {
            if (!edit.text.empty()) edit.text.pop_back();
          } else if (wp >= 32 && edit.text.size() < 48) {
            edit.text.push_back(wchar_t(wp));
          }
        }
        return 0;
      case WM_KEYUP:
        if (!inputOk) return 0;
        ui.in.shift = GetKeyState(VK_SHIFT) < 0;
        ui.in.ctrl = GetKeyState(VK_CONTROL) < 0;
        if (wp < 256 && pcNote[wp] >= 0) {
          keyboardNote(pcNote[wp], false);
          pcNote[wp] = -1;
        }
        return 0;
      case WM_KILLFOCUS:
        releaseAllKeys();
        return 0;
      case WM_CLOSE:
        releaseAllKeys();
        stopRecording();  // never lose a take
        DestroyWindow(hwnd);
        return 0;
      case WM_ENDSESSION:
        if (wp) stopRecording();  // logoff or shutdown: no WM_CLOSE comes
        return 0;
      case WM_DESTROY:
        discardTarget();
        hwnd = nullptr;
        PostQuitMessage(exitCode);
        return 0;
      default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Impl* self = nullptr;
    if (msg == WM_NCCREATE) {
      self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
      self->hwnd = h;
    } else {
      self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    }
    if (self && self->hwnd) return self->handle(msg, wp, lp);
    return DefWindowProcW(h, msg, wp, lp);
  }
};

AppWindow::AppWindow(AppServices services) : impl_(std::make_unique<Impl>(std::move(services))) {}

AppWindow::~AppWindow() {
  if (impl_->hwnd) {
    SetWindowLongPtrW(impl_->hwnd, GWLP_USERDATA, 0);
    DestroyWindow(impl_->hwnd);
  }
  impl_->discardTarget();
  if (impl_->comInit) CoUninitialize();
}

bool AppWindow::create(HINSTANCE instance, int showCommand, const UiTestOptions& test, const std::wstring& clipPath) {
  Impl& d = *impl_;
  d.comInit = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
  if (!d.gfx.init()) return false;
  d.test = test;
  d.testMode = !test.screenshotPath.empty();

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_DBLCLKS;
  wc.lpfnWndProc = &Impl::wndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
  if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  wc.lpszClassName = kClassName;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

  if (!CreateWindowExW(0, kClassName, L"Alembic", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                       nullptr, instance, &d))
    return false;
  HWND hwnd = d.hwnd;
  d.dpi = GetDpiForWindow(hwnd);
  BOOL dark = TRUE;
  DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

  const float s = float(d.dpi) / 96.f;
  RECT wr{0, 0, LONG(kDesignW * s), LONG(kDesignH * s)};
  AdjustWindowRectExForDpi(&wr, WS_OVERLAPPEDWINDOW, FALSE, 0, d.dpi);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
  const RECT& work = mi.rcWork;
  const int workW = work.right - work.left, workH = work.bottom - work.top;
  const int ww = std::min<int>(wr.right - wr.left, workW), wh = std::min<int>(wr.bottom - wr.top, workH);
  SetWindowPos(hwnd, nullptr, work.left + (workW - ww) / 2, work.top + (workH - wh) / 2, ww, wh,
               SWP_NOZORDER | SWP_NOACTIVATE);

  d.lastFrameTime = double(nowMicros()) / 1e6;
  d.ui.time = d.lastFrameTime;
  if (d.testMode) {
    // Lay the canvas out for the capture size, select what was asked and play a chord so meters move.
    d.canvasRect = Rect{kPaletteW, kTopH + kStripH, float(test.width) - kPaletteW - kInspectorW,
                        float(test.height) - kTopH - kStripH - kMacroH};
    if (!d.front->setPageFromName(test.page) && !test.select.empty())
      d.front->setPage(FrontPanel::PatchPage);  // --select shows the module on the canvas
    d.fitView();
    d.tab = std::clamp(test.tab, 0, 2);
    if (!test.select.empty()) d.selected = test.select;
    if (test.playChord)
      for (int n : {48, 55, 60, 64}) d.keyboardNote(n, true);
  }
  if (!d.sv.startupMessage.empty()) d.say(d.sv.startupMessage, 6);
  if (!clipPath.empty()) d.loadClip(clipPath);
  ShowWindow(hwnd, d.testMode ? SW_SHOWNOACTIVATE : showCommand);
  UpdateWindow(hwnd);
  return true;
}

int AppWindow::run() {
  Impl& d = *impl_;
  MSG msg{};
  for (;;) {
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) return int(msg.wParam);
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    if (!d.hwnd) {
      WaitMessage();
      continue;
    }
    if (IsIconic(d.hwnd)) {
      d.update();  // keep MIDI-CI and the engine's queues moving
      MsgWaitForMultipleObjects(0, nullptr, FALSE, 30, QS_ALLINPUT);
      continue;
    }
    d.render();
    if (FAILED(DwmFlush())) Sleep(8);
  }
}

}  // namespace alembic::win
