// The Sequencer page. See sequencer_view.h.

#include "win/sequencer_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/arpeggiator.h"
#include "core/module.h"
#include "core/patch.h"
#include "host/instrument.h"
#include "win/win_common.h"

namespace alembic::win {

using namespace ui;

namespace {

constexpr int kPageSteps = 32;  // cells on show; the lanes hold 64

// One hue per lane. The four modulation lanes share a family, so they read as a group.
constexpr Color kLaneColors[seq::kLanes] = {
    rgb(0xFF8A5C),  // Gate
    rgb(0xF2D06B),  // Note
    rgb(0xB5E853),  // Velocity
    rgb(0x4FD1C5),  // Octave
    rgb(0x5AB8F0),  // Filter
    rgb(0x9D8CFF),  // Mod A
    rgb(0xD07CFF),  // Mod B
    rgb(0xFF6FAE),  // Mod C
    rgb(0xFF9AA2),  // Mod D
};

constexpr float kTopBarH = 76.f;
constexpr float kPanelGap = 10.f;
constexpr float kArpH = 276.f;

std::wstring fmtw(const wchar_t* f, double v) {
  wchar_t b[64];
  std::swprintf(b, 64, f, v);
  return b;
}

std::wstring signedInt(int v) { return v > 0 ? L"+" + std::to_wstring(v) : std::to_wstring(v); }

bool isBipolar(int lane) { return lane == int(seq::Lane::Octave) || lane == int(seq::Lane::Filter); }

// Greedy word wrap for the short notes.
std::vector<std::wstring> wrap(Gfx& gfx, const std::wstring& s, Font f, float width) {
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

// Draws wrapped lines at the top of `area` and returns their height.
float noteLines(Gfx& gfx, Rect area, const std::wstring& text, Color color, float lineH = 14.f) {
  float h = 0;
  for (const auto& line : wrap(gfx, text, Font::Tiny, area.w)) {
    gfx.text(line, Rect{area.x, area.y + h, area.w, lineH}, Font::Tiny, color);
    h += lineH;
  }
  return h;
}

void scrollArea(Ui& ui, Rect r, float contentH, float& scroll) {
  const float maxScroll = std::max(0.f, contentH - r.h);
  if (maxScroll > 0.f && r.contains(ui.in.mx, ui.in.my) && !ui.in.ctrl && !ui.mouseBlocked() && ui.in.wheel != 0) {
    scroll -= ui.in.wheel * 60.f;
    ui.in.wheel = 0;
  }
  scroll = std::clamp(scroll, 0.f, maxScroll);
  if (maxScroll > 0.f) {
    const float thumbH = std::min(r.h, std::max(26.f, r.h * r.h / contentH));
    const float y = r.y + (r.h - thumbH) * scroll / maxScroll;
    ui.g().fillRound(Rect{r.r() - 5, y, 3, thumbH}, 1.5f, th::borderHi);
  }
}

void triangle(Gfx& g, float cx, float cy, float size, bool left, Color c) {
  const float dx = left ? -size : size;
  const D2D1_POINT_2F p[3] = {{cx + dx, cy}, {cx - dx * 0.4f, cy - size}, {cx - dx * 0.4f, cy + size}};
  g.fillPolygon(p, 3, c);
}

}  // namespace

SequencerView::SequencerView(Ui& u, Instrument& i, Hooks hooks) : ui(u), gfx(u.g()), inst(i), hooks_(std::move(hooks)) {}

Engine& SequencerView::engine() { return inst.engine(); }
const Patch& SequencerView::patch() const { return inst.engine().patch(); }

// ------------------------------------------------------------------ the part

void SequencerView::loadPart() {
  const auto& all = patch().sequencers;
  const auto it = all.find(part_);
  has_ = it != all.end();
  s_ = has_ ? it->second : seq::neutral();
  dirty_ = false;
  partIndex_ = engine().partIndexOf(part_);
}

std::wstring SequencerView::partLabel(const std::string& part, bool withMode) const {
  const Patch& p = patch();
  std::wstring label = widen(part);
  const auto layout = p.partLayout();
  for (size_t i = 0; i < layout.size() && layout[i].noteIn; ++i) {
    const auto& e = layout[i];
    if (e.noteIn->id != part) continue;
    label = L"Part " + std::to_wstring(i + 1) + L" · " + widen(part);
    if (e.group) label += L" · Group " + std::to_wstring(e.group);
    label += e.channel ? L" · MIDI Ch " + std::to_wstring(e.channel) : L" · All MIDI channels";
    break;
  }
  if (withMode) {
    const auto it = p.sequencers.find(part);
    if (it != p.sequencers.end() && it->second.mode != seq::Mode::Off)
      label += std::wstring(L"   [") + widen(seq::modeName(it->second.mode)) + L"]";
  }
  return label;
}

void SequencerView::setMode(seq::Mode mode) {
  if (has_ && s_.mode == mode) return;
  if (!has_) {
    if (mode == seq::Mode::Off) return;
    s_ = seq::starter();  // a short phrase, so the part makes sound at once
    has_ = true;
  }
  s_.mode = mode;
  touch();
}

// ------------------------------------------------------------------ page

void SequencerView::draw(Rect r) {
  const uint64_t revision = inst.patchLoadRevision();
  if (revision != revision_) {  // a new patch: back to its first part
    revision_ = revision;
    part_.clear();
    gridScroll_ = sideScroll_ = 0;
    dragLane_ = -1;
  }
  r = r.inset(14, 10);

  const std::vector<std::string> parts = patch().noteIns();
  if (parts.empty()) {
    ui.panelBox(Rect{r.x, r.y, r.w, 64}, L"SEQUENCER", th::copper);
    gfx.text(L"This patch has no Note In, so there is no part to sequence. Add one on the Patch page.",
             Rect{r.x + 14, r.y + 30, r.w - 28, 28}, Font::Normal, th::dim);
    return;
  }
  if (std::find(parts.begin(), parts.end(), part_) == parts.end()) part_ = parts.front();
  loadPart();
  readout_.clear();

  drawTop(cutTop(r, kTopBarH, kPanelGap), parts);
  const float sideW = std::clamp(r.w * 0.25f, 292.f, 380.f);
  const Rect side = cutRight(r, sideW, 12);
  drawGrid(r);
  drawSide(side);

  if (dirty_) engine().setSequencer(part_, s_);
}

// ------------------------------------------------------------------ top bar

void SequencerView::drawTop(Rect r, const std::vector<std::string>& parts) {
  ui.panelBox(r);
  Rect in = r.inset(12, 8);
  Rect row1 = cutTop(in, 28, 6);
  Rect row2 = cutTop(in, 28);
  Engine& e = engine();

  // ---- row 1: part, mode, transport
  gfx.text(L"PART", cutLeft(row1, 38, 4), Font::Header, th::faint);
  {
    std::vector<std::wstring> items;
    int at = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
      items.push_back(partLabel(parts[i], true));
      if (parts[i] == part_) at = int(i);
    }
    const int pick = ui.dropdown(id("seq-part"), cutLeft(row1, 250, 18), partLabel(part_), items, at);
    if (pick >= 0 && size_t(pick) < parts.size() && parts[size_t(pick)] != part_) {
      part_ = parts[size_t(pick)];
      dragLane_ = -1;
      loadPart();  // the rest of this frame draws the new part
    }
    if (ui.isHot(id("seq-part"))) ui.tooltip(L"The part (Note In) whose sequencer you are editing");
  }
  {
    struct ModeChip {
      seq::Mode mode;
      float w;
      Color color;
      const wchar_t* tip;
    };
    const ModeChip chips[] = {
        {seq::Mode::Off, 62.f, th::dim, L"No sequencer: the part plays only what you play"},
        {seq::Mode::Sequencer, 104.f, th::copper, L"Step sequencer: the lanes below play the notes"},
        {seq::Mode::Arpeggiator, 116.f, th::glass, L"Arpeggiator: the keys you hold become a pattern"},
    };
    for (const auto& c : chips) {
      const uint64_t wid = id("seq-mode", uint64_t(c.mode) + 1);
      if (ui.chip(wid, cutLeft(row1, c.w, 6), widen(seq::modeName(c.mode)), s_.mode == c.mode, c.color))
        setMode(c.mode);
      if (ui.isHot(wid)) ui.tooltip(c.tip);
    }
  }
  {
    const bool running = e.running();
    const Rect beat = cutRight(row1, 84, 8);
    const Rect tempo = cutRight(row1, 88, 8);
    const Rect button = cutRight(row1, 72, 10);
    if (ui.button(id("seq-transport"), button, running ? L"Stop" : L"Play", !running))
      e.command(Command{running ? CommandType::TransportStop : CommandType::TransportPlay, 0, 0});
    if (ui.isHot(id("seq-transport"))) ui.tooltip(L"Start or stop the clock the sequencer follows");
    gfx.text(fmtw(L"%.1f BPM", double(e.tempo())) + (e.externalClock() ? L" ext" : L""), tempo, Font::MonoSmall,
             th::text, HA::R);
    gfx.text(fmtw(L"beat %.2f", e.beatPosition()), beat, Font::MonoSmall, th::dim, HA::R);
    if (s_.mode != seq::Mode::Off && !running)
      gfx.text(L"Stopped: press Play to start the clock", row1, Font::Small, th::warn, HA::R);
  }

  // ---- row 2: timing and what the keys do
  const bool sequencer = s_.mode == seq::Mode::Sequencer;
  {
    gfx.text(L"Rate", cutLeft(row2, 30, 4), Font::Small, th::dim);
    std::vector<std::wstring> items;
    for (int i = 0; i < seq::kRateCount; ++i) items.push_back(widen(seq::rateName(seq::Rate(i))));
    const int pick = ui.dropdown(id("seq-rate"), cutLeft(row2, 70, 14), widen(seq::rateName(s_.rate)), items, int(s_.rate));
    if (pick >= 0) {
      s_.rate = seq::Rate(pick);
      touch();
    }
    if (ui.isHot(id("seq-rate"))) ui.tooltip(L"Grid step length: 1/16 is four steps per beat");
  }
  {
    float n = s_.swing / 0.75f;
    if (ui.slider(id("seq-swing"), cutLeft(row2, 150, 10), n, 0.f, L"Swing", fmtw(L"%.0f%%", double(s_.swing) * 100.0))) {
      s_.swing = n * 0.75f;
      touch();
    }
    if (ui.isHot(id("seq-swing"))) ui.tooltip(L"Delays every second step by up to 75% of a step");
    float g = (s_.gate - 0.05f) / 0.95f;
    if (ui.slider(id("seq-gate"), cutLeft(row2, 150, 16), g, 0.4737f, L"Gate", fmtw(L"%.0f%%", double(s_.gate) * 100.0))) {
      s_.gate = 0.05f + g * 0.95f;
      touch();
    }
    if (ui.isHot(id("seq-gate"))) ui.tooltip(L"How long each note is held, as a share of one step");
  }
  if (sequencer) {
    gfx.text(L"Keys", cutLeft(row2, 32, 4), Font::Small, th::dim);
    const std::vector<std::wstring> items = {
        L"Play  —  keys play voices; the sequence runs alongside",
        L"Transpose  —  the newest held key becomes the root",
        L"Trigger  —  the sequence plays only while a key is held"};
    const int pick = ui.dropdown(id("seq-keys"), cutLeft(row2, 116, 16), widen(seq::keysName(s_.keys)), items, int(s_.keys));
    if (pick >= 0) {
      s_.keys = seq::Keys(pick);
      touch();
    }
    if (ui.isHot(id("seq-keys"))) {
      static const wchar_t* const tips[] = {L"Play: keys play voices; the sequence runs on its own",
                                            L"Transpose: the newest held key becomes the root",
                                            L"Trigger: runs only while a key is held, rooted on it"};
      ui.tooltip(tips[std::clamp(int(s_.keys), 0, 2)]);
    }
  } else {
    gfx.text(s_.mode == seq::Mode::Arpeggiator ? L"The arpeggiator takes the keys you hold"
                                               : L"Keys play the part as usual",
             cutLeft(row2, 270, 16), Font::Small, th::faint);
  }
  {
    int oct = s_.octave;
    if (stepper(id("seq-octave"), cutLeft(row2, 112, 10), L"Octave", oct, 0, 8, 3)) {
      s_.octave = oct;
      touch();
    }
    if (ui.isHot(id("seq-octave"))) ui.tooltip(L"Octave that Note degree 0 plays in (right-click: 3)");
    int tr = s_.transpose;
    if (stepper(id("seq-transpose"), cutLeft(row2, 132, 0), L"Transpose", tr, -24, 24, 0, true, true)) {
      s_.transpose = tr;
      touch();
    }
    if (ui.isHot(id("seq-transpose"))) ui.tooltip(L"Shifts everything by tuning steps (right-click: 0)");
  }
}

// ------------------------------------------------------------------ a stepper

bool SequencerView::stepper(uint64_t wid, Rect r, std::wstring_view label, int& value, int lo, int hi, int def,
                            bool enabled, bool signedValue) {
  constexpr float kArrow = 11.f;
  const bool hov = enabled && ui.hit(wid, r);
  bool changed = false;
  auto set = [&](int v) {
    v = std::clamp(v, lo, std::max(lo, hi));
    if (v != value) {
      value = v;
      changed = true;
    }
  };
  if (enabled) {
    if (ui.pressedOn(wid)) {
      stepperId_ = wid;
      stepperMoved_ = false;
      stepperStart_ = float(value);
    }
    if (ui.isActive(wid) && stepperId_ == wid) {
      const float dx = ui.in.mx - ui.dragStartX;
      if (ui.in.down) {
        if (std::fabs(dx) > 4.f) stepperMoved_ = true;
        if (stepperMoved_) set(int(std::lround(stepperStart_ + dx / 9.f)));
        ui.cursor = IDC_SIZEWE;
      } else if (ui.in.released && !stepperMoved_) {
        if (ui.dragStartX < r.x + kArrow) set(value - 1);
        else if (ui.dragStartX > r.r() - kArrow) set(value + 1);
      }
    }
    if (hov && ui.rightClickedOn(wid)) set(def);
    if (hov && ui.in.wheel != 0 && !ui.in.ctrl) {
      set(value + (ui.in.wheel > 0 ? 1 : -1));
      ui.in.wheel = 0;
    }
    if (hov && !ui.isActive(wid)) ui.cursor = IDC_HAND;
  }
  const bool act = enabled && ui.isActive(wid);
  gfx.fillRound(r, 3, act || hov ? th::panelHi : th::inset);
  gfx.strokeRound(r, 3, act || hov ? th::borderHi : th::border);
  const Color arrow = !enabled ? th::ghost : (hov ? th::text : th::faint);
  triangle(gfx, r.x + 6.f, r.cy(), 3.f, true, arrow);
  triangle(gfx, r.r() - 6.f, r.cy(), 3.f, false, arrow);
  const Rect t{r.x + kArrow, r.y, r.w - 2 * kArrow, r.h};
  const std::wstring text = signedValue ? signedInt(value) : std::to_wstring(value);
  gfx.text(label, t, Font::Tiny, enabled ? th::dim : th::faint);
  gfx.text(text, t, Font::MonoSmall, enabled ? th::text : th::faint, HA::R);
  return changed;
}

// ------------------------------------------------------------------ the lane grid

void SequencerView::layoutCells(Rect strip) {
  constexpr float gap = 2.f, group = 3.f;
  cellW_ = std::max(4.f, (strip.w - 31 * gap - 7 * group) / float(kPageSteps));
  for (int i = 0; i < kPageSteps; ++i) cellX_[size_t(i)] = strip.x + float(i) * (cellW_ + gap) + float(i / 4) * group;
}

int SequencerView::cellAt(float x) const {
  int best = 0;
  float bestDist = 1e9f;
  for (int i = 0; i < kPageSteps; ++i) {
    const float d = std::fabs(x - (cellX_[size_t(i)] + cellW_ * 0.5f));
    if (d < bestDist) {
      bestDist = d;
      best = i;
    }
  }
  return best;
}

void SequencerView::drawGrid(Rect r) {
  ui.panelBox(r, L"STEP LANES", th::copper);
  const bool arp = s_.mode == seq::Mode::Arpeggiator;

  // Title row: which 32 steps show, and what the pointer is on.
  Rect head{r.x + 12, r.y + 5, r.w - 24, 24};
  cutLeft(head, 98);
  gfx.text(L"Steps", cutLeft(head, 36, 4), Font::Small, th::dim);
  const int pg = ui.segmented(id("seq-page"), cutLeft(head, 132, 14), {L"1–32", L"33–64"}, page_);
  if (pg >= 0) page_ = pg;
  const Rect status = head;

  Rect body = r.inset(10, 0);
  body.y = r.y + 34;
  body.h = r.b() - body.y - 8;
  Rect footer = cutBottom(body, 14, 4);
  gfx.text(L"Click or drag to draw  ·  right-click resets a step  ·  shift-click sets the loop end  ·  "
           L"ctrl-click sets the loop start",
           footer, Font::Tiny, th::faint);

  const float headerW = std::clamp(body.w * 0.21f, 196.f, 236.f);
  Rect ruler = cutTop(body, 14, 3);
  Rect list = body;
  const Rect strip0{list.x + headerW + 8.f, list.y, list.w - headerW - 8.f, list.h};
  layoutCells(strip0);

  // Step numbers over the first lane.
  {
    const int base = page_ * kPageSteps;
    const bool every = cellW_ >= 17.f;
    for (int i = 0; i < kPageSteps; ++i) {
      if (!every && i % 4 != 0) continue;
      const bool beat = i % 4 == 0;
      gfx.text(std::to_wstring(base + i + 1), Rect{cellX_[size_t(i)] - 4.f, ruler.y, cellW_ + 8.f, ruler.h}, Font::Tiny,
               beat ? th::dim : th::faint, HA::C);
    }
  }

  // The lanes, scrolled when the window is too short for all nine.
  constexpr float gap = 3.f;
  const float rowH = std::clamp((list.h - 8 * gap) / float(seq::kLanes), 40.f, 92.f);
  const float contentH = float(seq::kLanes) * rowH + 8 * gap;
  gfx.pushClip(list);
  ui.setHitClip(list);
  float y = list.y - gridScroll_;
  for (int lane = 0; lane < seq::kLanes; ++lane, y += rowH + gap) {
    const Rect row{list.x, y, list.w, rowH};
    if (row.b() < list.y || row.y > list.b()) continue;
    const bool enabled = !(arp && lane <= int(seq::Lane::Note));
    const Color col = kLaneColors[lane];
    const int cursor = partIndex_ >= 0 && s_.mode != seq::Mode::Off ? engine().seqCursor(partIndex_, lane) : -1;
    gfx.fillRound(row, 4, alpha(th::panelHi, 0.6f));
    gfx.fillRound(Rect{row.x, row.y, 3, row.h}, 1.5f, alpha(col, enabled ? 0.95f : 0.35f));
    drawLaneHeader(lane, Rect{row.x + 9, row.y, headerW - 1, row.h}, enabled, cursor);
    drawLaneCells(lane, Rect{strip0.x, row.y + 3, strip0.w, row.h - 6}, enabled, cursor);
  }
  ui.clearHitClip();
  gfx.popClip();
  scrollArea(ui, list, contentH, gridScroll_);

  // Status text, now that the cells have said what they are on.
  if (!readout_.empty())
    gfx.text(readout_, status, Font::Small, th::text, HA::R);
  else if (s_.mode == seq::Mode::Off)
    gfx.text(L"Off — choose Sequencer or Arpeggiator above", status, Font::Small, th::warn, HA::R);
  else if (arp)
    gfx.text(L"Arpeggiator: Velocity, Octave, Filter and the Mod lanes shape each arp note", status, Font::Small,
             th::faint, HA::R);
}

void SequencerView::drawLaneHeader(int lane, Rect r, bool enabled, int cursor) {
  const seq::LaneSpec& spec = seq::laneSpec(lane);
  seq::LaneData& ld = s_.lanes[size_t(lane)];
  const Color col = kLaneColors[lane];
  const uint64_t salt = uint64_t(lane) + 1;
  Rect hd = r.inset(0, 3);
  const float lh = std::clamp((hd.h - 2.f) * 0.5f, 16.f, 22.f);
  Rect l1 = cutTop(hd, lh, 2);
  Rect l2 = cutTop(hd, lh);

  // Name, the step it is on, and the lane's Clear / Random.
  const Rect random = cutRight(l1, 52, 4);
  const Rect clear = cutRight(l1, 42, 4);
  const std::wstring name = widen(spec.name);
  gfx.text(name, l1, Font::Bold, enabled ? th::text : th::faint);
  if (cursor >= 0 && enabled) {
    const float nw = gfx.textWidth(name, Font::Bold) + 8.f;
    gfx.text(std::to_wstring(cursor + 1), Rect{l1.x + nw, l1.y, std::max(0.f, l1.w - nw), l1.h}, Font::MonoSmall,
             alpha(col, 0.95f));
  }
  if (ui.button(id("seq-clear", salt), clear, L"Clear", false, enabled)) {
    seq::clearLane(s_, seq::Lane(lane));
    touch();
  }
  if (ui.isHot(id("seq-clear", salt))) ui.tooltip(L"Reset every step of this lane");
  if (ui.button(id("seq-random", salt), random, L"Random", false, enabled)) {
    seed_ = seed_ * 1664525u + 1013904223u + uint32_t(ui.time * 1000.0);
    seq::randomizeLane(s_, seq::Lane(lane), 0.6f, seed_);
    touch();
  }
  if (ui.isHot(id("seq-random", salt))) ui.tooltip(L"Move the steps of the loop toward random values");

  // Loop length (its end), start and clock divide.
  const float w = (l2.w - 8.f) / 3.f;
  int length = ld.length;
  const Rect a = cutLeft(l2, w, 4), b = cutLeft(l2, w, 4);
  if (stepper(id("seq-len", salt), a, L"Len", length, 1, seq::kMaxSteps, seq::kDefaultSteps, enabled)) {
    ld.length = uint8_t(length);
    ld.start = uint8_t(std::min<int>(ld.start, length - 1));
    touch();
  }
  if (ui.isHot(id("seq-len", salt))) ui.tooltip(L"Loop length in steps (right-click: 16)");
  int start = ld.start;
  if (stepper(id("seq-start", salt), b, L"Start", start, 0, ld.length - 1, 0, enabled)) {
    ld.start = uint8_t(start);
    touch();
  }
  if (ui.isHot(id("seq-start", salt))) ui.tooltip(L"Loop start: where the loop comes back to (right-click: 0)");
  int divide = ld.divide;
  if (stepper(id("seq-div", salt), l2, L"Div", divide, 1, seq::kMaxDivide, 1, enabled)) {
    ld.divide = uint8_t(divide);
    touch();
  }
  if (ui.isHot(id("seq-div", salt))) ui.tooltip(L"Clock divide: moves every N grid steps (right-click: 1)");
}

void SequencerView::drawLaneCells(int lane, Rect strip, bool enabled, int cursor) {
  const seq::LaneSpec& spec = seq::laneSpec(lane);
  seq::LaneData& ld = s_.lanes[size_t(lane)];
  const Color col = kLaneColors[lane];
  const int base = page_ * kPageSteps;
  const uint64_t wid = id("seq-cells", uint64_t(lane) + 1);
  const float span = spec.max - spec.min;
  const bool gate = spec.kind == seq::LaneKind::Toggle;
  const bool note = lane == int(seq::Lane::Note);
  const bool bipolar = isBipolar(lane);
  const float labelH = note ? 11.f : 0.f;
  // Where the value bar of a cell lives.
  auto barOf = [&](const Rect& c) { return Rect{c.x, c.y + 1.5f, c.w, c.h - 3.f - labelH}; };
  const Rect bar0 = barOf(strip);
  auto valueAt = [&](float y) {
    const float f = std::clamp((bar0.b() - y) / std::max(1.f, bar0.h), 0.f, 1.f);
    float v = spec.min + f * span;
    if (spec.kind == seq::LaneKind::Stepped) v = std::round(v);
    else if (lane == int(seq::Lane::Filter) && std::fabs(v - 0.5f) < 0.025f) v = 0.5f;  // snap to "none"
    return v;
  };

  // ---- editing
  int hover = -1;
  if (enabled) {
    const bool hot = ui.hit(wid, strip);
    if (hot || ui.isActive(wid)) hover = cellAt(ui.in.mx);
    if (hot) ui.cursor = IDC_CROSS;
    if (hot && ui.rightClickedOn(wid)) {
      ld.v[size_t(base + hover)] = spec.def;
      touch();
    }
    if (ui.pressedOn(wid)) {
      const int step = base + cellAt(ui.in.mx);
      dragLane_ = -1;
      dragLast_ = -1;
      if (ui.in.shift) {
        ld.length = uint8_t(step + 1);
        ld.start = uint8_t(std::min<int>(ld.start, step));
        touch();
      } else if (ui.in.ctrl) {
        ld.start = uint8_t(std::min<int>(step, ld.length - 1));
        touch();
      } else {
        dragLane_ = lane;
        if (gate) dragPaint_ = ld.v[size_t(step)] > 0.5f ? 0.f : 1.f;  // paint the opposite of the first cell
      }
    }
    if (ui.isActive(wid) && ui.in.down && dragLane_ == lane) {
      const int idx = cellAt(ui.in.mx);
      const float v = gate ? dragPaint_ : valueAt(ui.in.my);
      const int from = dragLast_ < 0 ? idx : dragLast_;
      const float fromV = dragLast_ < 0 ? v : dragLastValue_;
      const int dir = idx >= from ? 1 : -1, n = std::abs(idx - from);
      for (int k = 0; k <= n; ++k) {  // every cell the pointer crossed since the last frame
        float cell = n == 0 ? v : fromV + (v - fromV) * float(k) / float(n);
        if (spec.kind == seq::LaneKind::Stepped) cell = std::round(cell);
        float& slot = ld.v[size_t(base + from + dir * k)];
        if (slot != cell) {
          slot = cell;
          touch();
        }
      }
      dragLast_ = idx;
      dragLastValue_ = v;
      hover = idx;
    }
    if (!ui.isActive(wid) && dragLane_ == lane) dragLane_ = dragLast_ = -1;
  }

  // ---- drawing
  const float live = (enabled ? 1.f : 0.38f) * (s_.mode == seq::Mode::Off ? 0.6f : 1.f);
  if (bipolar) {
    const float mid = bar0.y + bar0.h * 0.5f;
    if (lane == int(seq::Lane::Octave)) {
      gfx.line(strip.x, bar0.y + bar0.h * 0.25f, strip.r(), bar0.y + bar0.h * 0.25f, alpha(th::ghost, 0.6f));
      gfx.line(strip.x, bar0.y + bar0.h * 0.75f, strip.r(), bar0.y + bar0.h * 0.75f, alpha(th::ghost, 0.6f));
    }
    gfx.line(strip.x, mid, strip.r(), mid, alpha(th::borderHi, 0.8f * live));
  }
  for (int i = 0; i < kPageSteps; ++i) {
    const int step = base + i;
    const bool inLoop = step >= ld.start && step < ld.length;
    const float v = ld.v[size_t(step)];
    const Rect c{cellX_[size_t(i)], strip.y, cellW_, strip.h};
    const bool playing = cursor == step;
    const float k = live * (inLoop ? 1.f : 0.26f);
    const Color well = inLoop ? ((i / 4) % 2 ? mix(th::inset, th::grid, 0.9f) : th::inset) : alpha(th::inset, 0.5f);
    gfx.fillRound(c, 2, well);
    const Color bc = playing ? mix(col, th::text, 0.5f) : col;
    if (gate) {
      if (v > 0.5f) gfx.fillRound(c.inset(1.f), 2, alpha(bc, 0.95f * k));
    } else {
      const Rect bar = barOf(c);
      const float f = (v - spec.min) / span;
      const float yv = bar.y + bar.h * (1.f - f);
      const float y0 = bipolar ? bar.y + bar.h * 0.5f : bar.b();
      const float top = std::min(yv, y0), h = std::fabs(yv - y0);
      if (h >= 0.75f) gfx.fill(Rect{bar.x + 1.f, top, bar.w - 2.f, h}, alpha(bc, 0.8f * k));
      if (bipolar || f > 0.001f)
        gfx.fill(Rect{bar.x + 1.f, yv - 1.f, bar.w - 2.f, 2.f}, alpha(mix(col, th::text, playing ? 0.8f : 0.4f), k));
      if (note)
        gfx.text(std::to_wstring(int(std::lround(v))), Rect{c.x, c.b() - labelH - 1.f, c.w, labelH}, Font::Tiny,
                 alpha(v > 0.f ? th::text : th::faint, k), HA::C);
    }
    if (playing) {
      gfx.fillRound(c, 2, alpha(th::text, 0.13f * (enabled ? 1.f : 0.4f)));
      gfx.strokeRound(c.inset(-0.5f), 2.5f, alpha(th::text, 0.95f * live), 1.5f);
      gfx.fill(Rect{c.x, c.y - 2.f, c.w, 2.f}, alpha(th::text, live));
    } else if (i == hover) {
      gfx.strokeRound(c, 2, alpha(th::text, 0.55f), 1.f);
    }
  }
  // The loop: a bracket before its first step and after its last.
  const float bk = live;
  if (ld.start >= base && ld.start < base + kPageSteps)
    gfx.fill(Rect{cellX_[size_t(ld.start - base)] - 2.5f, strip.y - 1.f, 2.f, strip.h + 2.f}, alpha(col, bk));
  if (ld.length - 1 >= base && ld.length - 1 < base + kPageSteps)
    gfx.fill(Rect{cellX_[size_t(ld.length - 1 - base)] + cellW_ + 0.5f, strip.y - 1.f, 2.f, strip.h + 2.f}, alpha(col, bk));

  if (!enabled) {
    const std::wstring text =
        lane == int(seq::Lane::Gate) ? L"the arpeggiator's rhythm replaces these gates" : L"the arpeggiator picks the notes";
    const float tw = gfx.textWidth(text, Font::Small) + 20.f;
    const Rect pill{strip.cx() - tw * 0.5f, strip.cy() - 10.f, tw, 20.f};
    gfx.fillRound(pill, 10, alpha(th::panel, 0.92f));
    gfx.strokeRound(pill, 10, th::border);
    gfx.text(text, pill, Font::Small, th::dim, HA::C);
  }

  // ---- what the pointer is on
  if (hover >= 0 && enabled) {
    const int step = base + hover;
    const float v = ld.v[size_t(step)];
    std::wstring value;
    switch (seq::Lane(lane)) {
      case seq::Lane::Gate: value = v > 0.5f ? L"on" : L"off"; break;
      case seq::Lane::Note: value = L"degree " + std::to_wstring(int(std::lround(v))); break;
      case seq::Lane::Octave: value = v == 0.f ? L"no shift" : signedInt(int(std::lround(v))) + L" octave"; break;
      case seq::Lane::Filter: value = fmtw(L"%+.0f%%", double(v * 2.f - 1.f) * 100.0); break;
      default: value = fmtw(L"%.0f%%", double(v) * 100.0); break;
    }
    readout_ = widen(spec.name) + L"  ·  step " + std::to_wstring(step + 1) + L"  ·  " + value +
               (step >= ld.length || step < ld.start ? L"  ·  outside the loop" : L"");
  }
}

// ------------------------------------------------------------------ the side column

void SequencerView::drawSide(Rect r) {
  gfx.pushClip(r);
  ui.setHitClip(r);
  Rect col = r;
  col.y -= sideScroll_;
  const float top = col.y;
  if (s_.mode == seq::Mode::Arpeggiator) cutTop(col, drawArp(col), kPanelGap);
  else cutTop(col, drawArpOff(col), kPanelGap);
  cutTop(col, drawRouting(col), kPanelGap);
  ui.clearHitClip();
  gfx.popClip();
  scrollArea(ui, r, col.y - top - kPanelGap, sideScroll_);
}

float SequencerView::drawArpOff(Rect r) {
  const std::wstring text = L"Switch the mode to Arpeggiator and the keys a part holds become a stepped pattern: "
                            L"pattern, octaves, Euclidean rhythm, chance and ratchets.";
  const std::vector<std::wstring> lines = wrap(gfx, text, Font::Small, r.w - 24.f);
  const float h = 34.f + float(lines.size()) * 15.f + 40.f;
  const Rect box{r.x, r.y, r.w, h};
  ui.panelBox(box, L"ARPEGGIATOR", th::glass);
  float y = box.y + 32.f;
  for (const auto& line : lines) {
    gfx.text(line, Rect{box.x + 12.f, y, box.w - 24.f, 15.f}, Font::Small, th::faint);
    y += 15.f;
  }
  if (ui.button(id("seq-use-arp"), Rect{box.x + 12.f, y + 8.f, 140.f, 26.f}, L"Use arpeggiator")) setMode(seq::Mode::Arpeggiator);
  return h;
}

float SequencerView::drawArp(Rect r) {
  const Rect box{r.x, r.y, r.w, kArpH};
  ui.panelBox(box, L"ARPEGGIATOR", th::glass);
  Rect b = box.inset(12, 0);
  b.y = box.y + 30.f;
  b.h = box.h - 38.f;
  arp::Settings& a = s_.arp;
  const float labelW = 62.f;

  {  // pattern
    Rect row = cutTop(b, 26, 5);
    gfx.text(L"Pattern", cutLeft(row, labelW, 4), Font::Small, th::dim);
    std::vector<std::wstring> items;
    for (int i = 0; i < arp::kPatternCount; ++i) items.push_back(widen(arp::patternName(arp::Pattern(i))));
    const int pick = ui.dropdown(id("seq-pattern"), row, items[size_t(std::clamp(int(a.pattern), 0, arp::kPatternCount - 1))],
                                 items, int(a.pattern));
    if (pick >= 0) {
      a.pattern = arp::Pattern(pick);
      touch();
    }
  }
  {  // octaves and latch
    Rect row = cutTop(b, 26, 5);
    gfx.text(L"Octaves", cutLeft(row, labelW, 4), Font::Small, th::dim);
    const int pick = ui.segmented(id("seq-aoctaves"), cutLeft(row, 4 * 28.f, 10), {L"1", L"2", L"3", L"4"}, int(a.octaves) - 1);
    if (pick >= 0) {
      a.octaves = uint8_t(pick + 1);
      touch();
    }
    if (ui.isHot(id("seq-aoctaves"))) ui.tooltip(L"How many octaves the pattern climbs through");
    if (ui.chip(id("seq-latch"), row, L"Latch", a.latch, th::glass)) {
      a.latch = !a.latch;
      touch();
    }
    if (ui.isHot(id("seq-latch"))) ui.tooltip(L"Keys stay in the chord after release");
  }

  {  // rhythm
    cutTop(b, 2);
    Rect h = cutTop(b, 16);
    gfx.text(L"EUCLIDEAN RHYTHM", h, Font::Header, th::faint);
    gfx.line(h.x, h.b() - 1, h.r(), h.b() - 1, th::border);
    cutTop(b, 4);
    Rect row = cutTop(b, 24, 4);
    const float w = (row.w - 8.f) / 3.f;
    int length = a.length, hits = a.hits, rotation = a.rotation;
    if (stepper(id("seq-ahits"), cutLeft(row, w, 4), L"Hits", hits, 0, length, length)) {
      a.hits = uint8_t(hits);
      touch();
    }
    if (ui.isHot(id("seq-ahits"))) ui.tooltip(L"Hits spread evenly over the rhythm's steps");
    if (stepper(id("seq-alength"), cutLeft(row, w, 4), L"Steps", length, 1, arp::kMaxRhythm, 8)) {
      a.length = uint8_t(length);
      a.hits = uint8_t(std::min<int>(a.hits, length));
      a.rotation = uint8_t(std::min<int>(a.rotation, length - 1));
      touch();
    }
    if (ui.isHot(id("seq-alength"))) ui.tooltip(L"Length of the rhythm in grid steps");
    if (stepper(id("seq-arot"), row, L"Rotate", rotation, 0, length - 1, 0)) {
      a.rotation = uint8_t(rotation);
      touch();
    }
    if (ui.isHot(id("seq-arot"))) ui.tooltip(L"Moves the rhythm later; its first hit always plays");

    // The rhythm as dots: a filled one is a hit; the ring marks the hit that always plays.
    const Rect dots = cutTop(b, 20, 4);
    const int n = std::clamp(int(a.length), 1, arp::kMaxRhythm);
    const float pitch = std::min(dots.w / float(n), 24.f);
    const float x0 = dots.x + (dots.w - pitch * float(n)) * 0.5f;
    const float rad = std::min(5.f, pitch * 0.32f);
    for (int i = 0; i < n; ++i) {
      const float cx = x0 + pitch * (float(i) + 0.5f), cy = dots.cy();
      if (arp::rhythmHit(uint32_t(i), a.hits, a.length, a.rotation)) {
        gfx.fillCircle(cx, cy, rad, th::glass);
        if (i == a.rotation % n) gfx.strokeCircle(cx, cy, rad + 3.f, th::text, 1.2f);
      } else {
        gfx.strokeCircle(cx, cy, rad * 0.6f, th::faint, 1.f);
      }
    }
  }

  {  // what each hit does
    float accent = a.accent;
    if (ui.slider(id("seq-aaccent"), cutTop(b, 22, 3), accent, 0.f, L"Accent", fmtw(L"%.0f%%", double(a.accent) * 100.0))) {
      a.accent = accent;
      touch();
    }
    if (ui.isHot(id("seq-aaccent"))) ui.tooltip(L"Softens every hit but the first");
    float chance = a.chance;
    if (ui.slider(id("seq-achance"), cutTop(b, 22, 3), chance, 1.f, L"Chance", fmtw(L"%.0f%%", double(a.chance) * 100.0))) {
      a.chance = chance;
      touch();
    }
    if (ui.isHot(id("seq-achance"))) ui.tooltip(L"The odds that a hit plays; the first hit always does");
    Rect row = cutTop(b, 22, 3);
    gfx.text(L"Ratchet", cutLeft(row, labelW, 4), Font::Small, th::dim);
    const int pick = ui.segmented(id("seq-aratchet"), row, {L"1", L"2", L"3", L"4"}, int(a.ratchet) - 1);
    if (pick >= 0) {
      a.ratchet = uint8_t(pick + 1);
      touch();
    }
    if (ui.isHot(id("seq-aratchet"))) ui.tooltip(L"Repeats inside one step");
    float rc = a.ratchetChance;
    if (ui.slider(id("seq-arc"), cutTop(b, 22, 0), rc, 1.f, L"Ratchet chance", fmtw(L"%.0f%%", double(a.ratchetChance) * 100.0))) {
      a.ratchetChance = rc;
      touch();
    }
    if (ui.isHot(id("seq-arc"))) ui.tooltip(L"The odds that a played step ratchets");
  }
  return kArpH;
}

// ------------------------------------------------------------------ routing

float SequencerView::drawRouting(Rect r) {
  const Patch& p = patch();
  std::vector<const PatchModule*> lanes;
  for (const auto& m : p.modules)
    if (m.type == "seq.lanes" && p.partOf(m) == part_) lanes.push_back(&m);
  const ModuleDef* laneDef = findModule("seq.lanes");

  // Where its outputs go: routes and cables.
  std::vector<std::wstring> dests;
  for (const PatchModule* lm : lanes) {
    auto outName = [&](const std::string& port) {
      const int o = laneDef ? laneDef->outputIndex(port) : -1;
      return widen(o >= 0 ? laneDef->outputs[size_t(o)].name : port);
    };
    for (const auto& m : p.mods) {
      if (m.from.module != lm->id) continue;
      const PatchModule* dm = p.find(m.to.module);
      const ModuleDef* dd = dm ? findModule(dm->type) : nullptr;
      const int pi = dd ? dd->paramIndex(m.to.port) : -1;
      dests.push_back(outName(m.from.port) + L"  →  " + widen(m.to.module) + L" " +
                      widen(pi >= 0 ? dd->params[size_t(pi)].name : m.to.port) + fmtw(L"  %+.0f%%", double(m.depth) * 100.0));
    }
    for (const auto& c : p.cables) {
      if (c.from.module != lm->id) continue;
      dests.push_back(outName(c.from.port) + L"  →  " + widen(c.to.module) + L" " + widen(c.to.port) + L" (cable)");
    }
  }
  constexpr size_t kShown = 6;
  const float inner = r.w - 24.f;
  const std::wstring intro = L"Gate, Note, Velocity and Octave play the notes. Filter and Mod A–D reach the sound "
                             L"through a Step Lanes module.";
  const std::wstring hint = L"Assign Mod A–D on the Play page (they appear under Sources).";
  const auto introLines = wrap(gfx, intro, Font::Tiny, inner);
  const auto hintLines = wrap(gfx, hint, Font::Tiny, inner);
  const size_t shown = std::min(dests.size(), kShown);
  const float h = 32.f + 20.f + float(introLines.size()) * 14.f + 8.f + (dests.empty() ? 18.f : float(shown) * 16.f + (dests.size() > kShown ? 16.f : 0.f)) +
                  10.f + 28.f + 8.f + float(hintLines.size()) * 14.f + 12.f;

  const Rect box{r.x, r.y, r.w, h};
  ui.panelBox(box, L"ROUTING", th::mod);
  Rect b = box.inset(12, 0);
  b.y = box.y + 32.f;

  Rect status = cutTop(b, 20);
  gfx.fillCircle(status.x + 5.f, status.cy(), 3.5f, lanes.empty() ? th::warn : th::ok);
  gfx.text(lanes.empty() ? std::wstring(L"No Step Lanes module in this part")
                         : L"Step Lanes: " + widen(lanes.front()->id) + (lanes.size() > 1 ? L" +" + std::to_wstring(lanes.size() - 1) : L""),
           Rect{status.x + 14.f, status.y, status.w - 14.f, status.h}, Font::Label, lanes.empty() ? th::warn : th::text);
  cutTop(b, noteLines(gfx, b, intro, th::faint) + 8.f);

  if (dests.empty()) {
    gfx.text(L"Nothing is routed from the lanes yet.", cutTop(b, 18), Font::Small, th::faint);
  } else {
    for (size_t i = 0; i < shown; ++i) gfx.text(dests[i], cutTop(b, 16), Font::Small, th::dim);
    if (dests.size() > kShown) gfx.text(L"and " + std::to_wstring(dests.size() - kShown) + L" more", cutTop(b, 16), Font::Small, th::faint);
  }
  cutTop(b, 10);
  const uint64_t wid = id("seq-route");
  if (ui.button(wid, cutTop(b, 28, 8), L"Route Filter lane to filters", true)) routeFilterLane();
  if (ui.isHot(wid)) ui.tooltip(L"Adds Step Lanes if needed; Filter lane to each Cutoff");
  noteLines(gfx, b, hint, th::faint);
  return h;
}

void SequencerView::routeFilterLane() {
  Patch& p = engine().edit();
  const PatchModule* noteIn = p.find(part_);
  if (!noteIn) return;
  const float nx = noteIn->x, ny = noteIn->y;
  const std::string part = part_;

  // The part's modules with a Cutoff a route can reach.
  std::vector<std::string> targets;
  for (const auto& m : p.modules) {
    if (p.partOf(m) != part) continue;
    const ModuleDef* d = findModule(m.type);
    const int pi = d ? d->paramIndex("cutoff") : -1;
    if (pi >= 0 && d->params[size_t(pi)].modulatable) targets.push_back(m.id);
  }

  bool changed = false;
  // The part's Step Lanes of the right rate (per voice for voice filters, global for global ones).
  auto lanesFor = [&](bool global) -> std::string {
    for (const auto& m : p.modules)
      if (m.type == "seq.lanes" && p.partOf(m) == part && (p.rateOf(m) == Rate::Global) == global) return m.id;
    PatchModule lm;
    lm.id = p.uniqueId("lanes");
    lm.type = "seq.lanes";
    lm.part = part;
    lm.global = global;
    lm.x = nx + 220.f;
    lm.y = ny + (global ? 110.f : 0.f);
    const std::string newId = lm.id;
    p.modules.push_back(std::move(lm));
    changed = true;
    return newId;
  };

  std::wstring routed;
  int added = 0;
  if (targets.empty()) lanesFor(false);  // still makes Mod A-D available as sources on the Play page
  for (const std::string& target : targets) {
    const PatchModule* dst = p.find(target);
    const std::string lanes = lanesFor(dst && p.rateOf(*dst) == Rate::Global);
    const PortRef from{lanes, "filter"}, to{target, "cutoff"};
    routed += (routed.empty() ? L"" : L", ") + widen(target);
    const bool exists = std::any_of(p.mods.begin(), p.mods.end(), [&](const ModRoute& m) { return m.from == from && m.to == to; });
    if (exists) continue;
    p.mods.push_back(ModRoute{from, to, 0.3f});
    p.enableModRouteAmounts(p.mods.back());
    changed = true;
    ++added;
  }
  if (changed) inst.commitEdit();
  if (!hooks_.say) return;
  if (targets.empty())
    hooks_.say(L"No filter with a Cutoff in this part. Step Lanes is there for Mod A–D.", 5);
  else if (added == 0)
    hooks_.say(L"The Filter lane already reaches " + routed + L" Cutoff", 4);
  else
    hooks_.say(L"Filter lane → " + routed + L" Cutoff at +30%", 4);
}

}  // namespace alembic::win
