// render.hpp: Direct2D (software) + DirectWrite rendering for per-pixel-alpha
// layered windows. Draft for native/render.hpp; include after host.hpp.
// Link with: -ld2d1 -ldwrite
#pragma once
#include <windows.h>

#include <algorithm>
#include <d2d1.h>
#include <dwrite.h>
#include <string>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

namespace gfx {

inline ComPtr<ID2D1Factory> d2d;
inline ComPtr<IDWriteFactory> dw;
inline ComPtr<IDWriteTypography> tnum; // tabular figures for every layout
inline ComPtr<ID2D1StrokeStyle> roundStroke;
inline ComPtr<IDWriteTextFormat> fStrip, fStripBold, fBody, fSmall, fTitle, fKpi;

inline ComPtr<IDWriteTextFormat> makeFormat(const wchar_t *family, float size,
                                            DWRITE_FONT_WEIGHT weight) {
  ComPtr<IDWriteTextFormat> f;
  if (FAILED(dw->CreateTextFormat(family, nullptr, weight,
                                  DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, size, L"zh-cn",
                                  &f)))
    return nullptr;
  f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
  return f;
}

inline bool init() {
  D2D1_FACTORY_OPTIONS opts{};
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                               __uuidof(ID2D1Factory), &opts,
                               reinterpret_cast<void **>(d2d.GetAddressOf()))))
    return false;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                 __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown **>(dw.GetAddressOf()))))
    return false;
  const wchar_t *family = L"Segoe UI";
  ComPtr<IDWriteFontCollection> fonts;
  if (SUCCEEDED(dw->GetSystemFontCollection(&fonts, FALSE))) {
    UINT32 index{};
    BOOL exists{};
    if (SUCCEEDED(fonts->FindFamilyName(L"Segoe UI Variable Text", &index,
                                        &exists)) &&
        exists)
      family = L"Segoe UI Variable Text";
  }
  fStrip = makeFormat(family, 11.5f, DWRITE_FONT_WEIGHT_REGULAR);
  fStripBold = makeFormat(family, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
  fBody = makeFormat(family, 12.f, DWRITE_FONT_WEIGHT_REGULAR);
  fSmall = makeFormat(family, 11.f, DWRITE_FONT_WEIGHT_REGULAR);
  fTitle = makeFormat(family, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
  fKpi = makeFormat(family, 18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
  if (SUCCEEDED(dw->CreateTypography(&tnum)))
    tnum->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
  D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
      D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
      D2D1_LINE_JOIN_ROUND);
  d2d->CreateStrokeStyle(sp, nullptr, 0, &roundStroke);
  return fStrip && fBody && fSmall && fTitle && fKpi && fStripBold;
}

inline void shutdown() {
  fStrip.Reset(); fStripBold.Reset(); fBody.Reset(); fSmall.Reset();
  fTitle.Reset(); fKpi.Reset(); tnum.Reset(); roundStroke.Reset();
  dw.Reset(); d2d.Reset();
}

// ---------------------------------------------------------------- palette
inline D2D1_COLOR_F rgb(UINT32 v, float a = 1.f) {
  return {((v >> 16) & 255) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, a};
}

struct Palette {
  D2D1_COLOR_F surface, subtle, line, text, text2, text3, accent, accentSoft,
      warn, danger, track, hover, shadow;
  float shadowPeak;
};

inline Palette palette(bool light) {
  if (light)
    return {rgb(0xFFFFFF), rgb(0xF4F4F5), rgb(0x0D0D0D, .08f), rgb(0x0D0D0D),
            rgb(0x5D5D5D), rgb(0x8F8F8F), rgb(0x2F6FEB), rgb(0x2F6FEB, .12f),
            rgb(0xB45309), rgb(0xDC2626), rgb(0x0D0D0D, .08f),
            rgb(0x0D0D0D, .06f), rgb(0x000000), .10f};
  return {rgb(0x2B2B2B), rgb(0x353535), rgb(0xFFFFFF, .08f), rgb(0xECECEC),
          rgb(0xB4B4B4), rgb(0x8A8A8A), rgb(0x6EA8FE), rgb(0x6EA8FE, .16f),
          rgb(0xFBBF24), rgb(0xF87171), rgb(0xFFFFFF, .10f),
          rgb(0xFFFFFF, .08f), rgb(0x000000), .38f};
}

// Context-ratio color: accent < 80%, warn >= 80%, danger >= 90%.
inline D2D1_COLOR_F levelColor(const Palette &p, double ratio) {
  return ratio >= .9 ? p.danger : ratio >= .8 ? p.warn : p.accent;
}

// ---------------------------------------------------------------- text
inline ComPtr<IDWriteTextLayout> layout(const std::wstring &s,
                                        IDWriteTextFormat *f,
                                        float maxW = 4096.f,
                                        float h = 20.f) {
  ComPtr<IDWriteTextLayout> l;
  if (FAILED(dw->CreateTextLayout(s.c_str(), UINT32(s.size()), f, maxW, h, &l)))
    return nullptr;
  if (tnum)
    l->SetTypography(tnum.Get(), {0, UINT32(s.size())});
  return l;
}

inline float measure(const std::wstring &s, IDWriteTextFormat *f) {
  auto l = layout(s, f);
  DWRITE_TEXT_METRICS m{};
  if (!l || FAILED(l->GetMetrics(&m)))
    return 0.f;
  return m.widthIncludingTrailingWhitespace;
}

enum class Align { Left, Right, Center };

// Draws s in box [x, x+w] x [y, y+h], vertically centered. Returns drawn width.
inline float text(ID2D1RenderTarget *rt, const std::wstring &s,
                  IDWriteTextFormat *f, float x, float y, float w, float h,
                  D2D1_COLOR_F c, Align a = Align::Left, bool ellipsis = false) {
  auto l = layout(s, f, w, h);
  if (!l)
    return 0.f;
  l->SetTextAlignment(a == Align::Right    ? DWRITE_TEXT_ALIGNMENT_TRAILING
                      : a == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                                           : DWRITE_TEXT_ALIGNMENT_LEADING);
  if (ellipsis) {
    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    ComPtr<IDWriteInlineObject> sign;
    dw->CreateEllipsisTrimmingSign(l.Get(), &sign);
    l->SetTrimming(&trim, sign.Get());
  }
  ComPtr<ID2D1SolidColorBrush> b;
  if (FAILED(rt->CreateSolidColorBrush(c, &b))) return 0.f;
  rt->DrawTextLayout({x, y}, l.Get(), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
  DWRITE_TEXT_METRICS m{};
  l->GetMetrics(&m);
  return m.widthIncludingTrailingWhitespace;
}

// ---------------------------------------------------------------- shapes
inline void fillRound(ID2D1RenderTarget *rt, D2D1_RECT_F r, float radius,
                      D2D1_COLOR_F c) {
  ComPtr<ID2D1SolidColorBrush> b;
  if (FAILED(rt->CreateSolidColorBrush(c, &b))) return;
  rt->FillRoundedRectangle({r, radius, radius}, b.Get());
}

// Hairline = one physical pixel; rect is inset by half a pixel for crispness.
inline void strokeRound(ID2D1RenderTarget *rt, D2D1_RECT_F r, float radius,
                        D2D1_COLOR_F c, float dpi) {
  float px = 96.f / dpi, h = px / 2;
  ComPtr<ID2D1SolidColorBrush> b;
  if (FAILED(rt->CreateSolidColorBrush(c, &b))) return;
  rt->DrawRoundedRectangle(
      {{r.left + h, r.top + h, r.right - h, r.bottom - h}, radius, radius},
      b.Get(), px);
}

inline void hline(ID2D1RenderTarget *rt, float x0, float x1, float y,
                  D2D1_COLOR_F c, float dpi) {
  float px = 96.f / dpi;
  ComPtr<ID2D1SolidColorBrush> b;
  if (FAILED(rt->CreateSolidColorBrush(c, &b))) return;
  rt->FillRectangle({x0, y, x1, y + px}, b.Get());
}

inline void dot(ID2D1RenderTarget *rt, float cx, float cy, float d,
                D2D1_COLOR_F c) {
  ComPtr<ID2D1SolidColorBrush> b;
  if (FAILED(rt->CreateSolidColorBrush(c, &b))) return;
  rt->FillEllipse({{cx, cy}, d / 2, d / 2}, b.Get());
}

// Capsule progress bar; ratio clamped to [0,1], fill at least the cap width.
inline void bar(ID2D1RenderTarget *rt, float x, float y, float w, float h,
                double ratio, D2D1_COLOR_F track, D2D1_COLOR_F fill) {
  fillRound(rt, {x, y, x + w, y + h}, h / 2, track);
  if (ratio <= 0)
    return;
  float fw = float(std::min(1.0, ratio)) * w;
  fw = std::max(fw, h);
  fillRound(rt, {x, y, x + fw, y + h}, h / 2, fill);
}

// Chevron centered at (cx, cy); 8 x 4 DIP, stroke 1.5, round caps/joins.
inline void chevron(ID2D1RenderTarget *rt, float cx, float cy, bool up,
                    D2D1_COLOR_F c) {
  float dy = up ? -2.f : 2.f;
  ComPtr<ID2D1SolidColorBrush> b;
  if (FAILED(rt->CreateSolidColorBrush(c, &b))) return;
  rt->DrawLine({cx - 4, cy - dy}, {cx, cy + dy}, b.Get(), 1.5f, roundStroke.Get());
  rt->DrawLine({cx, cy + dy}, {cx + 4, cy - dy}, b.Get(), 1.5f, roundStroke.Get());
}

// Soft shadow made of stacked translucent rounded rects (linear falloff).
// Draw before the card; the opaque card covers the inner part.
inline void shadow(ID2D1RenderTarget *rt, D2D1_RECT_F card, float radius,
                   const Palette &p, float spread = 8.f, float offsetY = 2.f) {
  int layers = int(spread);
  float a = p.shadowPeak / layers;
  for (int i = layers; i >= 1; --i) {
    D2D1_RECT_F r{card.left - i, card.top - i + offsetY, card.right + i,
                  card.bottom + i + offsetY};
    fillRound(rt, r, radius + i, {p.shadow.r, p.shadow.g, p.shadow.b, a});
  }
}

// ---------------------------------------------------------------- surface
// Off-screen 32bpp premultiplied DIB + software D2D DC render target,
// presented with UpdateLayeredWindow (per-pixel alpha).
struct Surface {
  HDC mem{};
  HBITMAP bmp{}, old{};
  void *bits{};
  int w{}, h{};
  ComPtr<ID2D1DCRenderTarget> rt;

  void release() {
    rt.Reset();
    if (mem && old) SelectObject(mem, old);
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    mem = nullptr; bmp = old = nullptr; bits = nullptr; w = h = 0;
  }
  ~Surface() { release(); }

  bool ensure(int width, int height) {
    if (mem && width == w && height == h)
      return true;
    release();
    mem = CreateCompatibleDC(nullptr);
    if (!mem) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) { release(); return false; }
    old = HBITMAP(SelectObject(mem, bmp));
    if (!old || old == HGDI_ERROR) {
      old = nullptr;
      release();
      return false;
    }
    w = width; h = height;
    return true;
  }

  // Returns the render target ready for drawing in DIPs, or nullptr.
  ID2D1RenderTarget *begin(int width, int height, int dpi) {
    if (width <= 0 || height <= 0 || !ensure(width, height))
      return nullptr;
    if (!rt) {
      auto props = D2D1::RenderTargetProperties(
          D2D1_RENDER_TARGET_TYPE_SOFTWARE,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                            D2D1_ALPHA_MODE_PREMULTIPLIED));
      if (FAILED(d2d->CreateDCRenderTarget(&props, &rt)))
        return nullptr;
      rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    RECT r{0, 0, width, height};
    if (FAILED(rt->BindDC(mem, &r)))
      return nullptr;
    rt->SetDpi(float(dpi), float(dpi));
    rt->BeginDraw();
    rt->Clear({0, 0, 0, 0});
    return rt.Get();
  }

  bool end() {
    HRESULT hr = rt->EndDraw();
    if (FAILED(hr)) { rt.Reset(); return false; }
    GdiFlush();
    return true;
  }

  // Zero out nearly transparent pixels so they become hit-test transparent.
  void clampAlpha(BYTE minimum) {
    auto *p = static_cast<UINT32 *>(bits);
    for (int i = 0, n = w * h; i < n; ++i)
      if ((p[i] >> 24) < minimum) p[i] = 0;
  }

  bool present(HWND hwnd, int x, int y, BYTE alpha) {
    HDC screen = GetDC(nullptr);
    POINT dst{x, y}, src{0, 0};
    SIZE size{w, h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
    BOOL ok = UpdateLayeredWindow(hwnd, screen, &dst, &size, mem, &src, 0, &bf,
                                  ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    return ok != FALSE;
  }

  // Blend-only update (fade animation / opacity change) without repainting.
  static void setAlpha(HWND hwnd, BYTE alpha) {
    BLENDFUNCTION bf{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd, nullptr, nullptr, nullptr, nullptr, nullptr, 0,
                        &bf, ULW_ALPHA);
  }
};

} // namespace gfx
