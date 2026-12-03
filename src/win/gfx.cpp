#include "win/gfx.h"

#include <algorithm>
#include <cmath>

namespace alembic::win::ui {
namespace {

constexpr float kPi = 3.14159265358979f;

struct FontSpec {
  bool mono;
  float size;
  DWRITE_FONT_WEIGHT weight;
};

constexpr FontSpec kFontSpecs[static_cast<int>(Font::Count)] = {
    {false, 9.5f, DWRITE_FONT_WEIGHT_NORMAL},     // Tiny
    {false, 10.5f, DWRITE_FONT_WEIGHT_NORMAL},    // Small
    {false, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD}, // Label
    {false, 12.0f, DWRITE_FONT_WEIGHT_NORMAL},    // Normal
    {false, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD}, // Bold
    {false, 11.5f, DWRITE_FONT_WEIGHT_BOLD},      // Header
    {false, 17.0f, DWRITE_FONT_WEIGHT_BOLD},      // Title
    {true, 11.0f, DWRITE_FONT_WEIGHT_NORMAL},     // Mono
    {true, 10.0f, DWRITE_FONT_WEIGHT_NORMAL},     // MonoSmall
    {true, 11.5f, DWRITE_FONT_WEIGHT_BOLD},       // MonoBold
    {false, 18.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD}, // Big
    {false, 30.0f, DWRITE_FONT_WEIGHT_BOLD},      // Huge
};

}  // namespace

bool Gfx::init() {
  D2D1_FACTORY_OPTIONS opts{};
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &opts,
                               reinterpret_cast<void**>(factory_.GetAddressOf()))))
    return false;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()))))
    return false;

  // Prefer Cascadia Mono (ships with Windows 11) for numbers; Consolas otherwise.
  const wchar_t* mono = L"Consolas";
  {
    ComPtr<IDWriteFontCollection> coll;
    UINT32 idx = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(dwrite_->GetSystemFontCollection(&coll)) &&
        SUCCEEDED(coll->FindFamilyName(L"Cascadia Mono", &idx, &exists)) && exists)
      mono = L"Cascadia Mono";
  }

  for (int i = 0; i < static_cast<int>(Font::Count); ++i) {
    const FontSpec& s = kFontSpecs[i];
    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(dwrite_->CreateTextFormat(s.mono ? mono : L"Segoe UI", nullptr, s.weight, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, s.size, L"en-us", &fmt)))
      return false;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ComPtr<IDWriteInlineObject> sign;
    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmt.Get(), &sign))) {
      DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
      fmt->SetTrimming(&trim, sign.Get());
    }
    formats_[i] = fmt;
  }

  const float dashes[] = {3.0f, 3.0f};
  factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                          D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_ROUND, 10.0f,
                                                          D2D1_DASH_STYLE_CUSTOM, 0.0f),
                              dashes, 2, &dashed_);
  factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                          D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                              nullptr, 0, &roundCap_);
  const float flowDashes[] = {1.2f, 3.6f};
  for (int i = 0; i < kFlowSteps; ++i) {
    const float offset = -4.8f * static_cast<float>(i) / kFlowSteps;
    factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                            D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 10.0f,
                                                            D2D1_DASH_STYLE_CUSTOM, offset),
                                flowDashes, 2, &flow_[i]);
  }
  return true;
}

ID2D1StrokeStyle* Gfx::flow(float phase) const {
  phase -= std::floor(phase);
  int i = static_cast<int>(phase * kFlowSteps);
  if (i < 0) i = 0;
  if (i >= kFlowSteps) i = kFlowSteps - 1;
  return flow_[i].Get();
}

void Gfx::beginFrame(uint64_t frame) {
  frame_ = frame;
  if (arcCache_.size() > 1500) {
    for (auto it = arcCache_.begin(); it != arcCache_.end();) {
      if (it->second.frame + 2 < frame_)
        it = arcCache_.erase(it);
      else
        ++it;
    }
  }
  if (pathCache_.size() > 1000) {  // cables on cards being dragged leave old shapes behind
    for (auto it = pathCache_.begin(); it != pathCache_.end();) {
      if (it->second.frame + 2 < frame_)
        it = pathCache_.erase(it);
      else
        ++it;
    }
  }
  if (cache_.size() > 5000) {
    for (auto it = cache_.begin(); it != cache_.end();) {
      if (it->second.frame + 2 < frame_)
        it = cache_.erase(it);
      else
        ++it;
    }
  }
}

void Gfx::fill(const Rect& r, Color c) {
  if (r.w <= 0 || r.h <= 0) return;
  brush_->SetColor(c);
  rt_->FillRectangle(r.d2d(), brush_);
}

void Gfx::fillRound(const Rect& r, float rad, Color c) {
  if (r.w <= 0 || r.h <= 0) return;
  brush_->SetColor(c);
  rt_->FillRoundedRectangle(D2D1::RoundedRect(r.d2d(), rad, rad), brush_);
}

void Gfx::stroke(const Rect& r, Color c, float w) {
  brush_->SetColor(c);
  const float h = w * 0.5f;
  rt_->DrawRectangle(D2D1::RectF(r.x + h, r.y + h, r.r() - h, r.b() - h), brush_, w);
}

void Gfx::strokeRound(const Rect& r, float rad, Color c, float w) {
  brush_->SetColor(c);
  const float h = w * 0.5f;
  rt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.x + h, r.y + h, r.r() - h, r.b() - h), rad, rad),
                            brush_, w);
}

void Gfx::line(float x0, float y0, float x1, float y1, Color c, float w, ID2D1StrokeStyle* ss) {
  brush_->SetColor(c);
  rt_->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush_, w, ss);
}

void Gfx::fillCircle(float cx, float cy, float rad, Color c) {
  brush_->SetColor(c);
  rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), brush_);
}

void Gfx::strokeCircle(float cx, float cy, float rad, Color c, float w) {
  brush_->SetColor(c);
  rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), brush_, w);
}

void Gfx::arc(float cx, float cy, float rad, float a0, float a1, Color c, float w) {
  if (std::fabs(a1 - a0) < 1e-3f) return;
  // Geometry cache: static knobs reuse the same path every frame.
  const int k[5] = {static_cast<int>(std::lround(cx * 8)), static_cast<int>(std::lround(cy * 8)),
                    static_cast<int>(std::lround(rad * 8)), static_cast<int>(std::lround(a0 * 2000)),
                    static_cast<int>(std::lround(a1 * 2000))};
  uint64_t h = 1469598103934665603ull;
  for (int v : k) {
    h ^= static_cast<uint32_t>(v);
    h *= 1099511628211ull;
  }
  ID2D1PathGeometry* geoRaw = nullptr;
  auto it = arcCache_.find(h);
  if (it != arcCache_.end() && std::equal(k, k + 5, it->second.k)) {
    it->second.frame = frame_;
    geoRaw = it->second.geo.Get();
  } else {
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory_->CreatePathGeometry(&geo))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return;
    sink->BeginFigure(D2D1::Point2F(cx + rad * std::cos(a0), cy + rad * std::sin(a0)), D2D1_FIGURE_BEGIN_HOLLOW);
    const float sweep = a1 - a0;
    const int segs = static_cast<int>(std::ceil(std::fabs(sweep) / (kPi * 0.5f)));
    const D2D1_SWEEP_DIRECTION dir =
        sweep > 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
    for (int i = 1; i <= segs; ++i) {
      const float a = a0 + sweep * static_cast<float>(i) / static_cast<float>(segs);
      sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + rad * std::cos(a), cy + rad * std::sin(a)),
                                    D2D1::SizeF(rad, rad), 0.0f, dir, D2D1_ARC_SIZE_SMALL));
    }
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    ArcEntry e;
    std::copy(k, k + 5, e.k);
    e.geo = geo;
    e.frame = frame_;
    geoRaw = geo.Get();
    arcCache_[h] = std::move(e);
  }
  brush_->SetColor(c);
  rt_->DrawGeometry(geoRaw, brush_, w, roundCap_.Get());
}

void Gfx::bezier(D2D1_POINT_2F p0, D2D1_POINT_2F c1, D2D1_POINT_2F c2, D2D1_POINT_2F p3, Color c, float w,
                 ID2D1StrokeStyle* ss) {
  ComPtr<ID2D1PathGeometry> geo;
  if (FAILED(factory_->CreatePathGeometry(&geo))) return;
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(geo->Open(&sink))) return;
  sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
  sink->AddBezier(D2D1::BezierSegment(c1, c2, p3));
  sink->EndFigure(D2D1_FIGURE_END_OPEN);
  sink->Close();
  brush_->SetColor(c);
  rt_->DrawGeometry(geo.Get(), brush_, w, ss ? ss : roundCap_.Get());
}

void Gfx::polyline(const D2D1_POINT_2F* pts, size_t n, Color c, float w) {
  if (n < 2) return;
  ComPtr<ID2D1PathGeometry> geo;
  if (FAILED(factory_->CreatePathGeometry(&geo))) return;
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(geo->Open(&sink))) return;
  sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_HOLLOW);
  sink->AddLines(pts + 1, static_cast<UINT32>(n - 1));
  sink->EndFigure(D2D1_FIGURE_END_OPEN);
  sink->Close();
  brush_->SetColor(c);
  rt_->DrawGeometry(geo.Get(), brush_, w, roundCap_.Get());
}

void Gfx::strokePath(D2D1_POINT_2F start, const PathPiece* pieces, size_t n, Color c, float w,
                     ID2D1StrokeStyle* ss) {
  if (n == 0) return;
  // Key: the shape to 1/8 unit.
  auto q = [](float v) { return static_cast<int32_t>(std::lround(std::clamp(v, -1e6f, 1e6f) * 8.0f)); };
  pathKey_.clear();
  pathKey_.push_back(q(start.x));
  pathKey_.push_back(q(start.y));
  for (size_t i = 0; i < n; ++i) {
    const PathPiece& p = pieces[i];
    pathKey_.push_back(p.line ? 1 : 0);
    if (!p.line) {
      pathKey_.push_back(q(p.c1.x));
      pathKey_.push_back(q(p.c1.y));
      pathKey_.push_back(q(p.c2.x));
      pathKey_.push_back(q(p.c2.y));
    }
    pathKey_.push_back(q(p.to.x));
    pathKey_.push_back(q(p.to.y));
  }
  uint64_t h = 1469598103934665603ull;
  for (int32_t v : pathKey_) {
    h ^= static_cast<uint32_t>(v);
    h *= 1099511628211ull;
  }
  ID2D1PathGeometry* geoRaw = nullptr;
  auto it = pathCache_.find(h);
  if (it != pathCache_.end() && it->second.k == pathKey_) {
    it->second.frame = frame_;
    geoRaw = it->second.geo.Get();
  } else {
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory_->CreatePathGeometry(&geo))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return;
    sink->BeginFigure(start, D2D1_FIGURE_BEGIN_HOLLOW);
    for (size_t i = 0; i < n; ++i) {
      const PathPiece& p = pieces[i];
      if (p.line)
        sink->AddLine(p.to);
      else
        sink->AddBezier(D2D1::BezierSegment(p.c1, p.c2, p.to));
    }
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) return;
    PathEntry& e = pathCache_[h];
    e.k = pathKey_;
    e.geo = geo;
    e.frame = frame_;
    geoRaw = geo.Get();
  }
  brush_->SetColor(c);
  rt_->DrawGeometry(geoRaw, brush_, w, ss ? ss : roundCap_.Get());
}

void Gfx::fillPolygon(const D2D1_POINT_2F* pts, size_t n, Color c) {
  if (n < 3) return;
  ComPtr<ID2D1PathGeometry> geo;
  if (FAILED(factory_->CreatePathGeometry(&geo))) return;
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(geo->Open(&sink))) return;
  sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
  sink->AddLines(pts + 1, static_cast<UINT32>(n - 1));
  sink->EndFigure(D2D1_FIGURE_END_CLOSED);
  sink->Close();
  brush_->SetColor(c);
  rt_->FillGeometry(geo.Get(), brush_);
}

namespace {
uint32_t pack(Color c) {
  auto q = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
  return (q(c.r) << 24) | (q(c.g) << 16) | (q(c.b) << 8) | q(c.a);
}
}  // namespace

ID2D1LinearGradientBrush* Gfx::gradient(Color a, Color b) {
  const uint64_t key = (static_cast<uint64_t>(pack(a)) << 32) | pack(b);
  auto it = gradCache_.find(key);
  if (it != gradCache_.end()) return it->second.Get();
  if (gradCache_.size() > 256) gradCache_.clear();
  D2D1_GRADIENT_STOP stops[2] = {{0.0f, a}, {1.0f, b}};
  ComPtr<ID2D1GradientStopCollection> coll;
  if (FAILED(rt_->CreateGradientStopCollection(stops, 2, &coll))) return nullptr;
  ComPtr<ID2D1LinearGradientBrush> br;
  if (FAILED(rt_->CreateLinearGradientBrush(
          D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 1)), coll.Get(), &br)))
    return nullptr;
  ID2D1LinearGradientBrush* raw = br.Get();
  gradCache_.emplace(key, std::move(br));
  return raw;
}

void Gfx::fillGradientV(const Rect& r, Color top, Color bottom) {
  if (r.w <= 0 || r.h <= 0) return;
  ID2D1LinearGradientBrush* b = gradient(top, bottom);
  if (!b) return;
  b->SetStartPoint(D2D1::Point2F(r.x, r.y));
  b->SetEndPoint(D2D1::Point2F(r.x, r.b()));
  rt_->FillRectangle(r.d2d(), b);
}

void Gfx::fillGradientH(const Rect& r, Color left, Color right) {
  if (r.w <= 0 || r.h <= 0) return;
  ID2D1LinearGradientBrush* b = gradient(left, right);
  if (!b) return;
  b->SetStartPoint(D2D1::Point2F(r.x, r.y));
  b->SetEndPoint(D2D1::Point2F(r.r(), r.y));
  rt_->FillRectangle(r.d2d(), b);
}

IDWriteTextLayout* Gfx::layout(std::wstring_view s, Font f, float w, float h, HA ha, VA va) {
  w = std::max(w, 1.0f);
  h = std::max(h, 1.0f);
  key_.assign(s.data(), s.size());
  key_ += L'\x1F';
  key_ += static_cast<wchar_t>(0x100 + static_cast<int>(f) * 16 + static_cast<int>(ha) * 4 + static_cast<int>(va));
  key_ += static_cast<wchar_t>(std::min(65000, static_cast<int>(w * 2.0f)) + 1);
  key_ += static_cast<wchar_t>(std::min(65000, static_cast<int>(h * 2.0f)) + 1);
  auto it = cache_.find(key_);
  if (it != cache_.end()) {
    it->second.frame = frame_;
    return it->second.layout.Get();
  }
  ComPtr<IDWriteTextLayout> lay;
  if (FAILED(dwrite_->CreateTextLayout(s.data(), static_cast<UINT32>(s.size()), formats_[static_cast<int>(f)].Get(),
                                       w, h, &lay)))
    return nullptr;
  lay->SetTextAlignment(ha == HA::L   ? DWRITE_TEXT_ALIGNMENT_LEADING
                        : ha == HA::C ? DWRITE_TEXT_ALIGNMENT_CENTER
                                      : DWRITE_TEXT_ALIGNMENT_TRAILING);
  lay->SetParagraphAlignment(va == VA::T   ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR
                             : va == VA::C ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                                           : DWRITE_PARAGRAPH_ALIGNMENT_FAR);
  IDWriteTextLayout* raw = lay.Get();
  cache_.emplace(key_, Entry{std::move(lay), frame_});
  return raw;
}

void Gfx::text(std::wstring_view s, const Rect& r, Font f, Color c, HA ha, VA va) {
  if (s.empty() || r.w <= 1 || r.h <= 1) return;
  IDWriteTextLayout* lay = layout(s, f, r.w, r.h, ha, va);
  if (!lay) return;
  brush_->SetColor(c);
  rt_->DrawTextLayout(D2D1::Point2F(r.x, r.y), lay, brush_, D2D1_DRAW_TEXT_OPTIONS_NONE);
}

ComPtr<IDWriteTextLayout> Gfx::makeLayout(std::wstring_view s, Font f, float w, float h, HA ha, VA va) {
  ComPtr<IDWriteTextLayout> lay;
  if (FAILED(dwrite_->CreateTextLayout(s.data(), static_cast<UINT32>(s.size()), formats_[static_cast<int>(f)].Get(),
                                       std::max(w, 1.0f), std::max(h, 1.0f), &lay)))
    return nullptr;
  lay->SetTextAlignment(ha == HA::L   ? DWRITE_TEXT_ALIGNMENT_LEADING
                        : ha == HA::C ? DWRITE_TEXT_ALIGNMENT_CENTER
                                      : DWRITE_TEXT_ALIGNMENT_TRAILING);
  lay->SetParagraphAlignment(va == VA::T   ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR
                             : va == VA::C ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                                           : DWRITE_PARAGRAPH_ALIGNMENT_FAR);
  return lay;
}

void Gfx::drawLayout(IDWriteTextLayout* lay, float x, float y, Color c) {
  if (!lay) return;
  brush_->SetColor(c);
  rt_->DrawTextLayout(D2D1::Point2F(x, y), lay, brush_, D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float Gfx::textWidth(std::wstring_view s, Font f) {
  if (s.empty()) return 0;
  IDWriteTextLayout* lay = layout(s, f, 4000.0f, 40.0f, HA::L, VA::T);
  if (!lay) return 0;
  DWRITE_TEXT_METRICS m{};
  lay->GetMetrics(&m);
  return m.widthIncludingTrailingWhitespace;
}

void Gfx::pushClip(const Rect& r) { rt_->PushAxisAlignedClip(r.d2d(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE); }
void Gfx::popClip() { rt_->PopAxisAlignedClip(); }

}  // namespace alembic::win::ui
