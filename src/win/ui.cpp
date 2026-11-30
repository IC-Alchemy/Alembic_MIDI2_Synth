#include "win/ui.h"

#include <algorithm>

namespace alembic::win::ui {

namespace {
constexpr float kPi = 3.14159265f;
constexpr float kItemH = 22.f;
constexpr float kPopupMaxH = 440.f;
}  // namespace

void Ui::beginFrame() {
  blocked_ = false;
  cursor = IDC_ARROW;
  if (in.pressed) knobDragId_ = 0;
  if (popupOpen_) {
    if (popupRect_.contains(in.mx, in.my)) {
      blocked_ = true;
    } else if (in.pressed || in.rpressed || in.mpressed) {
      // A click outside closes the popup and is not passed on (unless it is on the owner,
      // whose own press toggles it closed).
      popupOpen_ = false;
      if (!(in.pressed && hot_ == popup_.owner)) {
        in.pressed = false;
        in.rpressed = false;
        in.mpressed = false;
      } else {
        in.pressed = false;
      }
    }
  }
  tip_.clear();
}

void Ui::endFrame() {
  if (popupOpen_) drawPopup();
  if (hot_ != tipHot_) {
    tipHot_ = hot_;
    tipSince_ = time;
  }
  if (!tip_.empty() && hot_ != 0 && active_ == 0 && time - tipSince_ > 0.6) {
    const float w = std::min(360.f, g_.textWidth(tip_, Font::Small) + 16.f);
    Rect r{in.mx + 14, in.my + 18, w, 22};
    g_.fillRound(r, 4, th::panelHi);
    g_.strokeRound(r, 4, th::borderHi);
    g_.text(tip_, r.inset(8, 0), Font::Small, th::text);
  }
  hot_ = hotNext_;
  hotNext_ = 0;
  if (!in.down && active_ != 0 && !in.pressed) active_ = 0;
  in.pressed = in.released = in.dbl = false;
  in.rpressed = in.rreleased = in.mpressed = in.mreleased = false;
  in.wheel = 0;
}

bool Ui::hit(uint64_t wid, const Rect& r) {
  if (!blocked_ && r.contains(in.mx, in.my) && (!hasHitClip_ || hitClip_.contains(in.mx, in.my))) hotNext_ = wid;
  return hot_ == wid && !blocked_;
}

bool Ui::pressedOn(uint64_t wid) {
  if (in.pressed && hot_ == wid && !blocked_) {
    active_ = wid;
    dragStartX = in.mx;
    dragStartY = in.my;
    return true;
  }
  return false;
}

bool Ui::clickedOn(uint64_t wid) { return in.released && active_ == wid && hot_ == wid; }

void Ui::panelBox(const Rect& r, std::wstring_view title, Color accent) {
  g_.fillRound(r, 6, th::panel);
  g_.strokeRound(r, 6, th::border);
  if (!title.empty()) {
    Rect t{r.x + 12, r.y + 6, r.w - 24, 18};
    g_.fill(Rect{r.x + 1, r.y + 10, 3, 10}, accent);
    g_.text(title, t, Font::Header, th::dim);
  }
}

bool Ui::button(uint64_t wid, const Rect& r, std::wstring_view label, bool primary, bool enabled) {
  const bool hov = hit(wid, r) && enabled;
  if (enabled) pressedOn(wid);
  const bool act = isActive(wid);
  Color bgc = primary ? mix(th::panelHi, th::copper, 0.35f) : th::panelHi;
  if (hov) bgc = mix(bgc, th::text, 0.08f);
  if (act && hov) bgc = mix(bgc, th::copper, 0.3f);
  g_.fillRound(r, 4, bgc);
  g_.strokeRound(r, 4, primary ? alpha(th::copper, 0.7f) : (hov ? th::borderHi : th::border));
  g_.text(label, r, Font::Label, enabled ? th::text : th::faint, HA::C);
  if (hov) cursor = IDC_HAND;
  return enabled && clickedOn(wid);
}

bool Ui::chip(uint64_t wid, const Rect& r, std::wstring_view label, bool on, Color color) {
  const bool hov = hit(wid, r);
  pressedOn(wid);
  g_.fillRound(r, r.h * 0.5f, on ? alpha(color, 0.22f) : (hov ? th::panelHi : th::inset));
  g_.strokeRound(r, r.h * 0.5f, on ? alpha(color, 0.9f) : (hov ? th::borderHi : th::border));
  g_.fillCircle(r.x + 10, r.cy(), 3, on ? color : th::faint);
  g_.text(label, Rect{r.x + 18, r.y, r.w - 22, r.h}, Font::Small, on ? th::text : th::dim);
  if (hov) cursor = IDC_HAND;
  return clickedOn(wid);
}

bool Ui::slider(uint64_t wid, const Rect& r, float& norm, float def, std::wstring_view label, std::wstring_view value,
                Color color, float modDepth) {
  const bool hov = hit(wid, r);
  bool changed = false;
  if (pressedOn(wid)) dragStartValue = norm;
  if (isActive(wid) && in.down) {
    const float scale = in.shift ? 0.1f : 1.f;
    const float track = std::max(40.f, r.w - 8);
    const float v = std::clamp(dragStartValue + (in.mx - dragStartX) / track * scale, 0.f, 1.f);
    if (v != norm) {
      norm = v;
      changed = true;
    }
    cursor = IDC_SIZEWE;
  }
  if (hov && in.dbl) {
    norm = def;
    changed = true;
  }
  // Sliders sit in scrolling lists, so the wheel only moves one with Ctrl held.
  if (hov && in.ctrl && in.wheel != 0) {
    norm = std::clamp(norm + in.wheel * (in.shift ? 0.002f : 0.02f), 0.f, 1.f);
    in.wheel = 0;
    changed = true;
  }
  if (hov && !isActive(wid)) cursor = IDC_SIZEWE;

  g_.fillRound(r, 3, hov || isActive(wid) ? th::panelHi : th::inset);
  const Rect bar{r.x + 1, r.b() - 4, (r.w - 2) * std::clamp(norm, 0.f, 1.f), 3};
  g_.fill(Rect{r.x + 1, r.b() - 4, r.w - 2, 3}, th::ghost);
  g_.fill(bar, color);
  if (modDepth != 0) {
    const float a = std::clamp(norm, 0.f, 1.f), b = std::clamp(norm + modDepth, 0.f, 1.f);
    g_.fill(Rect{r.x + 1 + (r.w - 2) * std::min(a, b), r.b() - 8, (r.w - 2) * std::fabs(b - a), 3},
            alpha(th::mod, 0.85f));
  }
  g_.text(label, Rect{r.x + 6, r.y, r.w * 0.6f - 6, r.h - 3}, Font::Small, th::dim);
  g_.text(value, Rect{r.x + r.w * 0.45f, r.y, r.w * 0.55f - 6, r.h - 3}, Font::Mono, th::text, HA::R);
  return changed;
}

bool Ui::fader(uint64_t wid, const Rect& travel, float& norm, float def, Color color, bool adjustable, float live) {
  const Rect bounds = travel.inset(0.f, -9.f);
  const bool hot = hit(wid, bounds);
  const float before = norm;
  const auto capY = [&](float position) { return travel.b() - position * travel.h; };
  if (adjustable && travel.h > 0.f) {
    if (pressedOn(wid)) {
      if (!in.shift && std::fabs(in.my - capY(norm)) > 9.f)
        norm = std::clamp((travel.b() - in.my) / travel.h, 0.f, 1.f);
      dragStartValue = norm;
    }
    if (isActive(wid) && (in.down || in.released))
      norm = std::clamp(dragStartValue + (dragStartY - in.my) / travel.h * (in.shift ? 0.1f : 1.f), 0.f, 1.f);
    if (hot && in.dbl) {
      norm = dragStartValue = def;
      dragStartY = in.my;
    }
    if (hot && in.ctrl && in.wheel != 0.f) {
      norm = std::clamp(norm + in.wheel * (in.shift ? 0.002f : 0.02f), 0.f, 1.f);
      in.wheel = 0.f;
    }
  }
  if (hot || isActive(wid)) cursor = IDC_SIZENS;

  const float cx = travel.cx();
  g_.fillRound({cx - 3.f, travel.y - 3.f, 6.f, travel.h + 6.f}, 3.f, th::inset);
  g_.line(cx + 2.5f, travel.y, cx + 2.5f, travel.b(), th::borderHi);
  const float y = capY(norm);
  const float width = std::min(27.f, travel.w);
  const Rect cap{cx - width * 0.5f, y - 8.f, width, 16.f};
  const Color top = hot || isActive(wid) ? mix(th::text, color, 0.32f) : rgb(0xAAB3BF);
  g_.fillRound({cap.x + 1.f, cap.y + 2.f, cap.w, cap.h}, 2.f, th::inset);
  g_.fillGradientV(cap, top, rgb(0x434D5B));
  g_.stroke(cap, th::borderHi);
  g_.line(cap.x + 3.f, y, cap.r() - 3.f, y, th::inset, 2.f);
  g_.line(cap.x + 3.f, y - 1.f, cap.r() - 3.f, y - 1.f, color);
  if (live >= 0.f) {
    const float at = capY(std::clamp(live, 0.f, 1.f));
    g_.fillCircle(travel.r() - 2.f, at, 2.5f, th::mod);
  }
  return norm != before;
}

bool Ui::knob(uint64_t wid, float cx, float cy, float rad, float& norm, float def, Color color, bool dimmed,
              bool allowWheel, KnobDrag drag) {
  const Rect r{cx - rad - 3, cy - rad - 3, 2 * rad + 6, 2 * rad + 6};
  const bool hov = hit(wid, r);
  const bool envelope = drag == KnobDrag::Envelope;
  bool changed = false;
  if (pressedOn(wid)) {
    if (envelope) {
      knobDragId_ = wid;
      knobDragY_ = in.my;
      knobDragValue_ = norm;
    } else {
      dragStartValue = norm;
    }
  }
  const bool active = isActive(wid);
  const bool turning = active && envelope && knobDragId_ == wid;
  if (turning && (in.down || in.released)) {
    // Apply the modifier to new motion only and discard travel past either end stop.
    const float dy = knobDragY_ - in.my;
    knobDragY_ = in.my;
    const float speed = std::fabs(dy) / std::max(0.001f, dt);
    const float sweep = 320.f - 170.f * std::min(speed / 720.f, 1.f);
    const float v = std::clamp(knobDragValue_ + dy / (in.shift ? 1600.f : sweep), 0.f, 1.f);
    if (v != knobDragValue_) {
      knobDragValue_ = norm = v;
      changed = true;
    }
  } else if (active && in.down && !envelope) {
    const float v = std::clamp(dragStartValue + (dragStartY - in.my) / (in.shift ? 1200.f : 150.f), 0.f, 1.f);
    if (v != norm) {
      norm = v;
      changed = true;
    }
  }
  if (hov && in.dbl) {
    norm = def;
    if (turning) knobDragValue_ = norm;
    changed = true;
  }
  if (hov && allowWheel && in.wheel != 0) {
    norm = std::clamp(norm + in.wheel * (in.shift ? 0.002f : 0.02f), 0.f, 1.f);
    if (turning) knobDragValue_ = norm;
    in.wheel = 0;
    changed = true;
  }
  if (hov || (active && in.down)) cursor = IDC_SIZENS;
  const float a0 = kPi * 0.75f, a1 = kPi * 2.25f;
  g_.fillCircle(cx, cy, rad, turning ? mix(th::inset, color, 0.15f) : (hov ? th::panelHi : th::inset));
  g_.arc(cx, cy, rad - 2, a0, a1, th::ghost, 3);
  const float a = a0 + (a1 - a0) * std::clamp(norm, 0.f, 1.f);
  g_.arc(cx, cy, rad - 2, a0, a, dimmed ? alpha(color, 0.45f) : color, 3);
  g_.line(cx + std::cos(a) * rad * 0.25f, cy + std::sin(a) * rad * 0.25f, cx + std::cos(a) * (rad - 5),
          cy + std::sin(a) * (rad - 5), th::text, 2, g_.roundCap());
  return changed;
}

int Ui::dropdown(uint64_t wid, const Rect& r, std::wstring_view label, const std::vector<std::wstring>& items,
                 int checked) {
  int result = -1;
  if (popup_.owner == wid && popup_.result >= 0) {
    result = popup_.result;
    popup_.result = -1;
    popup_.owner = 0;
  }
  const bool hov = hit(wid, r);
  if (pressedOn(wid)) {
    if (popupOpen_ && popup_.owner == wid) {
      popupOpen_ = false;
    } else {
      popupOpen_ = true;
      popup_ = Popup{};
      popup_.owner = wid;
      popup_.anchor = r;
      popup_.items = items;
      popup_.checked = checked;
    }
  }
  const bool open = popupOpen_ && popup_.owner == wid;
  g_.fillRound(r, 4, open ? th::panelHi : (hov ? th::panelHi : th::inset));
  g_.strokeRound(r, 4, open ? th::copper : (hov ? th::borderHi : th::border));
  g_.text(label, Rect{r.x + 8, r.y, r.w - 26, r.h}, Font::Normal, th::text);
  const float ax = r.r() - 13, ay = r.cy();
  const D2D1_POINT_2F tri[3] = {{ax - 4, ay - 2}, {ax + 4, ay - 2}, {ax, ay + 3}};
  g_.fillPolygon(tri, 3, th::dim);
  if (hov) cursor = IDC_HAND;
  return result;
}

int Ui::segmented(uint64_t wid, const Rect& r, const std::vector<std::wstring>& items, int selected) {
  int result = -1;
  if (items.empty()) return -1;
  g_.fillRound(r, 4, th::inset);
  g_.strokeRound(r, 4, th::border);
  const float w = r.w / float(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    const Rect c{r.x + w * float(i), r.y, w, r.h};
    const uint64_t cid = wid ^ (0x1000 + i);
    const bool hov = hit(cid, c);
    pressedOn(cid);
    if (int(i) == selected) g_.fillRound(c.inset(2), 3, alpha(th::copper, 0.28f));
    else if (hov) g_.fillRound(c.inset(2), 3, th::panelHi);
    g_.text(items[i], c, Font::Small, int(i) == selected ? th::text : th::dim, HA::C);
    if (clickedOn(cid)) result = int(i);
    if (hov) cursor = IDC_HAND;
  }
  return result;
}

void Ui::openMenu(uint64_t owner, const Rect& anchor, std::vector<std::wstring> items, int checked) {
  popupOpen_ = true;
  popup_ = Popup{};
  popup_.owner = owner;
  popup_.anchor = anchor;
  popup_.items = std::move(items);
  popup_.checked = checked;
}

int Ui::menuResult(uint64_t owner) {
  if (popup_.owner == owner && popup_.result >= 0) {
    const int r = popup_.result;
    popup_.result = -1;
    popup_.owner = 0;
    return r;
  }
  return -1;
}

bool Ui::dismissPopup() {
  const bool wasOpen = popupOpen_;
  popupOpen_ = false;
  popup_ = {};
  return wasOpen;
}

void Ui::drawPopup() {
  const bool wasBlocked = blocked_;
  blocked_ = false;
  float w = popup_.anchor.w;
  for (const auto& s : popup_.items) w = std::max(w, g_.textWidth(s, Font::Normal) + 36);
  const float fullH = float(popup_.items.size()) * kItemH + 8;
  const float h = std::min(fullH, kPopupMaxH);
  Rect r{popup_.anchor.x, popup_.anchor.b() + 3, w, h};
  // Keep it on screen: flip above the anchor when there is no room below.
  if (r.b() > screen.b() - 4 && popup_.anchor.y - h - 3 >= screen.y + 4) r.y = popup_.anchor.y - h - 3;
  r.y = std::clamp(r.y, screen.y + 4, std::max(screen.y + 4, screen.b() - h - 4));
  r.x = std::clamp(r.x, screen.x + 4, std::max(screen.x + 4, screen.r() - w - 4));
  popupRect_ = r;
  if (r.contains(in.mx, in.my) && in.wheel != 0)
    popup_.scroll = std::clamp(popup_.scroll - in.wheel * kItemH * 3, 0.f, std::max(0.f, fullH - h));
  g_.fillRound(Rect{r.x + 2, r.y + 4, r.w, r.h}, 6, rgb(0x000000, 0.45f));
  g_.fillRound(r, 6, th::panelHi);
  g_.strokeRound(r, 6, th::borderHi);
  g_.pushClip(r.inset(1));
  for (size_t i = 0; i < popup_.items.size(); ++i) {
    const Rect it{r.x + 4, r.y + 4 + float(i) * kItemH - popup_.scroll, r.w - 8, kItemH};
    if (it.b() < r.y || it.y > r.b()) continue;
    const uint64_t iid = popup_.owner ^ (0x50000 + i);
    if (!popup_.items[i].empty() && popup_.items[i][0] == L'\x2014') {  // "— Section" rows are headers
      g_.text(popup_.items[i].substr(1), Rect{it.x + 8, it.y, it.w - 12, it.h}, Font::Header, th::faint);
      continue;
    }
    const bool hov = hit(iid, it);
    pressedOn(iid);
    if (hov) g_.fillRound(it, 3, alpha(th::copper, 0.25f));
    if (int(i) == popup_.checked) g_.fillCircle(it.x + 9, it.cy(), 3, th::copper);
    g_.text(popup_.items[i], Rect{it.x + 20, it.y, it.w - 24, it.h}, Font::Normal, th::text);
    if (clickedOn(iid)) {
      popup_.result = int(i);
      popupOpen_ = false;
    }
    if (hov) cursor = IDC_HAND;
  }
  g_.popClip();
  blocked_ = wasBlocked;
}

}  // namespace alembic::win::ui
