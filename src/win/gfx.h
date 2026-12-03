#pragma once
// Thin Direct2D / DirectWrite drawing layer (ported from MIDI2Sound).
// All coordinates are in "virtual units" (the main window applies a uniform
// scale transform), so panels never deal with DPI or window size directly.
// Only one device-dependent resource (a solid brush) is used, which lets the
// same drawing code target the HWND render target or a WIC bitmap (screenshots).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace alembic::win::ui {

using Microsoft::WRL::ComPtr;
using Color = D2D1_COLOR_F;

constexpr Color rgb(uint32_t hex, float a = 1.0f) {
  return Color{static_cast<float>((hex >> 16) & 0xFF) / 255.0f, static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
               static_cast<float>(hex & 0xFF) / 255.0f, a};
}
constexpr Color alpha(Color c, float a) { return Color{c.r, c.g, c.b, c.a * a}; }
constexpr Color mix(Color a, Color b, float t) {
  return Color{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  float r() const { return x + w; }
  float b() const { return y + h; }
  float cx() const { return x + w * 0.5f; }
  float cy() const { return y + h * 0.5f; }
  bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
  Rect inset(float d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
  Rect inset(float dx, float dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
  D2D1_RECT_F d2d() const { return D2D1::RectF(x, y, x + w, y + h); }
};

// Layout helpers: slice a piece off a rect (mutating it) and return the slice.
inline Rect cutTop(Rect& r, float h, float gap = 0) {
  Rect s{r.x, r.y, r.w, h};
  r.y += h + gap;
  r.h -= h + gap;
  return s;
}
inline Rect cutBottom(Rect& r, float h, float gap = 0) {
  Rect s{r.x, r.b() - h, r.w, h};
  r.h -= h + gap;
  return s;
}
inline Rect cutLeft(Rect& r, float w, float gap = 0) {
  Rect s{r.x, r.y, w, r.h};
  r.x += w + gap;
  r.w -= w + gap;
  return s;
}
inline Rect cutRight(Rect& r, float w, float gap = 0) {
  Rect s{r.r() - w, r.y, w, r.h};
  r.w -= w + gap;
  return s;
}

enum class Font : int {
  Tiny,       // 9.5  regular
  Small,      // 10.5 regular
  Label,      // 11   semibold
  Normal,     // 12   regular
  Bold,       // 12   semibold
  Header,     // 11.5 bold (section headers)
  Title,      // 17   bold
  Mono,       // 11   monospace
  MonoSmall,  // 10   monospace
  MonoBold,   // 11.5 monospace bold
  Big,        // 18   semibold
  Huge,       // 30   bold
  Count
};
enum class HA { L, C, R };
enum class VA { T, C, B };

// One piece of a path drawn by Gfx::strokePath: a straight line or a cubic to `to`.
struct PathPiece {
  D2D1_POINT_2F c1, c2, to;
  bool line;
};

class Gfx {
 public:
  bool init();

  ID2D1Factory* factory() const { return factory_.Get(); }
  IDWriteFactory* dwrite() const { return dwrite_.Get(); }

  void setTarget(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush) {
    if (rt != gradOwner_) {
      gradCache_.clear();
      gradOwner_ = rt;
    }
    rt_ = rt;
    brush_ = brush;
  }
  // Drop device-dependent caches (call when the render target is released).
  void resetDeviceResources() {
    gradCache_.clear();
    gradOwner_ = nullptr;
  }
  ID2D1RenderTarget* rt() const { return rt_; }
  void beginFrame(uint64_t frame);

  void fill(const Rect& r, Color c);
  void fillRound(const Rect& r, float rad, Color c);
  void stroke(const Rect& r, Color c, float w = 1.0f);
  void strokeRound(const Rect& r, float rad, Color c, float w = 1.0f);
  void line(float x0, float y0, float x1, float y1, Color c, float w = 1.0f, ID2D1StrokeStyle* ss = nullptr);
  void fillCircle(float cx, float cy, float rad, Color c);
  void strokeCircle(float cx, float cy, float rad, Color c, float w = 1.0f);
  // Arc from angle a0 to a1 (radians, screen coordinates: 0 = east, +pi/2 = south).
  void arc(float cx, float cy, float rad, float a0, float a1, Color c, float w);
  void bezier(D2D1_POINT_2F p0, D2D1_POINT_2F c1, D2D1_POINT_2F c2, D2D1_POINT_2F p3, Color c, float w,
              ID2D1StrokeStyle* ss = nullptr);
  void polyline(const D2D1_POINT_2F* pts, size_t n, Color c, float w);
  // Strokes `start` then `pieces` as one open figure, so dashes and joins run on round
  // corners unbroken (round joins and caps unless `ss` says otherwise). Geometries are
  // cached by shape, so drawing one path several times, or every frame, builds it once.
  void strokePath(D2D1_POINT_2F start, const PathPiece* pieces, size_t n, Color c, float w,
                  ID2D1StrokeStyle* ss = nullptr);
  void fillPolygon(const D2D1_POINT_2F* pts, size_t n, Color c);
  void fillGradientV(const Rect& r, Color top, Color bottom);
  void fillGradientH(const Rect& r, Color left, Color right);

  void text(std::wstring_view s, const Rect& r, Font f, Color c, HA ha = HA::L, VA va = VA::C);
  float textWidth(std::wstring_view s, Font f);
  // Uncached layout for callers that keep their own cache (e.g. monitor rows).
  ComPtr<IDWriteTextLayout> makeLayout(std::wstring_view s, Font f, float w, float h, HA ha, VA va);
  void drawLayout(IDWriteTextLayout* lay, float x, float y, Color c);

  void pushClip(const Rect& r);
  void popClip();

  ID2D1StrokeStyle* dashed() const { return dashed_.Get(); }
  ID2D1StrokeStyle* roundCap() const { return roundCap_.Get(); }
  // Dashed style whose offset is phase (0..1 of one dash period) -> animated "flow".
  ID2D1StrokeStyle* flow(float phase) const;

  size_t textCacheSize() const { return cache_.size(); }

 private:
  IDWriteTextLayout* layout(std::wstring_view s, Font f, float w, float h, HA ha, VA va);
  ID2D1LinearGradientBrush* gradient(Color a, Color b);

  ComPtr<ID2D1Factory> factory_;
  ComPtr<IDWriteFactory> dwrite_;
  ComPtr<IDWriteTextFormat> formats_[static_cast<int>(Font::Count)];
  ComPtr<ID2D1StrokeStyle> dashed_, roundCap_;
  static constexpr int kFlowSteps = 24;
  ComPtr<ID2D1StrokeStyle> flow_[kFlowSteps];
  ID2D1RenderTarget* rt_ = nullptr;
  ID2D1SolidColorBrush* brush_ = nullptr;
  ID2D1RenderTarget* gradOwner_ = nullptr;
  std::unordered_map<uint64_t, ComPtr<ID2D1LinearGradientBrush>> gradCache_;

  struct Entry {
    ComPtr<IDWriteTextLayout> layout;
    uint64_t frame = 0;
  };
  struct ArcEntry {
    int k[5];
    ComPtr<ID2D1PathGeometry> geo;
    uint64_t frame = 0;
  };
  std::unordered_map<uint64_t, ArcEntry> arcCache_;
  struct PathEntry {
    std::vector<int32_t> k;  // the quantised shape, to rule out hash collisions
    ComPtr<ID2D1PathGeometry> geo;
    uint64_t frame = 0;
  };
  std::unordered_map<uint64_t, PathEntry> pathCache_;
  std::vector<int32_t> pathKey_;  // scratch
  std::unordered_map<std::wstring, Entry> cache_;
  std::wstring key_;
  uint64_t frame_ = 0;
};

}  // namespace alembic::win::ui
