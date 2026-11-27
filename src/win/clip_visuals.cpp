#include "win/clip_visuals.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace alembic::win {
namespace {
using namespace ui;
constexpr float pi = 3.14159265359f;
constexpr double windowSeconds = 8.0;
constexpr double halfWindow = windowSeconds / 2;
using NoteIterator = std::vector<MidiClipNote>::const_iterator;

NoteIterator firstNote(const MidiClip& clip, double start) {
  return std::lower_bound(clip.notes.begin(), clip.notes.end(), start,
                          [](const MidiClipNote& note, double at) { return note.start < at; });
}

struct NoteWindow {
  NoteIterator first, last;
  NoteIterator begin() const { return first; }
  NoteIterator end() const { return last; }
};

float timeX(Rect r, double t, double pos) {
  return r.cx() + float((t - pos) / windowSeconds) * r.w;
}
Color noteColor(const MidiClipNote &n, double pos) {
  return n.start <= pos && n.end > pos ? th::copper
         : n.end <= pos                ? alpha(th::glass, .38f)
                                       : alpha(th::glass, .8f);
}
Rect panel(Gfx &g, Rect r, std::wstring_view title,
           std::wstring_view subtitle) {
  g.fillRound(r, 5, th::panel);
  g.strokeRound(r, 5, th::border);
  g.text(title, {r.x + 12, r.y + 7, r.w - 24, 17}, Font::Header, th::text);
  g.text(subtitle, {r.x + 12, r.y + 24, r.w - 24, 14}, Font::Small, th::dim);
  return {r.x + 12, r.y + 44, std::max(0.f, r.w - 24), std::max(0.f, r.h - 54)};
}
void grid(Gfx &g, Rect r, double pos) {
  for (int i = -4; i <= 4; ++i) {
    float x = timeX(r, std::floor(pos) + i, pos);
    if (x >= r.x && x <= r.r())
      g.line(x, r.y, x, r.b(), th::grid);
  }
  g.line(r.cx(), r.y, r.cx(), r.b(), alpha(th::copper, .7f), 1.2f);
}
int diatonic(int pitch) {
  static constexpr int steps[] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};
  return (pitch / 12) * 7 + steps[pitch % 12];
}
bool sharp(int pitch) {
  int p = pitch % 12;
  return p == 1 || p == 3 || p == 6 || p == 8 || p == 10;
}
struct PitchRange {
  int lo = 48;
  int hi = 72;
};

// Both time-based pitch views use the same set of notes, including notes that
// started before the window but are still sounding within it.
PitchRange visiblePitchRange(NoteWindow notes, double pos) {
  int lo = 127, hi = 0;
  for (const auto& n : notes) {
    if (n.end < pos - halfWindow)
      continue;
    lo = std::min(lo, int(n.pitch));
    hi = std::max(hi, int(n.pitch));
  }
  if (lo > hi)
    return {};
  lo = std::max(0, lo - 2);
  hi = std::min(127, hi + 2);
  while (hi - lo < 12 && (lo > 0 || hi < 127)) {
    if (lo > 0)
      --lo;
    if (hi < 127)
      ++hi;
  }
  return {lo, hi};
}

void staff(Gfx &g, Rect r, NoteWindow notes, double pos, PitchRange range) {
  if (r.w < 40 || r.h < 20)
    return;
  constexpr float clefWidth = 30;
  const Rect timeline{r.x + clefWidth, r.y, r.w - clefWidth, r.h};
  g.pushClip(r);
  grid(g, timeline, pos);
  // Keep the whole grand staff and every visible pitch inside the panel.
  const int lowStep = std::min(diatonic(range.lo), diatonic(43));
  const int highStep = std::max(diatonic(range.hi), diatonic(77));
  const float step =
      std::min(5.f, (r.h - 12.f) / float(highStep - lowStep + 2));
  const float centerStep = (lowStep + highStep) * .5f;
  auto yStep = [&](int d) { return r.cy() - (d - centerStep) * step; };
  for (int p : {43, 47, 50, 53, 57, 64, 67, 71, 74, 77}) {
    float y = yStep(diatonic(p));
    g.line(r.x, y, r.r(), y, th::borderHi);
  }
  g.text(L"𝄞", {r.x, yStep(diatonic(71)) - 14, clefWidth, 28}, Font::Huge, th::text, HA::C);
  g.text(L"𝄢", {r.x, yStep(diatonic(50)) - 13, clefWidth, 26}, Font::Big, th::text, HA::C);
  g.pushClip(timeline);
  for (const auto& n : notes) {
    if (n.end < pos - halfWindow)
      continue;
    const float x = timeX(timeline, n.start, pos);
    const float end = timeX(timeline, n.end, pos);
    const int d = diatonic(n.pitch);
    const float y = yStep(d);
    Color c = noteColor(n, pos);
    g.line(x, y, std::max(x + 3.f, end), y, alpha(c, .35f), 2);
    // Ledger lines lie on alternating diatonic steps, including middle C.
    if (d == diatonic(60))
      g.line(x - 6, yStep(d), x + 6, yStep(d), th::dim);
    for (int ledger = diatonic(43) - 2; ledger >= d; ledger -= 2)
      g.line(x - 6, yStep(ledger), x + 6, yStep(ledger), th::dim);
    for (int ledger = diatonic(77) + 2; ledger <= d; ledger += 2)
      g.line(x - 6, yStep(ledger), x + 6, yStep(ledger), th::dim);
    g.fillRound({x - 3.5f, y - 2.5f, 7, 5}, 2, c);
    g.line(x + 3, y, x + 3, y - 12, c);
    if (sharp(n.pitch))
      g.text(L"♯", {x - 12, y - 8, 9, 16}, Font::Tiny, c);
  }
  g.popClip();
  g.popClip();
}

void piano(Gfx &g, Rect r, NoteWindow notes, double pos, PitchRange range) {
  if (r.w < 40 || r.h < 20)
    return;
  const float railWidth = 30;
  Rect timeline{r.x + railWidth, r.y, r.w - railWidth, r.h};
  const float lane = r.h / float(range.hi - range.lo + 1);
  g.pushClip(r);
  g.fill({r.x, r.y, railWidth, r.h}, th::inset);
  for (int p = range.lo; p <= range.hi; ++p) {
    const float y = r.b() - (p - range.lo + 1) * lane;
    if (sharp(p)) {
      g.fill({timeline.x, y, timeline.w, lane}, alpha(th::border, .3f));
      g.fill({r.x + railWidth - 11, y, 10, lane}, th::borderHi);
    }
    if (p % 12 == 0) {
      g.line(r.x, y, r.r(), y, th::borderHi);
      std::wstring label = L"C" + std::to_wstring(p / 12 - 1);
      g.text(label, {r.x + 2, y - 6, railWidth - 3, 12}, Font::Tiny, th::dim);
    }
  }
  grid(g, timeline, pos);
  g.pushClip(timeline);
  for (const auto& n : notes) {
    if (n.end < pos - halfWindow)
      continue;
    const float x = timeX(timeline, n.start, pos);
    const float x2 = timeX(timeline, n.end, pos);
    const float y = r.b() - (n.pitch - range.lo + 1) * lane;
    g.fillRound({x, y + 1, std::max(2.f, x2 - x), std::max(1.f, lane - 2)}, 2,
                noteColor(n, pos));
  }
  g.popClip();
  g.popClip();
}
void wheel(Gfx &g, Rect r, const MidiClip& clip, NoteWindow notes, double pos) {
  if (r.w < 30 || r.h < 30)
    return;
  float cx = r.cx(), cy = r.cy(),
        rad = std::max(4.f, std::min(r.w, r.h) * .36f);
  static constexpr const wchar_t *names[] = {L"C",  L"C♯", L"D",  L"E♭",
                                             L"E",  L"F",  L"F♯", L"G",
                                             L"A♭", L"A",  L"B♭", L"B"};
  bool active[12] = {}, past[12] = {}, next[12] = {};
  for (const auto& n : notes) {
    int pc = n.pitch % 12;
    if (n.start <= pos && n.end > pos)
      active[pc] = true;
    else if (n.end <= pos && n.end >= pos - 2)
      past[pc] = true;
  }
  const auto nextNote = std::upper_bound(clip.notes.begin(), clip.notes.end(), pos,
                                        [](double at, const MidiClipNote& note) { return at < note.start; });
  if (nextNote != clip.notes.end()) {
    for (auto it = nextNote; it != clip.notes.end() && it->start == nextNote->start; ++it) next[it->pitch % 12] = true;
  }
  auto point = [&](int i, float rr) {
    float a = -pi / 2 + 2 * pi * i / 12;
    return D2D1::Point2F(cx + std::cos(a) * rr, cy + std::sin(a) * rr);
  };
  g.strokeCircle(cx, cy, rad, th::borderHi);
  g.strokeCircle(cx, cy, rad * .68f, th::border);
  D2D1_POINT_2F chord[12];
  size_t count = 0;
  for (int i = 0; i < 12; ++i)
    if (active[i])
      chord[count++] = point(i, rad * .68f);
  if (count >= 3)
    g.fillPolygon(chord, count, alpha(th::copper, .13f));
  if (count >= 2) {
    for (size_t i = 0; i < count; ++i)
      g.line(chord[i].x, chord[i].y, chord[(i + 1) % count].x,
             chord[(i + 1) % count].y, alpha(th::copper, .8f), 1.5f);
  }
  for (int i = 0; i < 12; ++i) {
    auto p = point(i, rad);
    auto q = point(i, rad * .68f);
    g.line(q.x, q.y, p.x, p.y, th::border);
    Color c = active[i] ? th::copper
              : next[i] ? th::glass
              : past[i] ? th::dim
                        : th::faint;
    g.fillCircle(p.x, p.y, active[i] ? 4.f : 2.5f, c);
    auto l = point(i, rad + 13);
    g.text(names[i], {l.x - 12, l.y - 7, 24, 14}, Font::Tiny, c, HA::C);
  }
  if (!count) g.text(L"REST", {cx - 36, cy - 7, 72, 14}, Font::Tiny, th::faint, HA::C);
}
void expression(Gfx &g, Rect r, const MidiClip &clip, double pos) {
  if (r.w < 20 || r.h < 20)
    return;
  g.pushClip(r);
  grid(g, r, pos);
  for (int i = 0; i <= 4; ++i) {
    float y = r.y + r.h * i / 4;
    g.line(r.x, y, r.r(), y, th::grid);
  }
  // Note-on velocity bars are always available; pressure and pitch events
  // appear as points.
  for (auto it = firstNote(clip, pos - halfWindow);
       it != clip.notes.end() && it->start <= pos + halfWindow; ++it) {
    const auto& n = *it;
    float x = timeX(r, n.start, pos), v = float(n.velocity) / 65535.f;
    g.line(x, r.b(), x, r.b() - v * r.h, alpha(noteColor(n, pos), .75f), 2);
  }
  const auto firstEvent = std::lower_bound(clip.events.begin(), clip.events.end(), pos - halfWindow,
                                           [](const MidiClipEvent& e, double at) { return e.seconds < at; });
  for (auto it = firstEvent; it != clip.events.end() && it->seconds <= pos + halfWindow; ++it) {
    const auto& p = it->packet;
    int mt = umpMt(p), op = umpStatus(p);
    if (mt != 2 && mt != 4)
      continue;
    bool pressure = op == 0xA || op == 0xD,
         bend = op == 0xE || (mt == 4 && op == 0x6);
    if (!pressure && !bend)
      continue;
    float v =
        mt == 4 ? unit32(p.w[1])
                : (op == 0xE
                       ? float((umpByte3(p) << 7) | umpByte2(p)) / 16383.f
                       : float(op == 0xD ? umpByte2(p) : umpByte3(p)) / 127.f);
    g.fillCircle(timeX(r, it->seconds, pos), r.b() - v * r.h, 3,
                 pressure ? th::mod : th::ok);
  }
  g.popClip();
}
} // namespace
void drawClipVisuals(ui::Ui &ui, ui::Rect r, const MidiClip &clip,
                     double position) {
  if (r.w <= 0 || r.h <= 0)
    return;
  auto &g = ui.g();
  const float gap = 8, w = std::max(0.f, (r.w - gap) / 2),
              h = std::max(0.f, (r.h - gap) / 2);
  Rect a{r.x, r.y, w, h}, b{r.x + w + gap, r.y, w, h},
      c{r.x, r.y + h + gap, w, h}, d{r.x + w + gap, r.y + h + gap, w, h};
  const NoteWindow notes{firstNote(clip, position - halfWindow - clip.longestNote - 1e-9),
                         firstNote(clip, position + halfWindow + 1e-9)};
  const PitchRange range = visiblePitchRange(notes, position);
  g.pushClip(r);
  staff(g, panel(g, a, L"GRAND STAFF", L"Pitch and duration · 8 second window"),
        notes, position, range);
  piano(g, panel(g, b, L"PIANO ROLL", L"Pitch lanes · past ←   → future"), notes,
        position, range);
  wheel(g,
        panel(g, c, L"PITCH CLASS",
              L"Copper at playhead   ·   cyan next   ·   grey recent"),
        clip, notes, position);
  expression(g,
             panel(g, d, L"EXPRESSION",
                   L"Velocity bars   ·   pressure violet   ·   pitch green"),
             clip, position);
  g.popClip();
}
} // namespace alembic::win
