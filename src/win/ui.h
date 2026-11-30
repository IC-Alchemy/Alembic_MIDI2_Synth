#pragma once
// A small immediate-mode UI on top of Gfx: every frame the app draws its
// widgets and each widget reads the mouse. The widget the mouse was over at
// the end of the last frame is "hot" (the last one drawn wins, so popups drawn
// late sit on top); pressing a hot widget makes it "active" until release.

#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "win/gfx.h"

namespace alembic::win::ui {

// "Alembic" theme: dark glass with a copper accent. Module categories, cable
// kinds and meters each get their own hue; nothing else uses those hues.
namespace th {
constexpr Color bg = rgb(0x0B0D11);
constexpr Color panel = rgb(0x13161C);
constexpr Color panelHi = rgb(0x1A1E26);
constexpr Color inset = rgb(0x090B0E);
constexpr Color border = rgb(0x252A34);
constexpr Color borderHi = rgb(0x3A4150);
constexpr Color text = rgb(0xEBEEF3);
constexpr Color dim = rgb(0x9AA3B2);
constexpr Color faint = rgb(0x5F6878);
constexpr Color ghost = rgb(0x2A303B);
constexpr Color grid = rgb(0x161A21);

constexpr Color copper = rgb(0xE08A4C);  // brand accent, selection
constexpr Color glass = rgb(0x5FD4E6);   // values, sliders
constexpr Color ok = rgb(0x58D68D);
constexpr Color warn = rgb(0xF2C14E);
constexpr Color bad = rgb(0xFF5A5A);
constexpr Color ci = rgb(0x7FA9D6);      // MIDI-CI
constexpr Color mod = rgb(0xB58CFF);     // modulation routes

// Cables by the kind of the output they leave.
constexpr Color cableAudio = rgb(0xE8A06A);
constexpr Color cableCv = rgb(0xB58CFF);
constexpr Color cableGate = rgb(0x58D68D);
constexpr Color cablePitch = rgb(0xF2D06B);

inline Color category(std::string_view c) {
  if (c == "I/O") return rgb(0x8E98A8);
  if (c == "Sources") return rgb(0xF2B84B);
  if (c == "Physical") return rgb(0xD9774B);
  if (c == "Filters") return rgb(0x5AB8F0);
  if (c == "Shapers") return rgb(0xE45F8C);
  if (c == "Envelopes") return rgb(0x58D68D);
  if (c == "Modulation") return rgb(0xA483F2);
  if (c == "Utility") return rgb(0x7F8C9D);
  if (c == "Sequencing") return rgb(0xE6D35C);
  if (c == "Effects") return rgb(0x4FD1C5);
  if (c == "Dynamics") return rgb(0x5C8CF2);
  return rgb(0x8E98A8);
}
}  // namespace th

struct Input {
  float mx = -1e4f, my = -1e4f;
  bool down = false, pressed = false, released = false, dbl = false;
  // Right and middle buttons: held state plus one-frame press/release edges.
  bool rdown = false, rpressed = false, rreleased = false;
  bool mdown = false, mpressed = false, mreleased = false;
  float wheel = 0;
  bool shift = false, ctrl = false, alt = false;
};

inline uint64_t id(std::string_view s, uint64_t salt = 0) {
  uint64_t h = 1469598103934665603ull ^ (salt * 0x9E3779B97F4A7C15ull);
  for (char c : s) {
    h ^= uint8_t(c);
    h *= 1099511628211ull;
  }
  return h | 1;  // never 0
}

struct Popup {
  uint64_t owner = 0;
  Rect anchor;
  std::vector<std::wstring> items;
  int checked = -1;
  int result = -1;  // set when an item is clicked, read by the owner next frame
  float scroll = 0;
};

enum class KnobDrag { Standard, Envelope };

class Ui {
 public:
  explicit Ui(Gfx& g) : g_(g) {}
  Gfx& g() { return g_; }

  Input in;
  double time = 0;
  float dt = 0.016f;
  LPCWSTR cursor = IDC_ARROW;

  void beginFrame();
  void endFrame();  // draws the open popup

  // Hot/active bookkeeping.
  bool hit(uint64_t wid, const Rect& r);  // registers r as wid's area; true if hot
  bool isHot(uint64_t wid) const { return hot_ == wid; }
  bool isActive(uint64_t wid) const { return active_ == wid; }
  bool pressedOn(uint64_t wid);            // press began on wid this frame (makes it active)
  bool clickedOn(uint64_t wid);            // released on wid after pressing it
  bool anyActive() const { return active_ != 0; }
  void setActive(uint64_t wid) { active_ = wid; }
  void clearActive() { active_ = 0; }
  bool mouseBlocked() const { return blocked_; }
  bool rightClickedOn(uint64_t wid) { return in.rpressed && hot_ == wid; }
  // Widgets only take the mouse inside this rect (for scrolled, clipped lists).
  void setHitClip(const Rect& r) { hitClip_ = r; hasHitClip_ = true; }
  void clearHitClip() { hasHitClip_ = false; }

  // Drag helpers for the active widget.
  float dragStartX = 0, dragStartY = 0, dragStartValue = 0;

  // Widgets. Return true when the user changed something.
  bool button(uint64_t wid, const Rect& r, std::wstring_view label, bool primary = false, bool enabled = true);
  bool chip(uint64_t wid, const Rect& r, std::wstring_view label, bool on, Color color);
  // A horizontal parameter bar. `norm` 0..1; `def` for double-click reset.
  bool slider(uint64_t wid, const Rect& r, float& norm, float def, std::wstring_view label, std::wstring_view value,
              Color color = th::glass, float modDepth = 0);
  // Vertical fader. The rect is the travel of the cap's center.
  bool fader(uint64_t wid, const Rect& travel, float& norm, float def, Color color,
             bool adjustable = true, float live = -1.f);
  bool knob(uint64_t wid, float cx, float cy, float rad, float& norm, float def, Color color, bool dim = false,
            bool allowWheel = true, KnobDrag drag = KnobDrag::Standard);
  // A drop-down: shows `label`; returns the index picked from `items`, or -1.
  int dropdown(uint64_t wid, const Rect& r, std::wstring_view label, const std::vector<std::wstring>& items,
               int checked = -1);
  int segmented(uint64_t wid, const Rect& r, const std::vector<std::wstring>& items, int selected);
  // A context menu opened by the caller (e.g. on right-click). The result
  // arrives on a later frame through menuResult(owner).
  void openMenu(uint64_t owner, const Rect& anchor, std::vector<std::wstring> items, int checked = -1);
  int menuResult(uint64_t owner);
  bool menuOpen(uint64_t owner) const { return popupOpen_ && popup_.owner == owner; }
  bool dismissPopup();
  // The visible area; popups are kept inside it.
  Rect screen{0, 0, 1e6f, 1e6f};

  void tooltip(const std::wstring& text) { tip_ = text; }

  // Panel chrome.
  void panelBox(const Rect& r, std::wstring_view title = {}, Color accent = th::copper);

 private:
  void drawPopup();

  Gfx& g_;
  uint64_t hot_ = 0, hotNext_ = 0, active_ = 0;
  bool blocked_ = false;
  Popup popup_;
  bool popupOpen_ = false;
  Rect popupRect_;
  Rect hitClip_;
  bool hasHitClip_ = false;
  uint64_t knobDragId_ = 0;
  float knobDragY_ = 0, knobDragValue_ = 0;
  std::wstring tip_;
  double tipSince_ = 0;
  uint64_t tipHot_ = 0;
};

}  // namespace alembic::win::ui
