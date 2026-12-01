// The Monitor page. Layout and drawing follow MIDI2Sound's panel_monitor.cpp
// and panel_live.cpp; the data comes from Alembic's Instrument and Engine.

#include "win/monitor_view.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <tuple>

#include "core/module.h"
#include "host/instrument.h"
#include "win/win_common.h"

namespace alembic::win {

using namespace ui;
using monitor::Cat;
using monitor::kCatCount;

namespace {

// Monitor categories (order == monitor::Cat), as in MIDI2Sound.
constexpr Color kCatColors[kCatCount] = {
    rgb(0x48E08C),  // Notes
    rgb(0xFF3EA5),  // Pressure
    rgb(0x4F8DFF),  // CC / RPN / NRPN
    rgb(0xA77BFF),  // Pitch Bend
    rgb(0x2CD4C0),  // Per-note
    rgb(0xE6E36A),  // Program
    rgb(0x8E98A8),  // System
    rgb(0x7FA9D6),  // SysEx / Data
    rgb(0xB9B5FF),  // Stream
    rgb(0x9BCF62),  // Flex
    rgb(0x6B7585),  // Utility
};
constexpr Color kPressure = kCatColors[monitor::kCatPressure];
constexpr Color kNote = th::ok;
constexpr Color kEnv2 = th::warn;

std::wstring fmtw(const wchar_t* f, ...) {
  wchar_t b[256];
  va_list a;
  va_start(a, f);
  std::vswprintf(b, 256, f, a);
  va_end(a);
  return b;
}

std::wstring withThousands(uint64_t v) {
  std::wstring s = std::to_wstring(v);
  for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), 1, L',');
  return s;
}

std::wstring catName(int c) { return widen(monitor::kCatNames[c]); }

float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

float toDbNorm(float lin) {
  if (lin <= 1e-5f) return 0;
  return clamp01((20.0f * std::log10(lin) + 48.0f) / 48.0f);
}

void hBar(Gfx& g, const Rect& r, float v, Color c, Color bg = th::inset) {
  g.fillRound(r, 2, bg);
  const float w = r.w * clamp01(v);
  if (w > 0.5f) g.fillRound(Rect{r.x, r.y, w, r.h}, 2, c);
}

void vBar(Gfx& g, const Rect& r, float v, Color c) {
  g.fill(r, th::inset);
  const float h = r.h * clamp01(v);
  if (h > 0.5f) g.fill(Rect{r.x, r.b() - h, r.w, h}, c);
}

void vBarBipolar(Gfx& g, const Rect& r, float v, Color c) {
  g.fill(r, th::inset);
  v = std::clamp(v, -1.f, 1.f);
  const float mid = r.cy();
  const float h = r.h * 0.5f * std::fabs(v);
  if (h > 0.5f) g.fill(Rect{r.x, v > 0 ? mid - h : mid, r.w, h}, c);
  g.line(r.x, mid, r.r(), mid, th::borderHi, 1.f);
}

void led(Gfx& g, float cx, float cy, float rad, Color c, float k) {
  k = clamp01(k);
  if (k > 0.02f) g.fillCircle(cx, cy, rad + 3.f, alpha(c, 0.18f * k));
  g.fillCircle(cx, cy, rad, mix(th::ghost, c, k));
  g.strokeCircle(cx, cy, rad, th::border, 1.f);
}

// Sub-header with a rule underneath (taken off the top of r).
void subHeader(Gfx& g, Rect& r, std::wstring_view s, std::wstring_view right = {}) {
  const Rect h = cutTop(r, 15, 3);
  g.text(s, h, Font::Tiny, th::dim);
  if (!right.empty()) g.text(right, h, Font::Tiny, th::faint, HA::R);
  g.line(h.x, h.b(), h.r(), h.b(), th::border, 1.0f);
}

void statLine(Gfx& g, Rect& r, float lh, std::wstring_view label, std::wstring_view value, Color dot = Color{},
              Color valueCol = th::text) {
  const Rect l = cutTop(r, lh);
  float x = l.x;
  if (dot.a > 0) {
    g.fillCircle(l.x + 4, l.cy(), 3.0f, dot);
    x += 12;
  }
  g.text(label, {x, l.y, l.r() - x, l.h}, Font::Small, th::dim);
  g.text(value, l, Font::Mono, valueCol, HA::R);
}

bool isCategory(const PatchModule& m, const char* category) {
  const ModuleDef* d = findModule(m.type);
  return d && d->category == category;
}

}  // namespace

MonitorView::MonitorView(Ui& u, Instrument& i, Hooks hooks) : ui(u), gfx(u.g()), inst(i), hooks_(std::move(hooks)) {
  timeBase_ = inst.clockMicros();
}

// The log's writer thread resolves names through hooks_.sourceName, which
// lives with the window: stop it before the window goes.
MonitorView::~MonitorView() { inst.midiLog().stop(); }

std::function<std::string(uint16_t)> MonitorView::logNames() const {
  auto fn = hooks_.sourceName;
  return [fn](uint16_t s) { return fn ? narrow(fn(s)) : std::string(); };
}

void MonitorView::toggleRecording() {
  MidiLog& log = inst.midiLog();
  auto say = [&](std::wstring m, double secs) {
    if (hooks_.say) hooks_.say(std::move(m), secs);
  };
  if (log.recording()) {
    const std::filesystem::path p = log.path();
    const uint64_t n = log.count(), lost = log.dropped();
    log.stop();
    say(L"Saved " + withThousands(n) + L" packets to Logs\\" + p.filename().wstring() +
            (lost ? L"  (" + withThousands(lost) + L" dropped)" : std::wstring()),
        6);
    return;
  }
  if (hooks_.logsDir.empty()) {
    say(L"No folder for MIDI logs", 4);
    return;
  }
  const std::wstring stamp = widen(csvlog::fileTimestamp());
  std::filesystem::path file = hooks_.logsDir / (L"midi_" + stamp + L".csv");
  std::error_code ec;
  for (int n = 2; std::filesystem::exists(file, ec) && n < 1000; ++n)
    file = hooks_.logsDir / (L"midi_" + stamp + L"_" + std::to_wstring(n) + L".csv");
  std::string err;
  if (!log.start(file, logNames(), timeBase_, &err)) {
    say(L"Couldn’t start the MIDI log: " + widen(err), 6);
    return;
  }
  recStart_ = ui.time;
  say(L"Logging MIDI to Logs\\" + file.filename().wstring(), 4);
}

std::wstring MonitorView::exportFileName() { return L"midi_export_" + widen(csvlog::fileTimestamp()) + L".csv"; }

bool MonitorView::exportTo(const std::filesystem::path& file, std::wstring* error) {
  const monitor::Log& L = m_.log;
  std::vector<csvlog::Row> rows;
  rows.reserve(L.filtered().size());
  for (uint64_t seq : L.filtered()) {
    const monitor::Entry& e = L.at(seq);
    rows.push_back(csvlog::Row{e.p, int64_t(e.deltaUs)});
  }
  std::string err;
  if (!csvlog::writeFile(file, rows, logNames(), timeBase_, "Monitor export", &err)) {
    if (error) *error = widen(err);
    return false;
  }
  if (hooks_.say) hooks_.say(L"Exported " + withThousands(rows.size()) + L" packets to " + file.filename().wstring(), 5);
  return true;
}

void MonitorView::update() {
  ++frame_;
  m_.drain(inst.monitorTap(), ui.time);
  m_.updateRates(ui.time);

  // Peak meters with a 1.5 s hold.
  const StereoPeaks pk = inst.engine().masterPeaks();
  const float decay = std::exp(-ui.dt / 0.3f);
  peakL_ = std::max(pk.left, peakL_ * decay);
  peakR_ = std::max(pk.right, peakR_ * decay);
  if (pk.left >= holdL_ || ui.time - holdTL_ > 1.5) {
    holdL_ = pk.left;
    holdTL_ = ui.time;
  }
  if (pk.right >= holdR_ || ui.time - holdTR_ > 1.5) {
    holdR_ = pk.right;
    holdTR_ = ui.time;
  }

  // Drop cached row text for rows no longer visible.
  if (rowCache_.size() > 400) {
    for (auto it = rowCache_.begin(); it != rowCache_.end();)
      it = it->second.frame + 1 < frame_ ? rowCache_.erase(it) : std::next(it);
  }
}

const std::wstring& MonitorView::sourceName(uint16_t s) {
  if (ui.time - srcNamesTime_ > 3.0) {
    srcNames_.clear();
    srcNamesTime_ = ui.time;
  }
  auto it = srcNames_.find(s);
  if (it != srcNames_.end()) return it->second;
  std::wstring n;
  if (s == kSourceUi)
    n = L"On-screen keys";
  else if (s == kSourceMidiClip)
    n = L"Clip Player";
  else if (hooks_.sourceName)
    n = hooks_.sourceName(s);
  if (n.empty()) n = fmtw(L"source %u", unsigned(s));
  return srcNames_.emplace(s, std::move(n)).first->second;
}

MonitorView::RowText& MonitorView::rowText(const monitor::Entry& e) {
  auto it = rowCache_.find(e.seq);
  if (it != rowCache_.end()) {
    it->second.frame = frame_;
    return it->second;
  }
  RowText t;
  const uint64_t us = e.p.timeMicros > timeBase_ ? e.p.timeMicros - timeBase_ : 0;
  t.cells[0] = fmtw(L"%llu.%03llu.%03llu", us / 1000000ull, (us / 1000ull) % 1000ull, us % 1000ull);
  t.cells[1] = e.deltaUs >= 10000000ull ? fmtw(L"+%.1f s", double(e.deltaUs) / 1e6) : fmtw(L"+%llu", e.deltaUs);
  t.cells[2] = sourceName(e.p.source);
  t.cells[3] = widen(umpTypeName(e.p));
  {
    // The G / CH columns already show group and channel: drop the "G0 Ch1 " prefix.
    const std::string d = umpDescribe(e.p);
    size_t pos = 0;
    if (d.size() > 2 && d[0] == 'G' && d[1] >= '0' && d[1] <= '9') {
      const size_t sp = d.find(' ');
      if (sp != std::string::npos) {
        pos = sp + 1;
        if (d.compare(pos, 2, "Ch") == 0 && pos + 2 < d.size() && d[pos + 2] >= '0' && d[pos + 2] <= '9') {
          const size_t sp2 = d.find(' ', pos);
          if (sp2 != std::string::npos) pos = sp2 + 1;
        }
      }
    }
    t.cells[6] = widen(d.substr(pos));
  }
  t.cells[7] = widen(umpHex(e.p));
  const uint8_t mt = umpMt(e.p);
  t.cells[4] = (mt != 0x0 && mt != 0xF) ? fmtw(L"%u", unsigned(umpGroup(e.p))) : L"–";
  t.cells[5] = (mt == 0x2 || mt == 0x4) ? fmtw(L"%u", unsigned(umpChannel(e.p)) + 1u) : L"–";
  t.frame = frame_;
  return rowCache_.emplace(e.seq, std::move(t)).first->second;
}

void MonitorView::draw(Rect r) {
  r = r.inset(14, 10);
  const Rect live = cutBottom(r, std::clamp(r.h * 0.44f, 260.f, 420.f), 10);
  drawLog(r);
  drawLive(live);
}

// ------------------------------------------------------------------ MIDI MONITOR

void MonitorView::drawLog(Rect r) {
  monitor::Log& L = m_.log;
  ui.panelBox(r, L"MIDI MONITOR", th::glass);
  Rect body = r.inset(10, 6);
  Rect hb = cutTop(body, 22, 6);
  cutLeft(hb, 120);  // the panel title
  const Rect bAuto = cutRight(hb, 104, 6);
  const Rect bClear = cutRight(hb, 64, 6);
  const Rect bPause = cutRight(hb, 92, 12);
  const Rect bExport = cutRight(hb, 84, 6);
  const bool rec = inst.midiLog().recording();
  const Rect bRec = cutRight(hb, rec ? 112.f : 64.f, 12);
  if (ui.chip(id("mon-rec"), bRec, rec ? L"Stop REC" : L"REC", rec, th::bad)) toggleRecording();
  if (ui.isHot(id("mon-rec")))
    ui.tooltip(rec ? L"Stop and close the CSV file" : L"Log every incoming packet to a CSV file in the Logs folder");
  if (ui.button(id("mon-export"), bExport, L"EXPORT…", false, !L.filtered().empty())) exportRequested_ = true;
  if (ui.isHot(id("mon-export"))) ui.tooltip(L"Save the packets shown (current filters) as CSV");
  if (ui.button(id("mon-pause"), bPause, L.paused ? L"▶  RESUME" : L"❚❚  PAUSE", L.paused)) L.paused = !L.paused;
  if (ui.button(id("mon-clear"), bClear, L"CLEAR")) {
    L.clear();
    rowCache_.clear();
  }
  if (ui.button(id("mon-auto"), bAuto, L"AUTO-SCROLL", L.autoScroll)) L.autoScroll = !L.autoScroll;
  {
    std::wstring s = withThousands(L.filtered().size()) + L" shown  ·  " + withThousands(L.buffered()) + L" / " +
                     withThousands(monitor::Log::kCap) + L" buffered";
    if (L.paused) s += L"  ·  PAUSED, " + withThousands(L.skipped) + L" not captured";
    gfx.text(s, hb, Font::Small, L.paused ? th::warn : th::dim, HA::R);
    if (rec) {
      const MidiLog& log = inst.midiLog();
      const int secs = int(ui.time - recStart_);
      const bool blink = std::fmod(ui.time, 1.0) < 0.6;
      Rect rr{hb.x, hb.y, std::max(0.f, hb.w - gfx.textWidth(s, Font::Small) - 16), hb.h};
      gfx.fillCircle(rr.x + 5, rr.cy(), 4, blink ? th::bad : alpha(th::bad, 0.35f));
      rr.x += 14;
      rr.w -= 14;
      std::wstring t = fmtw(L"%02d:%02d  ·  ", secs / 60, secs % 60) + withThousands(log.count()) + L" logged";
      if (log.dropped()) t += L", " + withThousands(log.dropped()) + L" dropped";
      t += L"  ·  " + log.path().filename().wstring();
      gfx.text(t, rr, Font::Small, th::bad);
    }
  }

  // ---- category filter chips ----
  Rect chips = cutTop(body, 20, 6);
  {
    float x = chips.x;
    bool changed = false;
    for (int i = 0; i < kCatCount; ++i) {
      const std::wstring name = catName(i);
      const float w = gfx.textWidth(name, Font::Small) + 28.0f;
      if (x + w > chips.r() - 48) break;
      if (ui.chip(id("mon-chip", uint64_t(i) + 1), {x, chips.y, w, chips.h}, name, L.catOn[i], kCatColors[i])) {
        L.catOn[i] = !L.catOn[i];
        changed = true;
      }
      x += w + 5;
    }
    if (ui.button(id("mon-all"), {chips.r() - 44, chips.y, 44, chips.h}, L"ALL")) {
      for (bool& b : L.catOn) b = true;
      changed = true;
    }
    if (changed) {
      L.rebuildFilter();
      rowCache_.clear();
    }
  }

  // ---- columns ----
  Rect colHdr = cutTop(body, 18, 0);
  Rect list = body;
  const Rect sb = cutRight(list, 10, 3);
  struct Col {
    const wchar_t* name;
    float w;
    HA ha;
  };
  const float rawW = std::clamp(list.w * 0.19f, 118.0f, 250.0f);
  Col cols[8] = {{L"TIME s.ms.µs", 92, HA::L}, {L"Δ µs", 60, HA::R}, {L"SOURCE", 120, HA::L},
                 {L"TYPE", 118, HA::L},        {L"G", 14, HA::C},   {L"CH", 20, HA::C},
                 {L"DECODED", 0, HA::L},       {L"RAW WORDS", rawW, HA::L}};
  float fixed = 0;
  for (const Col& col : cols) fixed += col.w;
  cols[6].w = std::max(80.0f, list.w - fixed - 8 * 6.0f);
  float colX[8];
  {
    float x = list.x + 6;
    for (int i = 0; i < 8; ++i) {
      colX[i] = x;
      x += cols[i].w + 6;
    }
  }
  gfx.fill(colHdr, th::panelHi);
  for (int i = 0; i < 8; ++i) gfx.text(cols[i].name, {colX[i], colHdr.y, cols[i].w, colHdr.h}, Font::Tiny, th::dim, cols[i].ha);

  // ---- scrolling ----
  const float rowH = 16.0f;
  const auto& filtered = L.filtered();
  const size_t total = filtered.size();
  const int visible = std::max(1, int(list.h / rowH));
  const double maxTop = total > size_t(visible) ? double(total - size_t(visible)) : 0.0;
  bool userScrolled = false;
  const uint64_t bodyId = id("mon-body"), thumbId = id("mon-thumb"), trackId = id("mon-track");
  if (list.contains(ui.in.mx, ui.in.my) && !ui.mouseBlocked() && ui.in.wheel != 0) {
    L.topRow -= ui.in.wheel * 3.0;
    ui.in.wheel = 0;
    userScrolled = true;
  }
  ui.hit(bodyId, list);
  if (ui.pressedOn(bodyId)) dragTop0_ = float(L.topRow);
  if (ui.isActive(bodyId) && ui.in.down) {
    L.topRow = dragTop0_ - (ui.in.my - ui.dragStartY) / rowH;
    if (std::fabs(ui.in.my - ui.dragStartY) > 2) userScrolled = true;
    ui.cursor = IDC_SIZENS;
  }
  const float thumbH = total ? std::max(24.0f, sb.h * std::min(1.0f, float(visible) / float(total))) : sb.h;
  auto thumbY = [&] { return maxTop > 0 ? sb.y + (sb.h - thumbH) * float(L.topRow / maxTop) : sb.y; };
  {
    const Rect thumb{sb.x, thumbY(), sb.w, thumbH};
    ui.hit(trackId, sb);
    ui.hit(thumbId, thumb);  // registered last: wins over the track
    if (ui.pressedOn(thumbId)) {
      dragTop0_ = float(L.topRow);
    } else if (ui.pressedOn(trackId)) {
      L.topRow += (ui.in.my < thumb.y ? -1.0 : 1.0) * visible;
      userScrolled = true;
    }
    if (ui.isActive(thumbId) && ui.in.down && sb.h > thumbH) {
      L.topRow = dragTop0_ + (ui.in.my - ui.dragStartY) / (sb.h - thumbH) * maxTop;
      userScrolled = true;
    }
  }
  if (userScrolled) {
    L.topRow = std::clamp(L.topRow, 0.0, maxTop);
    L.autoScroll = L.topRow >= maxTop - 0.01;
  }
  if (L.autoScroll) L.topRow = maxTop;
  L.topRow = std::clamp(L.topRow, 0.0, maxTop);

  // ---- rows ----
  gfx.fill(list, th::inset);
  gfx.pushClip(list);
  const size_t top = size_t(L.topRow);
  for (int i = 0; i < visible + 1; ++i) {
    const size_t idx = top + size_t(i);
    if (idx >= total) break;
    const monitor::Entry& e = L.at(filtered[idx]);
    const float y = list.y + rowH * float(i);
    const Rect row{list.x, y, list.w, rowH};
    if (idx % 2) gfx.fill(row, rgb(0x10141A));
    if (row.contains(ui.in.mx, ui.in.my) && !ui.mouseBlocked()) gfx.fill(row, alpha(th::glass, 0.08f));
    const Color cc = kCatColors[e.cat < kCatCount ? e.cat : monitor::kCatUtility];
    gfx.fill({row.x, row.y + 2, 3, row.h - 4}, cc);
    RowText& t = rowText(e);
    for (int k = 0; k < 8; ++k) {
      const Color col = k == 3   ? cc
                        : k == 7 ? th::dim
                        : k == 1 ? th::faint
                        : k == 2 ? (e.p.source == kSourceUi ? th::copper : th::dim)
                                 : th::text;
      if (!t.lay[k] || t.layW[k] != cols[k].w) {
        t.lay[k] = gfx.makeLayout(t.cells[k], k == 2 || k == 3 ? Font::Small : Font::Mono, cols[k].w, rowH, cols[k].ha,
                                  VA::C);
        t.layW[k] = cols[k].w;
      }
      if (t.lay[k]) gfx.drawLayout(t.lay[k].Get(), colX[k], y, col);
    }
  }
  gfx.popClip();
  if (total == 0)
    gfx.text(L.paused ? L"Paused. Press RESUME to capture."
                      : (L.stored() ? L"No packets match the active filters" : L"Waiting for MIDI…"),
             list, Font::Normal, th::faint, HA::C);

  // scrollbar
  gfx.fillRound(sb, 4, th::inset);
  if (total > size_t(visible)) {
    const Rect thumb{sb.x + 1, thumbY(), sb.w - 2, thumbH};
    gfx.fillRound(thumb, 4, ui.isActive(thumbId) ? th::glass : th::borderHi);
  }
  if (!L.autoScroll && total > size_t(visible)) {
    const Rect tag{list.r() - 150, list.b() - 22, 140, 18};
    gfx.fillRound(tag, 9, alpha(th::warn, 0.15f));
    gfx.strokeRound(tag, 9, alpha(th::warn, 0.6f), 1.0f);
    gfx.text(L"scrolled ↑  " + withThousands(uint64_t(maxTop - L.topRow)) + L" newer", tag, Font::Tiny, th::warn,
             HA::C);
  }
}

// ------------------------------------------------------------------ LIVE STATE

void MonitorView::drawLive(Rect r) {
  ui.panelBox(r, L"LIVE STATE", th::glass);
  Rect body = r.inset(10, 6);
  const Rect hdr = cutTop(body, 20, 6);
  gfx.text(withThousands(uint64_t(m_.live.pps + 0.5)) + L" pkt/s   ·   " + withThousands(uint64_t(m_.live.wps + 0.5)) +
               L" words/s",
           hdr, Font::Label, th::glass, HA::R);
  const float W = body.w;
  Rect col1 = cutLeft(body, std::round(W * 0.23f), 12);
  Rect col2 = cutLeft(body, std::round(W * 0.40f), 12);
  Rect col3 = body;
  statsColumn(col1);

  ledRow(cutTop(col2, 24, 2), L"GROUPS", m_.live.grpFlash, th::glass, true);
  ledRow(cutTop(col2, 24, 6), L"CHANNELS", m_.live.chFlash, kNote, false);
  const Rect pbcp = cutBottom(col2, std::clamp(col2.h * 0.3f, 50.0f, 80.0f), 6);
  voiceTable(col2);
  channelMeters(pbcp);

  const Rect scope = cutBottom(col3, std::round(col3.h * 0.46f), 6);
  ccTable(col3);
  scopeAndPeaks(scope);
}

void MonitorView::statsColumn(Rect r) {
  const monitor::Live& L = m_.live;
  subHeader(gfx, r, L"STATISTICS");
  if (L.hasKeySignature) {
    const KeySignature& k = L.keySignature;
    const wchar_t* names[] = {L"?", L"A", L"B", L"C", L"D", L"E", L"F", L"G"};
    static constexpr int natural[] = {9, 11, 0, 2, 4, 5, 7};
    const int d = k.tonic && k.tonicPitchClass >= 0 ? (k.tonicPitchClass - natural[k.tonic - 1] + 12) % 12 : 0;
    const wchar_t* acc = d == 1 ? L"#" : (d == 11 ? L"b" : L"");
    const std::wstring sig = k.sharpsFlats == -8 ? std::wstring(L"unknown") : fmtw(L"%+d", k.sharpsFlats);
    statLine(gfx, r, 16, L"Key / sharps-flats", fmtw(L"%s%s / %s", names[k.tonic], acc, sig.c_str()), Color{}, kNote);
  }
  const float lh = std::clamp(r.h / 20.0f, 11.0f, 16.0f);
  statLine(gfx, r, lh, L"Total packets", withThousands(L.total));
  statLine(gfx, r, lh, L"Packets / s", withThousands(uint64_t(L.pps + 0.5)), Color{}, th::glass);
  statLine(gfx, r, lh, L"Words / s", withThousands(uint64_t(L.wps + 0.5)), Color{}, th::glass);
  statLine(gfx, r, lh, L"MIDI 2.0  (MT4)", withThousands(L.mt4));
  statLine(gfx, r, lh, L"MIDI 1.0  (MT2)", withThousands(L.mt2));
  statLine(gfx, r, lh, L"Other MT", withThousands(L.other));
  const uint64_t dropped = inst.engineEventsDropped();
  statLine(gfx, r, lh, L"Engine events / dropped",
           withThousands(inst.engineEventsSent()) + L" / " + withThousands(dropped), Color{},
           dropped ? th::bad : th::text);
  const uint64_t monDropped = inst.monitorTap().dropped();
  statLine(gfx, r, lh, L"Monitor dropped", withThousands(monDropped), Color{}, monDropped ? th::bad : th::faint);
  cutTop(r, 3);
  for (int i = 0; i < kCatCount; ++i)
    statLine(gfx, r, lh, catName(i), withThousands(L.cat[i]), kCatColors[i], L.cat[i] ? th::text : th::faint);
}

void MonitorView::ledRow(Rect r, std::wstring_view label, const double* flash, Color col, bool zeroBased) {
  const Rect lab = cutLeft(r, 62, 2);
  gfx.text(label, {lab.x, lab.y, lab.w, 14}, Font::Tiny, th::dim);
  const float cw = r.w / 16.0f;
  for (int i = 0; i < 16; ++i) {
    const float k = float(std::exp(-(ui.time - flash[i]) / 0.15));
    const float cx = r.x + cw * (float(i) + 0.5f);
    led(gfx, cx, r.y + 6, 4.5f, col, k);
    gfx.text(fmtw(L"%d", zeroBased ? i : i + 1), {cx - 10, r.y + 12, 20, 11}, Font::Tiny, k > 0.1f ? th::text : th::faint,
             HA::C);
  }
}

void MonitorView::voiceTable(Rect r) {
  Engine& eng = inst.engine();
  const Patch& patch = eng.patch();

  // The patch's envelopes and filters, in patch order: each lane shows the
  // first two envelopes and the first filter that run on it.
  std::vector<const PatchModule*> envs, filters;
  for (const PatchModule& m : patch.modules) {
    if (isCategory(m, "Envelopes")) envs.push_back(&m);
    else if (isCategory(m, "Filters")) filters.push_back(&m);
  }

  // Active lanes first (lane order), then idle ones.
  std::array<Engine::VoiceView, kMaxLanes> views;
  std::vector<int> order;
  for (int i = 0; i < kMaxLanes; ++i) {
    views[size_t(i)] = eng.voiceView(i);
    if (views[size_t(i)].active) order.push_back(i);
  }
  const int active = int(order.size());
  for (int i = 0; i < kMaxLanes; ++i)
    if (!views[size_t(i)].active) order.push_back(i);

  subHeader(gfx, r, L"VOICES", fmtw(L"%d / %d active", active, kMaxLanes));
  struct Col {
    const wchar_t* n;
    float w;
  } cols[] = {{L"#", 0.05f},    {L"NOTE", 0.11f}, {L"CH", 0.07f},    {L"VEL", 0.11f},
              {L"ENV1", 0.15f}, {L"ENV2", 0.15f}, {L"PRESS", 0.15f}, {L"CUTOFF", 0.21f}};
  float xs[8];
  float x = r.x;
  for (int i = 0; i < 8; ++i) {
    xs[i] = x;
    x += cols[i].w * r.w;
  }
  const float rh = 15.f;
  const Rect hr = cutTop(r, rh);
  for (int i = 0; i < 8; ++i) {
    const Rect c{xs[i], hr.y, cols[i].w * r.w - 4, rh};
    gfx.text(cols[i].n, c, Font::Tiny, th::faint, i == 7 ? HA::R : HA::L);
    // Name the modules behind the generic columns.
    const PatchModule* src = i == 4 ? (envs.size() > 0 ? envs[0] : nullptr)
                             : i == 5 ? (envs.size() > 1 ? envs[1] : nullptr)
                             : i == 7 ? (filters.empty() ? nullptr : filters[0])
                                      : nullptr;
    const uint64_t wid = id("mon-voice-col", uint64_t(i) + 1);
    if (ui.hit(wid, c)) {
      if (i == 4 || i == 5 || i == 7)
        ui.tooltip(src ? widen(src->id) + L" (first " + (i == 7 ? L"filter" : (i == 4 ? L"envelope" : L"second envelope")) +
                             L" on each lane)"
                       : std::wstring(L"No such module in this patch"));
    }
  }
  const int rows = std::max(0, int(r.h / rh));
  for (int k = 0; k < rows && k < kMaxLanes; ++k) {
    const int lane = order[size_t(k)];
    const Engine::VoiceView& vo = views[size_t(lane)];
    const Rect row = cutTop(r, rh);
    if (k % 2) gfx.fill(row, rgb(0x141922));
    const Color tc = vo.gate ? th::text : th::dim;
    gfx.text(fmtw(L"%d", lane + 1), {xs[0], row.y, cols[0].w * r.w, rh}, Font::MonoSmall, th::faint);
    if (!vo.active) {
      gfx.text(L"idle", {xs[1], row.y, 60, rh}, Font::MonoSmall, th::ghost);
      continue;
    }
    gfx.text(widen(midiNoteName(uint8_t(vo.note))), {xs[1], row.y, cols[1].w * r.w, rh}, Font::MonoBold,
             vo.gate ? kNote : th::dim);
    gfx.text(fmtw(L"%d", vo.channel + 1), {xs[2], row.y, cols[2].w * r.w, rh}, Font::MonoSmall, tc);
    gfx.text(fmtw(L"%.0f%%", double(vo.velocity) * 100.0), {xs[3], row.y, cols[3].w * r.w, rh}, Font::MonoSmall, tc);
    auto bar = [&](int col, float v, Color cc) {
      hBar(gfx, {xs[col], row.y + 4, cols[col].w * r.w - 8, rh - 8}, v, cc);
    };
    auto envOn = [&](size_t nth) -> float {
      size_t seen = 0;
      for (const PatchModule* m : envs) {
        if (!eng.laneOwnedBy(m->id, lane)) continue;
        if (seen++ == nth) return std::fabs(eng.laneOutput(m->id, 0, lane));
      }
      return -1.f;
    };
    const float e1 = envOn(0), e2 = envOn(1);
    if (e1 >= 0) bar(4, e1, th::glass);
    if (e2 >= 0) bar(5, e2, kEnv2);
    bar(6, vo.pressure, kPressure);
    float cutoff = std::numeric_limits<float>::quiet_NaN();
    for (const PatchModule* m : filters) {
      cutoff = eng.laneCutoff(m->id, lane);
      if (std::isfinite(cutoff)) break;
    }
    if (std::isfinite(cutoff))
      gfx.text(cutoff >= 1000 ? fmtw(L"%.2f kHz", double(cutoff) / 1000.0) : fmtw(L"%.0f Hz", double(cutoff)),
               {xs[7], row.y, cols[7].w * r.w, rh}, Font::MonoSmall, tc, HA::R);
    else
      gfx.text(L"–", {xs[7], row.y, cols[7].w * r.w, rh}, Font::MonoSmall, th::faint, HA::R);
  }
}

void MonitorView::channelMeters(Rect r) {
  const monitor::Live& L = m_.live;
  subHeader(gfx, r, L"PER CHANNEL  ·  PITCH BEND  /  CHANNEL PRESSURE");
  const Rect labels = cutBottom(r, 11);
  const float cw = r.w / 16.0f;
  for (int i = 0; i < 16; ++i) {
    const float x = r.x + cw * float(i);
    const float bw = (cw - 4) * 0.5f;
    vBarBipolar(gfx, {x + 1, r.y, bw, r.h}, L.pitchBend[i], kCatColors[monitor::kCatPB]);
    vBar(gfx, {x + 2 + bw, r.y, bw, r.h}, L.chanPressure[i], kPressure);
    gfx.text(fmtw(L"%d", i + 1), {x, labels.y, cw, labels.h}, Font::Tiny, th::faint, HA::C);
  }
}

void MonitorView::ccTable(Rect r) {
  const monitor::Live& L = m_.live;
  int seen = 0;
  for (const monitor::CcState& s : L.cc) seen += s.seen ? 1 : 0;
  subHeader(gfx, r, L"CONTROLLERS  ·  last 32-bit value", fmtw(L"%d seen", seen));
  const float rh = 15.0f;
  const int perCol = std::max(1, int(r.h / rh));
  const int nCols = r.w > 400 ? 2 : 1;
  const float colW = (r.w - float(nCols - 1) * 10.0f) / float(nCols);
  const Color ccColor = kCatColors[monitor::kCatCC];
  int shown = 0;
  for (int i = 0; i < 128 && shown < perCol * nCols; ++i) {
    const monitor::CcState& s = L.cc[i];
    if (!s.seen) continue;
    const int col = shown / perCol, row = shown % perCol;
    const Rect rr{r.x + float(col) * (colW + 10), r.y + rh * float(row), colW, rh};
    const float age = float(ui.time - s.time);
    if (age < 0.4f) gfx.fill(rr, alpha(ccColor, 0.18f * (1 - age / 0.4f)));
    const float pct = unit32(s.value);
    float x = rr.x;
    gfx.text(fmtw(L"CC%d", i), {x, rr.y, 40, rh}, Font::MonoBold, ccColor);
    x += 42;
    gfx.text(fmtw(L"0x%08X", s.value), {x, rr.y, 80, rh}, Font::Mono, th::text);
    x += 80;
    gfx.text(fmtw(L"%6.2f%%", double(pct) * 100.0), {x, rr.y, 58, rh}, Font::Mono, th::dim, HA::R);
    x += 64;
    const float bw = rr.r() - x - 44;
    if (bw > 10) hBar(gfx, {x, rr.y + 5, bw, rh - 10}, pct, alpha(ccColor, 0.85f));
    gfx.text(fmtw(L"%s ch%u", s.m1 ? L"M1" : L"M2", unsigned(s.ch) + 1u), {rr.r() - 42, rr.y, 42, rh}, Font::Tiny,
             th::faint, HA::R);
    ++shown;
  }
  if (seen == 0) gfx.text(L"no CC received yet", r, Font::Small, th::faint, HA::C);
  if (seen > shown) gfx.text(fmtw(L"+%d more", seen - shown), {r.x, r.b() - 12, r.w, 12}, Font::Tiny, th::faint, HA::R);
}

void MonitorView::scopeAndPeaks(Rect r) {
  subHeader(gfx, r, L"OUTPUT  ·  SCOPE (rising-edge trigger)  +  PEAK");
  const Rect meters = cutRight(r, 58, 6);
  gfx.fillRound(r, 4, th::inset);
  gfx.strokeRound(r, 4, th::border, 1.0f);
  for (int i = 1; i < 8; ++i) {
    const float x = r.x + r.w * float(i) / 8.0f;
    gfx.line(x, r.y + 2, x, r.b() - 2, th::panelHi, 1.0f);
  }
  gfx.line(r.x + 2, r.cy(), r.r() - 2, r.cy(), th::border, 1.0f);

  constexpr int kWin = int(std::tuple_size<decltype(scope_)>::value);
  constexpr int kLook = int(std::tuple_size<decltype(scopeBuf_)>::value);
  inst.engine().copyScope(scopeBuf_.data(), scopeBuf_.size());
  int trig = kLook - kWin - 1;
  for (int i = kLook - kWin - 2; i > 0; --i) {
    if (scopeBuf_[size_t(i)] <= 0.0f && scopeBuf_[size_t(i) + 1] > 0.0f) {
      trig = i;
      break;
    }
  }
  for (int i = 0; i < kWin; ++i) scope_[size_t(i)] = scopeBuf_[size_t(trig + i)];
  {
    constexpr int kStep = 2, kPts = kWin / kStep;
    D2D1_POINT_2F pts[kPts];
    float peak = 0;
    for (float v : scope_) peak = std::max(peak, std::fabs(v));
    // Auto gain so quiet signals stay readable; the factor is printed.
    const float gain = peak > 1e-4f ? std::clamp(0.9f / peak, 0.25f, 16.0f) : 1.0f;
    for (int i = 0; i < kPts; ++i) {
      pts[i] = {r.x + 2 + (r.w - 4) * float(i) / float(kPts - 1),
                r.cy() - std::clamp(scope_[size_t(i * kStep)] * gain, -1.0f, 1.0f) * (r.h * 0.5f - 4)};
    }
    gfx.polyline(pts, size_t(kPts), th::glass, 1.4f);
    gfx.text(fmtw(L"auto gain ×%.1f   pk %.2f", double(gain), double(peak)), {r.x + 6, r.y + 2, r.w - 12, 12},
             Font::Tiny, th::faint, HA::R);
  }

  // Peak meters (dB, -48..0) with hold.
  const float bw = 14;
  const Rect lm{meters.x + 4, meters.y, bw, meters.h - 26};
  const Rect rm{lm.r() + 6, meters.y, bw, meters.h - 26};
  auto meter = [&](const Rect& mr, float v, float hold, const wchar_t* name) {
    gfx.fill(mr, th::inset);
    const float h = mr.h * toDbNorm(v);
    const Color col = v > 0.89f ? th::bad : (v > 0.5f ? th::warn : kNote);
    gfx.fillGradientV({mr.x, mr.b() - h, mr.w, h}, col, alpha(kNote, 0.6f));
    const float hy = mr.b() - mr.h * toDbNorm(hold);
    gfx.fill({mr.x, hy - 1, mr.w, 2}, hold > 0.89f ? th::bad : th::text);
    gfx.text(name, {mr.x - 2, mr.b() + 1, mr.w + 4, 11}, Font::Tiny, th::dim, HA::C);
  };
  meter(lm, peakL_, holdL_, L"L");
  meter(rm, peakR_, holdR_, L"R");
  for (int db = 0; db >= -48; db -= 12) {
    const float y = lm.b() - lm.h * clamp01((float(db) + 48.0f) / 48.0f);
    gfx.line(rm.r() + 2, y, rm.r() + 5, y, th::faint, 1.0f);
  }
  const float maxPk = std::max(holdL_, holdR_);
  gfx.text(maxPk > 1e-5f ? fmtw(L"%.1f dB", 20.0 * std::log10(double(maxPk))) : std::wstring(L"-inf"),
           {meters.x - 4, meters.b() - 12, meters.w + 8, 12}, Font::MonoSmall, maxPk > 0.89f ? th::bad : th::dim, HA::C);
}

}  // namespace alembic::win
