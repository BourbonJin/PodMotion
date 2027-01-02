// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include <windows.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string_view>

#include "client_theme.hpp"

namespace client_ui {
enum class Icon : std::uint8_t {
    moon,
    sun,
    auto_theme,
    refresh,
    chevron_down,
    copy,
    check,
    external,
};

enum class Align : std::uint8_t {
    left,
    center,
    right,
};

template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    void reset() noexcept {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

    T* get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }
    T** put() noexcept {
        reset();
        return &ptr_;
    }

private:
    T* ptr_ = nullptr;
};

inline D2D1_COLOR_F d2d_color(Color c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

inline void apply_window_chrome(HWND hwnd, bool dark) noexcept {
    if (!hwnd) return;
    const BOOL use_dark = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &use_dark, sizeof(use_dark));
    const DWORD corner_round = 2 /* DWMWCP_ROUND */;
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner_round, sizeof(corner_round));
}

inline bool copy_text_to_clipboard(HWND owner, std::wstring_view text) noexcept {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return false;
    }
    auto* dst = static_cast<wchar_t*>(GlobalLock(mem));
    if (!dst) {
        GlobalFree(mem);
        CloseClipboard();
        return false;
    }
    if (!text.empty()) std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
    dst[text.size()] = L'\0';
    GlobalUnlock(mem);
    if (!SetClipboardData(CF_UNICODETEXT, mem)) {
        GlobalFree(mem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

class D2DSurface {
public:
    D2DSurface() {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory),
                          nullptr, reinterpret_cast<void**>(d2d_.put()));
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(dwrite_.put()));
        init_typography();
        init_stroke_style();
    }

    ~D2DSurface() { release_surface(); }
    D2DSurface(const D2DSurface&) = delete;
    D2DSurface& operator=(const D2DSurface&) = delete;

    bool begin(int pixel_w, int pixel_h, UINT dpi, bool dark_mode) {
        if (!d2d_ || !dwrite_ || pixel_w <= 0 || pixel_h <= 0) return false;
        if (!ensure_dib(pixel_w, pixel_h)) return false;
        if (!rt_) {
            const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
                static_cast<float>(dpi), static_cast<float>(dpi));
            if (FAILED(d2d_->CreateDCRenderTarget(&props, rt_.put()))) return false;
            if (FAILED(rt_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), brush_.put())) || !brush_) {
                rt_.reset();
                return false;
            }
        }
        dpi_ = dpi;
        scale_ = static_cast<float>(dpi) / 96.0f;
        rt_->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
        rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        // Grayscale AA in dark mode eliminates ClearType rainbow fringing on near-black zinc surfaces.
        rt_->SetTextAntialiasMode(dark_mode ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE
                                            : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        RECT rc{0, 0, pixel_w, pixel_h};
        if (FAILED(rt_->BindDC(dc_, &rc))) return false;
        rt_->BeginDraw();
        return true;
    }

    [[nodiscard]] bool end() noexcept {
        if (!rt_) return false;
        const HRESULT result = rt_->EndDraw();
        if (result == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
            brush_.reset();
            rt_.reset();
        }
        return SUCCEEDED(result);
    }

    void blit_to(HDC dst) const noexcept {
        if (!dc_ || !dst || width_ <= 0 || height_ <= 0) return;
        BitBlt(dst, 0, 0, width_, height_, dc_, 0, 0, SRCCOPY);
    }

    bool save_bmp(const std::filesystem::path& path) const {
        if (!pixels_ || width_ <= 0 || height_ <= 0) return false;
        GdiFlush();
        const std::uint32_t row_bytes = static_cast<std::uint32_t>(width_) * 4;
        const std::uint32_t img_bytes = row_bytes * static_cast<std::uint32_t>(height_);
        BITMAPFILEHEADER bfh{};
        bfh.bfType = 0x4D42;
        bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        bfh.bfSize = bfh.bfOffBits + img_bytes;

        BITMAPINFOHEADER bih{};
        bih.biSize = sizeof(BITMAPINFOHEADER);
        bih.biWidth = width_;
        bih.biHeight = -height_;
        bih.biPlanes = 1;
        bih.biBitCount = 32;
        bih.biCompression = BI_RGB;
        bih.biSizeImage = img_bytes;

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file.write(reinterpret_cast<const char*>(&bfh), sizeof(bfh));
        file.write(reinterpret_cast<const char*>(&bih), sizeof(bih));
        file.write(reinterpret_cast<const char*>(pixels_), static_cast<std::streamsize>(img_bytes));
        return static_cast<bool>(file);
    }

    // Snap a DIP coordinate to the center of a physical pixel for crisp 1px hairlines.
    float snap(float dip) const noexcept {
        return (std::floor(dip * scale_) + 0.5f) / scale_;
    }

    float hairline_width() const noexcept {
        return 1.0f / scale_;
    }

    void clear(Color c) noexcept {
        if (rt_) rt_->Clear(d2d_color(c));
    }

    void fill_rect(float x, float y, float w, float h, float radius, Color fill) noexcept {
        if (!rt_ || !brush_ || w <= 0.0f || h <= 0.0f) return;
        brush_->SetColor(d2d_color(fill));
        const D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
        if (radius <= 0.0f) rt_->FillRectangle(rc, brush_.get());
        else rt_->FillRoundedRectangle(D2D1::RoundedRect(rc, radius, radius), brush_.get());
    }

    void stroke_rect(float x, float y, float w, float h, float radius, Color stroke, float width_dip = 0.0f) noexcept {
        if (!rt_ || !brush_ || w <= 0.0f || h <= 0.0f) return;
        const float sw = width_dip > 0.0f ? width_dip : hairline_width();
        brush_->SetColor(d2d_color(stroke));
        const D2D1_RECT_F rc = D2D1::RectF(snap(x), snap(y), snap(x + w), snap(y + h));
        if (radius <= 0.0f) rt_->DrawRectangle(rc, brush_.get(), sw);
        else rt_->DrawRoundedRectangle(D2D1::RoundedRect(rc, radius, radius), brush_.get(), sw);
    }

    void panel(float x, float y, float w, float h, float radius, Color fill, Color border, float stroke_width = 0.0f) noexcept {
        fill_rect(x, y, w, h, radius, fill);
        stroke_rect(x, y, w, h, radius, border, stroke_width);
    }

    void hline(float x0, float x1, float y, Color c) noexcept {
        if (!rt_ || !brush_) return;
        const float sy = snap(y);
        brush_->SetColor(d2d_color(c));
        rt_->DrawLine(D2D1::Point2F(x0, sy), D2D1::Point2F(x1, sy), brush_.get(), hairline_width());
    }

    void vline(float x, float y0, float y1, Color c) noexcept {
        if (!rt_ || !brush_) return;
        const float sx = snap(x);
        brush_->SetColor(d2d_color(c));
        rt_->DrawLine(D2D1::Point2F(sx, y0), D2D1::Point2F(sx, y1), brush_.get(), hairline_width());
    }

    void dot(float cx, float cy, float radius, Color c) noexcept {
        if (!rt_ || !brush_) return;
        brush_->SetColor(d2d_color(c));
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush_.get());
    }

    void ring(float cx, float cy, float radius, Color c, float stroke_w = 1.0f) noexcept {
        if (!rt_ || !brush_) return;
        brush_->SetColor(d2d_color(c));
        rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush_.get(), stroke_w);
    }

    // Text styles
    IDWriteTextFormat* fmt_wordmark() const noexcept { return fmt_wordmark_.get(); }
    IDWriteTextFormat* fmt_title() const noexcept { return fmt_title_.get(); }
    IDWriteTextFormat* fmt_label() const noexcept { return fmt_label_.get(); }
    IDWriteTextFormat* fmt_caption() const noexcept { return fmt_caption_.get(); }
    IDWriteTextFormat* fmt_micro() const noexcept { return fmt_micro_.get(); }
    IDWriteTextFormat* fmt_mono_hero() const noexcept { return fmt_mono_hero_.get(); }
    IDWriteTextFormat* fmt_mono() const noexcept { return fmt_mono_.get(); }
    IDWriteTextFormat* fmt_mono_xs() const noexcept { return fmt_mono_xs_.get(); }

    float measure_width(std::wstring_view str, IDWriteTextFormat* fmt) const noexcept {
        if (!dwrite_ || !fmt || str.empty()) return 0.0f;
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(dwrite_->CreateTextLayout(str.data(), static_cast<UINT32>(str.size()),
                                             fmt, 2000.0f, 100.0f, layout.put()))) {
            return static_cast<float>(str.size()) * 7.5f;
        }
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(layout->GetMetrics(&metrics))) return static_cast<float>(str.size()) * 7.5f;
        return metrics.widthIncludingTrailingWhitespace;
    }

    void text(std::wstring_view str, IDWriteTextFormat* fmt, float x, float y, float w, float h,
              Color c, Align align = Align::left, bool wrap = false, bool ellipsis = false) noexcept {
        if (!rt_ || !brush_ || !fmt || str.empty()) return;
        fmt->SetTextAlignment(align == Align::center ? DWRITE_TEXT_ALIGNMENT_CENTER :
                              align == Align::right ? DWRITE_TEXT_ALIGNMENT_TRAILING :
                              DWRITE_TEXT_ALIGNMENT_LEADING);
        fmt->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        ComPtr<IDWriteInlineObject> sign;
        if (ellipsis && SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmt, sign.put()))) {
            const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            fmt->SetTrimming(&trim, sign.get());
        }
        brush_->SetColor(d2d_color(c));
        rt_->DrawText(str.data(), static_cast<UINT32>(str.size()), fmt,
                      D2D1::RectF(x, y, x + w, y + h), brush_.get(),
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (sign.get()) {
            const DWRITE_TRIMMING trim{};
            fmt->SetTrimming(&trim, nullptr);
        }
    }

    void draw_switch(float x, float y, bool on, bool enabled, bool hovered, const Palette& pal) noexcept {
        constexpr float sw = 30.0f;
        constexpr float sh = 17.0f;
        const float r = sh * 0.5f;
        Color track = on ? pal.accent : (hovered && enabled ? pal.surface_active : pal.surface_2);
        if (!enabled) track = track.alpha(0.45f);
        fill_rect(x, y, sw, sh, r, track);
        if (!on) stroke_rect(x, y, sw, sh, r, pal.hairline_strong);

        const float knob_r = 6.2f;
        const float knob_cx = on ? (x + sw - r) : (x + r);
        const float knob_cy = y + r;
        const Color knob_col = !enabled ? pal.text_muted :
                               (on ? Color::hex(0xFFFFFF) : (pal.dark ? Color::hex(0xD4D6DC) : Color::hex(0xFFFFFF)));
        dot(knob_cx, knob_cy, knob_r, knob_col);
    }

    void draw_icon(Icon id, float cx, float cy, float size, Color color) noexcept {
        if (!d2d_ || !rt_ || !brush_) return;
        const float s = size * 0.5f;
        brush_->SetColor(d2d_color(color));
        const float sw = 1.4f;

        switch (id) {
            case Icon::sun: {
                ring(cx, cy, s * 0.44f, color, sw);
                for (int i = 0; i < 8; ++i) {
                    const float a = static_cast<float>(i) * (std::numbers::pi_v<float> * 0.25f);
                    const float c = std::cos(a), sn = std::sin(a);
                    rt_->DrawLine(D2D1::Point2F(cx + c * s * 0.68f, cy + sn * s * 0.68f),
                                  D2D1::Point2F(cx + c * s * 0.96f, cy + sn * s * 0.96f),
                                  brush_.get(), sw, round_stroke_.get());
                }
                break;
            }
            case Icon::moon: {
                ComPtr<ID2D1PathGeometry> path;
                if (SUCCEEDED(d2d_->CreatePathGeometry(path.put()))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(path->Open(sink.put()))) {
                        const float r = s * 0.86f;
                        const D2D1_POINT_2F p0 = D2D1::Point2F(cx + r * 0.15f, cy - r * 0.95f);
                        const D2D1_POINT_2F p1 = D2D1::Point2F(cx + r * 0.92f, cy + r * 0.35f);
                        sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddArc(D2D1::ArcSegment(p1, D2D1::SizeF(r, r), 0.0f,
                                                      D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                                      D2D1_ARC_SIZE_LARGE));
                        sink->AddArc(D2D1::ArcSegment(p0, D2D1::SizeF(r * 0.78f, r * 0.78f), 0.0f,
                                                      D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                                      D2D1_ARC_SIZE_SMALL));
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        rt_->DrawGeometry(path.get(), brush_.get(), sw, round_stroke_.get());
                    }
                }
                break;
            }
            case Icon::auto_theme: {
                const float r = s * 0.84f;
                ring(cx, cy, r, color, sw);
                ComPtr<ID2D1PathGeometry> half;
                if (SUCCEEDED(d2d_->CreatePathGeometry(half.put()))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(half->Open(sink.put()))) {
                        sink->BeginFigure(D2D1::Point2F(cx, cy - r), D2D1_FIGURE_BEGIN_FILLED);
                        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx, cy + r), D2D1::SizeF(r, r), 0.0f,
                                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        rt_->FillGeometry(half.get(), brush_.get());
                    }
                }
                break;
            }
            case Icon::refresh: {
                const float r = s * 0.78f;
                ComPtr<ID2D1PathGeometry> arc;
                if (SUCCEEDED(d2d_->CreatePathGeometry(arc.put()))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(arc->Open(sink.put()))) {
                        const float a_start = 0.52f;
                        const float a_end = -0.68f;
                        const D2D1_POINT_2F p_start = D2D1::Point2F(cx + std::cos(a_start) * r, cy + std::sin(a_start) * r);
                        const D2D1_POINT_2F p_end = D2D1::Point2F(cx + std::cos(a_end) * r, cy + std::sin(a_end) * r);
                        sink->BeginFigure(p_start, D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddArc(D2D1::ArcSegment(p_end, D2D1::SizeF(r, r), 0.0f,
                                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);

                        sink->BeginFigure(D2D1::Point2F(p_end.x - s * 0.46f, p_end.y + s * 0.02f), D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddLine(p_end);
                        sink->AddLine(D2D1::Point2F(p_end.x + s * 0.02f, p_end.y - s * 0.46f));
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->Close();
                        rt_->DrawGeometry(arc.get(), brush_.get(), sw, round_stroke_.get());
                    }
                }
                break;
            }
            case Icon::chevron_down: {
                ComPtr<ID2D1PathGeometry> v;
                if (SUCCEEDED(d2d_->CreatePathGeometry(v.put()))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(v->Open(sink.put()))) {
                        sink->BeginFigure(D2D1::Point2F(cx - s * 0.65f, cy - s * 0.28f), D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddLine(D2D1::Point2F(cx, cy + s * 0.36f));
                        sink->AddLine(D2D1::Point2F(cx + s * 0.65f, cy - s * 0.28f));
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->Close();
                        rt_->DrawGeometry(v.get(), brush_.get(), sw, round_stroke_.get());
                    }
                }
                break;
            }
            case Icon::copy: {
                const D2D1_ROUNDED_RECT front = D2D1::RoundedRect(
                    D2D1::RectF(cx - s * 0.42f, cy - s * 0.42f, cx + s * 0.82f, cy + s * 0.82f), 1.8f, 1.8f);
                rt_->DrawRoundedRectangle(front, brush_.get(), 1.3f);
                ComPtr<ID2D1PathGeometry> back;
                if (SUCCEEDED(d2d_->CreatePathGeometry(back.put()))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(back->Open(sink.put()))) {
                        sink->BeginFigure(D2D1::Point2F(cx - s * 0.42f, cy + s * 0.36f), D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddLine(D2D1::Point2F(cx - s * 0.82f, cy + s * 0.36f));
                        sink->AddLine(D2D1::Point2F(cx - s * 0.82f, cy - s * 0.82f));
                        sink->AddLine(D2D1::Point2F(cx + s * 0.36f, cy - s * 0.82f));
                        sink->AddLine(D2D1::Point2F(cx + s * 0.36f, cy - s * 0.42f));
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->Close();
                        rt_->DrawGeometry(back.get(), brush_.get(), 1.3f, round_stroke_.get());
                    }
                }
                break;
            }
            case Icon::check: {
                ComPtr<ID2D1PathGeometry> chk;
                if (SUCCEEDED(d2d_->CreatePathGeometry(chk.put()))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(chk->Open(sink.put()))) {
                        sink->BeginFigure(D2D1::Point2F(cx - s * 0.72f, cy + s * 0.04f), D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddLine(D2D1::Point2F(cx - s * 0.18f, cy + s * 0.58f));
                        sink->AddLine(D2D1::Point2F(cx + s * 0.78f, cy - s * 0.52f));
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->Close();
                        rt_->DrawGeometry(chk.get(), brush_.get(), 1.6f, round_stroke_.get());
                    }
                }
                break;
            }
            case Icon::external: {
                ComPtr<ID2D1PathGeometry> ext;
                if (SUCCEEDED(d2d_->CreatePathGeometry(ext.put()))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(ext->Open(sink.put()))) {
                        sink->BeginFigure(D2D1::Point2F(cx - s * 0.58f, cy + s * 0.58f), D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddLine(D2D1::Point2F(cx + s * 0.58f, cy - s * 0.58f));
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);

                        sink->BeginFigure(D2D1::Point2F(cx - s * 0.12f, cy - s * 0.58f), D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddLine(D2D1::Point2F(cx + s * 0.58f, cy - s * 0.58f));
                        sink->AddLine(D2D1::Point2F(cx + s * 0.58f, cy + s * 0.12f));
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->Close();
                        rt_->DrawGeometry(ext.get(), brush_.get(), 1.4f, round_stroke_.get());
                    }
                }
                break;
            }
        }
    }

    // Precision Monochrome Wireframe Gimbal Scope (Teenage Engineering / Linear aesthetic)
    void draw_wireframe_gimbal(float cx, float cy, float radius, const Palette& pal,
                               bool active, double yaw_deg, double pitch_deg, double roll_deg,
                               bool highlight_center) noexcept {
        if (!d2d_ || !rt_ || !brush_) return;
        const float hw = hairline_width();

        // Recessed neutral instrument dial
        dot(cx, cy, radius, pal.well_bg);
        ring(cx, cy, radius * 0.5f, pal.hairline, hw);

        // 12 radial degree ticks around perimeter
        brush_->SetColor(d2d_color(pal.hairline_strong));
        for (int i = 0; i < 12; ++i) {
            const float a = static_cast<float>(i) * (std::numbers::pi_v<float> / 6.0f);
            const float c = std::cos(a), sn = std::sin(a);
            const float inner = (i % 3 == 0) ? (radius - 6.5f) : (radius - 3.5f);
            rt_->DrawLine(D2D1::Point2F(cx + c * inner, cy + sn * inner),
                          D2D1::Point2F(cx + c * radius, cy + sn * radius),
                          brush_.get(), hw);
        }

        // Subtle static cross-axis
        brush_->SetColor(d2d_color(pal.hairline));
        rt_->DrawLine(D2D1::Point2F(cx - radius + 8.0f, snap(cy)),
                      D2D1::Point2F(cx + radius - 8.0f, snap(cy)), brush_.get(), hw);
        rt_->DrawLine(D2D1::Point2F(snap(cx), cy - radius + 8.0f),
                      D2D1::Point2F(snap(cx), cy + radius - 8.0f), brush_.get(), hw);

        if (active) {
            const float roll_rad = static_cast<float>(roll_deg * std::numbers::pi / 180.0);
            const float cr = std::cos(roll_rad), sr = std::sin(roll_rad);
            const float pitch_shift = std::clamp(static_cast<float>(pitch_deg / 35.0), -0.82f, 0.82f) * (radius * 0.72f);

            // Clip tilted vector bar cleanly inside inner ring
            ComPtr<ID2D1EllipseGeometry> clip_geo;
            ComPtr<ID2D1Layer> layer;
            if (SUCCEEDED(d2d_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius - 4.0f, radius - 4.0f), clip_geo.put())) &&
                SUCCEEDED(rt_->CreateLayer(nullptr, layer.put()))) {
                rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip_geo.get()), layer.get());
                const float span = radius * 0.86f;
                const float ox = -sr * pitch_shift;
                const float oy = cr * pitch_shift;
                brush_->SetColor(d2d_color(highlight_center ? pal.status_ok : pal.accent.alpha(0.75f)));
                rt_->DrawLine(D2D1::Point2F(cx + ox - cr * span, cy + oy - sr * span),
                              D2D1::Point2F(cx + ox + cr * span, cy + oy + sr * span),
                              brush_.get(), 1.25f);
                rt_->PopLayer();
            }

            // Outer roll index marker at top of bezel (-90 deg + roll)
            const float idx_a = -std::numbers::pi_v<float> * 0.5f + roll_rad;
            const float ic = std::cos(idx_a), isn = std::sin(idx_a);
            dot(cx + ic * (radius - 2.2f), cy + isn * (radius - 2.2f), 2.0f,
                highlight_center ? pal.status_ok : pal.accent);

            // Live (Yaw, Pitch) position node
            const float nx = std::clamp(static_cast<float>(yaw_deg / 42.0), -1.0f, 1.0f);
            const float ny = std::clamp(static_cast<float>(-pitch_deg / 32.0), -1.0f, 1.0f);
            float dx = nx * (radius * 0.76f);
            float dy = ny * (radius * 0.76f);
            const float mag = std::sqrt(dx * dx + dy * dy);
            if (mag > radius * 0.78f && mag > 1e-4f) {
                const float k = (radius * 0.78f) / mag;
                dx *= k;
                dy *= k;
            }
            const Color node_ring = highlight_center ? pal.status_ok : pal.accent;
            dot(cx + dx, cy + dy, 6.5f, node_ring.alpha(0.22f));
            dot(cx + dx, cy + dy, 3.8f, pal.text_primary);
            ring(cx + dx, cy + dy, 3.8f, node_ring, 1.3f);
        } else {
            dot(cx, cy, 2.5f, pal.text_muted);
        }

        ring(cx, cy, radius, highlight_center ? pal.status_ok : pal.hairline_strong, hw);
    }

private:
    bool font_exists(IDWriteFontCollection* col, const wchar_t* name) const noexcept {
        if (!col) return false;
        UINT32 idx = 0;
        BOOL exists = FALSE;
        return SUCCEEDED(col->FindFamilyName(name, &idx, &exists)) && exists;
    }

    void init_typography() {
        if (!dwrite_) return;
        ComPtr<IDWriteFontCollection> sys_fonts;
        dwrite_->GetSystemFontCollection(sys_fonts.put());

        const wchar_t* sans = font_exists(sys_fonts.get(), L"Segoe UI Variable Text")
            ? L"Segoe UI Variable Text"
            : (font_exists(sys_fonts.get(), L"Segoe UI") ? L"Segoe UI" : L"Microsoft YaHei UI");
        const wchar_t* mono = font_exists(sys_fonts.get(), L"Cascadia Mono")
            ? L"Cascadia Mono"
            : L"Consolas";

        dwrite_->CreateTextFormat(sans, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"zh-CN", fmt_wordmark_.put());
        dwrite_->CreateTextFormat(sans, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"zh-CN", fmt_title_.put());
        dwrite_->CreateTextFormat(sans, nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"zh-CN", fmt_label_.put());
        dwrite_->CreateTextFormat(sans, nullptr, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", fmt_caption_.put());
        dwrite_->CreateTextFormat(sans, nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"zh-CN", fmt_micro_.put());

        dwrite_->CreateTextFormat(mono, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 20.0f, L"en-US", fmt_mono_hero_.put());
        dwrite_->CreateTextFormat(mono, nullptr, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"en-US", fmt_mono_.put());
        dwrite_->CreateTextFormat(mono, nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"en-US", fmt_mono_xs_.put());
    }

    void init_stroke_style() {
        if (!d2d_) return;
        const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 4.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
        d2d_->CreateStrokeStyle(props, nullptr, 0, round_stroke_.put());
    }

    bool ensure_dib(int w, int h) {
        if (dc_ && bitmap_ && pixels_ && w == width_ && h == height_) return true;
        release_surface();
        dc_ = CreateCompatibleDC(nullptr);
        if (!dc_) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* raw = nullptr;
        bitmap_ = CreateDIBSection(dc_, &bmi, DIB_RGB_COLORS, &raw, nullptr, 0);
        if (!bitmap_ || !raw) {
            release_surface();
            return false;
        }
        old_bmp_ = SelectObject(dc_, bitmap_);
        pixels_ = static_cast<std::uint32_t*>(raw);
        width_ = w;
        height_ = h;
        return true;
    }

    void release_surface() noexcept {
        if (dc_ && old_bmp_) {
            SelectObject(dc_, old_bmp_);
            old_bmp_ = nullptr;
        }
        if (bitmap_) {
            DeleteObject(bitmap_);
            bitmap_ = nullptr;
        }
        if (dc_) {
            DeleteDC(dc_);
            dc_ = nullptr;
        }
        pixels_ = nullptr;
        width_ = 0;
        height_ = 0;
    }

    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1DCRenderTarget> rt_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1StrokeStyle> round_stroke_;
    ComPtr<IDWriteTextFormat> fmt_wordmark_, fmt_title_, fmt_label_, fmt_caption_, fmt_micro_;
    ComPtr<IDWriteTextFormat> fmt_mono_hero_, fmt_mono_, fmt_mono_xs_;

    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_bmp_ = nullptr;
    std::uint32_t* pixels_ = nullptr;
    int width_ = 0, height_ = 0;
    UINT dpi_ = 96;
    float scale_ = 1.0f;
};
}  // namespace client_ui
