#pragma once

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus

#pragma warning(push, 0)
#include <gdiplus.h>
#pragma warning(pop)

#include "utf_util.hpp"
#include "win_dpi_monitor.hpp"

namespace win_cua::overlay {

enum class RippleKind : int {
    LeftClick = 0,
    RightClick = 1,
    MiddleOrScroll = 2,
    Drag = 3,
};

inline bool env_overlay_enabled() {
    const std::string v = ascii_lower(trim_ascii(wide_to_utf8(get_env_wide(L"COMPUTER_USE_FOR_WINDOWS_CPP_OVERLAY"))));
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        return false;
    }
    return true;
}

class OverlayEngine {
public:
    static OverlayEngine& instance() {
        static OverlayEngine eng;
        return eng;
    }

    void ensure_started() {
        if (!env_overlay_enabled() || shutting_down_.load()) {
            return;
        }
        std::lock_guard<std::mutex> init_lk(init_mtx_);
        if (started_) {
            return;
        }
        started_ = true;
        ready_ = false;
        ui_thread_ = std::thread([this]() { thread_main(); });

        std::unique_lock<std::mutex> lk(ready_mtx_);
        ready_cv_.wait_for(lk, std::chrono::milliseconds(500), [this]() { return ready_; });
    }

    void shutdown() {
        shutting_down_.store(true);
        std::thread to_join;
        {
            std::lock_guard<std::mutex> init_lk(init_mtx_);
            if (!started_) {
                return;
            }
            const HWND bh = border_hwnd_.load();
            if (bh != nullptr) {
                PostMessageW(bh, kMsgShutdown, 0, 0);
            } else {
                const DWORD tid = ui_tid_.load();
                if (tid != 0) {
                    PostThreadMessageW(tid, WM_QUIT, 0, 0);
                }
            }
            to_join = std::move(ui_thread_);
            started_ = false;
        }
        if (to_join.joinable()) {
            to_join.join();
        }
    }

    void show_border(const RectPx& rect) {
        if (rect.width() <= 0 || rect.height() <= 0) {
            return;
        }
        ensure_started();
        const HWND bh = border_hwnd_.load();
        if (bh == nullptr) {
            return;
        }
        {
            std::lock_guard<std::mutex> lk(state_mtx_);
            pending_border_ = rect;
        }
        PostMessageW(bh, kMsgUpdateBorder, 0, 0);
    }

    void show_ripple(int px, int py, RippleKind kind) {
        ensure_started();
        const HWND rh = ripple_hwnd_.load();
        if (rh == nullptr) {
            return;
        }
        {
            std::lock_guard<std::mutex> lk(state_mtx_);
            pending_ripple_x_ = px;
            pending_ripple_y_ = py;
            pending_ripple_kind_ = kind;
        }
        PostMessageW(rh, kMsgStartRipple, 0, 0);
    }

    void hide_all_sync(DWORD timeout_ms = 80) {
        const HWND bh = border_hwnd_.load();
        if (bh != nullptr && IsWindowVisible(bh)) {
            SendMessageTimeoutW(bh, kMsgHideNow, 0, 0, SMTO_ABORTIFHUNG, timeout_ms, nullptr);
        }
        const HWND bgh = badge_hwnd_.load();
        if (bgh != nullptr && IsWindowVisible(bgh)) {
            SendMessageTimeoutW(bgh, kMsgHideNow, 0, 0, SMTO_ABORTIFHUNG, timeout_ms, nullptr);
        }
        const HWND rh = ripple_hwnd_.load();
        if (rh != nullptr && IsWindowVisible(rh)) {
            SendMessageTimeoutW(rh, kMsgHideNow, 0, 0, SMTO_ABORTIFHUNG, timeout_ms, nullptr);
        }
    }

    bool is_overlay_hwnd(HWND hwnd) const {
        if (hwnd == nullptr) {
            return false;
        }
        return hwnd == border_hwnd_.load() ||
               hwnd == badge_hwnd_.load() ||
               hwnd == ripple_hwnd_.load();
    }

    bool is_excluded_from_capture() const {
        return capture_excluded_.load();
    }

    bool is_running() const {
        return border_hwnd_.load() != nullptr ||
               badge_hwnd_.load() != nullptr ||
               ripple_hwnd_.load() != nullptr;
    }

private:
    static constexpr UINT kMsgUpdateBorder = WM_APP + 101;
    static constexpr UINT kMsgStartRipple  = WM_APP + 102;
    static constexpr UINT kMsgHideNow      = WM_APP + 103;
    static constexpr UINT kMsgShutdown     = WM_APP + 104;

    static constexpr UINT_PTR kTimerBorderHide = 1;
    static constexpr UINT_PTR kTimerRippleAnim = 2;

    static constexpr int kBorderThicknessPx = 4;
    static constexpr int kBadgeOffsetPx     = 12;
    static constexpr UINT kBorderAutoHideMs = 1800;
    static constexpr int kRippleSizePx      = 84;
    static constexpr int kRippleFrames      = 16;
    static constexpr UINT kRippleTickMs     = 16;

    static constexpr const wchar_t* kBadgeText = L"自動操作中 (F12 可介入取消操作)";

    OverlayEngine() = default;
    ~OverlayEngine() {
        shutdown();
    }

    static void add_rounded_rect(
        Gdiplus::GraphicsPath& path,
        Gdiplus::REAL x,
        Gdiplus::REAL y,
        Gdiplus::REAL w,
        Gdiplus::REAL h,
        Gdiplus::REAL r
    ) {
        const Gdiplus::REAL max_r = std::min(w, h) * 0.5f;
        const Gdiplus::REAL radius = std::min(r, max_r);
        const Gdiplus::REAL d = radius * 2.0f;
        path.AddArc(x, y, d, d, 180.0f, 90.0f);
        path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
        path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
        path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
        path.CloseFigure();
    }

    static LRESULT CALLBACK border_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<OverlayEngine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        if (self != nullptr) {
            return self->handle_border_msg(hwnd, msg, wp, lp);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK badge_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<OverlayEngine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        if (self != nullptr) {
            return self->handle_badge_msg(hwnd, msg, wp, lp);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK ripple_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<OverlayEngine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        if (self != nullptr) {
            return self->handle_ripple_msg(hwnd, msg, wp, lp);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void render_and_show_badge(HWND hwnd, int x, int y) {
        Gdiplus::FontFamily jheng_ui(L"Microsoft JhengHei UI");
        Gdiplus::FontFamily jheng(L"Microsoft JhengHei");
        Gdiplus::FontFamily segoe(L"Segoe UI");
        const Gdiplus::FontFamily* fam = jheng_ui.IsAvailable() ? &jheng_ui
                                       : jheng.IsAvailable()    ? &jheng
                                       : segoe.IsAvailable()    ? &segoe
                                                                : Gdiplus::FontFamily::GenericSansSerif();
        Gdiplus::Font font(fam, 13.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        const Gdiplus::StringFormat* sf = Gdiplus::StringFormat::GenericTypographic();

        Gdiplus::RectF text_bounds{};
        {
            Gdiplus::Bitmap scratch(1, 1, PixelFormat32bppPARGB);
            Gdiplus::Graphics mg(&scratch);
            mg.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
            mg.MeasureString(kBadgeText, -1, &font, Gdiplus::PointF(0.0f, 0.0f), sf, &text_bounds);
        }

        constexpr int kLeftPad = 28;   // 12px margin + 9px status dot + 7px gap
        constexpr int kRightPad = 16;
        constexpr int kPadY = 14;
        const int w = std::clamp(static_cast<int>(std::ceil(text_bounds.Width)) + kLeftPad + kRightPad, 220, 520);
        const int h = std::clamp(static_cast<int>(std::ceil(text_bounds.Height)) + kPadY, 32, 48);

        HDC screen_dc = GetDC(nullptr);
        if (screen_dc == nullptr) return;
        HDC mem_dc = CreateCompatibleDC(screen_dc);
        if (mem_dc == nullptr) {
            ReleaseDC(nullptr, screen_dc);
            return;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib != nullptr && bits != nullptr) {
            std::memset(bits, 0, static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
            HGDIOBJ old_obj = SelectObject(mem_dc, dib);

            {
                Gdiplus::Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
                Gdiplus::Graphics gfx(&bmp);
                gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                gfx.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

                Gdiplus::GraphicsPath pill;
                add_rounded_rect(
                    pill,
                    1.0f,
                    1.0f,
                    static_cast<Gdiplus::REAL>(w) - 2.0f,
                    static_cast<Gdiplus::REAL>(h) - 2.0f,
                    9.0f
                );

                Gdiplus::SolidBrush bg_brush(Gdiplus::Color(226, 16, 24, 34));
                Gdiplus::Pen border_pen(Gdiplus::Color(235, 0, 180, 255), 1.6f);
                gfx.FillPath(&bg_brush, &pill);
                gfx.DrawPath(&border_pen, &pill);

                // Cyan status indicator dot
                const Gdiplus::REAL dot_cx = 15.0f;
                const Gdiplus::REAL dot_cy = static_cast<Gdiplus::REAL>(h) * 0.5f;
                Gdiplus::SolidBrush glow_brush(Gdiplus::Color(85, 0, 210, 255));
                Gdiplus::SolidBrush dot_brush(Gdiplus::Color(255, 0, 215, 255));
                gfx.FillEllipse(&glow_brush, dot_cx - 6.5f, dot_cy - 6.5f, 13.0f, 13.0f);
                gfx.FillEllipse(&dot_brush, dot_cx - 4.0f, dot_cy - 4.0f, 8.0f, 8.0f);

                // Crisp white status text
                const Gdiplus::REAL text_y = (static_cast<Gdiplus::REAL>(h) - text_bounds.Height) * 0.5f;
                Gdiplus::SolidBrush fg_brush(Gdiplus::Color(255, 245, 250, 255));
                gfx.DrawString(
                    kBadgeText,
                    -1,
                    &font,
                    Gdiplus::PointF(static_cast<Gdiplus::REAL>(kLeftPad), text_y),
                    sf,
                    &fg_brush
                );
            }

            POINT pt_dst{x, y};
            POINT pt_src{0, 0};
            SIZE sz{w, h};
            BLENDFUNCTION bf{};
            bf.BlendOp = AC_SRC_OVER;
            bf.SourceConstantAlpha = 255;
            bf.AlphaFormat = AC_SRC_ALPHA;

            UpdateLayeredWindow(hwnd, screen_dc, &pt_dst, &sz, mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
            SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);

            badge_rendered_ = true;
            badge_w_ = w;
            badge_h_ = h;
            badge_last_x_ = x;
            badge_last_y_ = y;

            SelectObject(mem_dc, old_obj);
            DeleteObject(dib);
        }

        DeleteDC(mem_dc);
        ReleaseDC(nullptr, screen_dc);
    }

    void show_badge_at(int x, int y) {
        const HWND bgh = badge_hwnd_.load();
        if (bgh == nullptr) {
            return;
        }
        if (!badge_rendered_ || x != badge_last_x_ || y != badge_last_y_) {
            render_and_show_badge(bgh, x, y);
        } else {
            SetWindowPos(bgh, HWND_TOPMOST, x, y, badge_w_, badge_h_, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
    }

    LRESULT handle_badge_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_NCHITTEST:
                return HTTRANSPARENT;
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case kMsgHideNow:
                ShowWindow(hwnd, SW_HIDE);
                return 0;
            default:
                return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    LRESULT handle_border_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_NCHITTEST:
                return HTTRANSPARENT;
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                if (hdc != nullptr && border_brush_ != nullptr) {
                    FillRect(hdc, &ps.rcPaint, border_brush_);
                }
                EndPaint(hwnd, &ps);
                return 0;
            }
            case kMsgUpdateBorder: {
                RectPx r{};
                {
                    std::lock_guard<std::mutex> lk(state_mtx_);
                    r = pending_border_;
                }
                const int w = r.width();
                const int h = r.height();
                if (w > kBorderThicknessPx * 2 && h > kBorderThicknessPx * 2) {
                    SetWindowPos(
                        hwnd,
                        HWND_TOPMOST,
                        r.left,
                        r.top,
                        w,
                        h,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW
                    );
                    if (w != last_border_w_ || h != last_border_h_) {
                        HRGN outer = CreateRectRgn(0, 0, w, h);
                        HRGN inner = CreateRectRgn(
                            kBorderThicknessPx,
                            kBorderThicknessPx,
                            w - kBorderThicknessPx,
                            h - kBorderThicknessPx
                        );
                        if (outer != nullptr && inner != nullptr) {
                            CombineRgn(outer, outer, inner, RGN_DIFF);
                            DeleteObject(inner);
                            if (SetWindowRgn(hwnd, outer, TRUE) == 0) {
                                DeleteObject(outer);
                            } else {
                                // Windows now owns 'outer'.
                                last_border_w_ = w;
                                last_border_h_ = h;
                            }
                        } else {
                            if (outer != nullptr) DeleteObject(outer);
                            if (inner != nullptr) DeleteObject(inner);
                        }
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    show_badge_at(r.left + kBadgeOffsetPx, r.top + kBadgeOffsetPx);
                    SetTimer(hwnd, kTimerBorderHide, kBorderAutoHideMs, nullptr);
                }
                return 0;
            }
            case WM_TIMER:
                if (wp == kTimerBorderHide) {
                    KillTimer(hwnd, kTimerBorderHide);
                    ShowWindow(hwnd, SW_HIDE);
                    if (const HWND bgh = badge_hwnd_.load(); bgh != nullptr) {
                        ShowWindow(bgh, SW_HIDE);
                    }
                }
                return 0;
            case kMsgHideNow:
                KillTimer(hwnd, kTimerBorderHide);
                ShowWindow(hwnd, SW_HIDE);
                if (const HWND bgh = badge_hwnd_.load(); bgh != nullptr) {
                    ShowWindow(bgh, SW_HIDE);
                }
                return 0;
            case kMsgShutdown:
                KillTimer(hwnd, kTimerBorderHide);
                if (const HWND bgh = badge_hwnd_.load(); bgh != nullptr) {
                    DestroyWindow(bgh);
                }
                if (const HWND rh = ripple_hwnd_.load(); rh != nullptr) {
                    DestroyWindow(rh);
                }
                DestroyWindow(hwnd);
                PostQuitMessage(0);
                return 0;
            default:
                return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    void render_ripple_frame(HWND hwnd, int frame_idx) {
        const double t = static_cast<double>(frame_idx) / static_cast<double>(kRippleFrames);
        const int alpha_outer = std::clamp(static_cast<int>(std::lround(230.0 * (1.0 - t))), 0, 255);
        const int alpha_inner = std::clamp(static_cast<int>(std::lround(170.0 * (1.0 - t * 1.15))), 0, 255);

        BYTE r = 0, g = 180, b = 255;
        if (active_ripple_kind_ == RippleKind::RightClick) {
            r = 255; g = 159; b = 28;
        } else if (active_ripple_kind_ == RippleKind::MiddleOrScroll) {
            r = 168; g = 85; b = 247;
        } else if (active_ripple_kind_ == RippleKind::Drag) {
            r = 16; g = 185; b = 129;
        }

        HDC screen_dc = GetDC(nullptr);
        if (screen_dc == nullptr) return;
        HDC mem_dc = CreateCompatibleDC(screen_dc);
        if (mem_dc == nullptr) {
            ReleaseDC(nullptr, screen_dc);
            return;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = kRippleSizePx;
        bmi.bmiHeader.biHeight = -kRippleSizePx;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib != nullptr && bits != nullptr) {
            std::memset(bits, 0, static_cast<std::size_t>(kRippleSizePx * kRippleSizePx * 4));
            HGDIOBJ old_obj = SelectObject(mem_dc, dib);

            {
                Gdiplus::Bitmap bmp(
                    kRippleSizePx,
                    kRippleSizePx,
                    kRippleSizePx * 4,
                    PixelFormat32bppPARGB,
                    static_cast<BYTE*>(bits)
                );
                Gdiplus::Graphics gfx(&bmp);
                gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

                const Gdiplus::REAL cx = static_cast<Gdiplus::REAL>(kRippleSizePx) * 0.5f;
                const Gdiplus::REAL cy = cx;
                const Gdiplus::REAL radius = 7.0f + static_cast<Gdiplus::REAL>(t * 28.0);
                const Gdiplus::REAL width = 3.2f - static_cast<Gdiplus::REAL>(t * 1.4);

                Gdiplus::Pen halo_pen(
                    Gdiplus::Color(static_cast<BYTE>(alpha_outer / 2), 255, 255, 255),
                    width + 2.0f
                );
                Gdiplus::Pen ring_pen(
                    Gdiplus::Color(static_cast<BYTE>(alpha_outer), r, g, b),
                    width
                );
                gfx.DrawEllipse(&halo_pen, cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
                gfx.DrawEllipse(&ring_pen, cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

                if (alpha_inner > 0) {
                    const Gdiplus::REAL dot_r = 4.2f * static_cast<Gdiplus::REAL>(1.0 - t * 0.5);
                    Gdiplus::SolidBrush dot_brush(Gdiplus::Color(static_cast<BYTE>(alpha_inner), r, g, b));
                    gfx.FillEllipse(&dot_brush, cx - dot_r, cy - dot_r, dot_r * 2.0f, dot_r * 2.0f);
                }
            }

            POINT pt_dst{active_ripple_x_ - kRippleSizePx / 2, active_ripple_y_ - kRippleSizePx / 2};
            POINT pt_src{0, 0};
            SIZE sz{kRippleSizePx, kRippleSizePx};
            BLENDFUNCTION bf{};
            bf.BlendOp = AC_SRC_OVER;
            bf.SourceConstantAlpha = 255;
            bf.AlphaFormat = AC_SRC_ALPHA;

            UpdateLayeredWindow(hwnd, screen_dc, &pt_dst, &sz, mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
            SetWindowPos(hwnd, HWND_TOPMOST, pt_dst.x, pt_dst.y, sz.cx, sz.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);

            SelectObject(mem_dc, old_obj);
            DeleteObject(dib);
        }

        DeleteDC(mem_dc);
        ReleaseDC(nullptr, screen_dc);
    }

    LRESULT handle_ripple_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_NCHITTEST:
                return HTTRANSPARENT;
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case kMsgStartRipple: {
                {
                    std::lock_guard<std::mutex> lk(state_mtx_);
                    active_ripple_x_ = pending_ripple_x_;
                    active_ripple_y_ = pending_ripple_y_;
                    active_ripple_kind_ = pending_ripple_kind_;
                }
                ripple_frame_ = 0;
                render_ripple_frame(hwnd, ripple_frame_);
                SetTimer(hwnd, kTimerRippleAnim, kRippleTickMs, nullptr);
                return 0;
            }
            case WM_TIMER:
                if (wp == kTimerRippleAnim) {
                    ++ripple_frame_;
                    if (ripple_frame_ >= kRippleFrames) {
                        KillTimer(hwnd, kTimerRippleAnim);
                        ShowWindow(hwnd, SW_HIDE);
                    } else {
                        render_ripple_frame(hwnd, ripple_frame_);
                    }
                }
                return 0;
            case kMsgHideNow:
                KillTimer(hwnd, kTimerRippleAnim);
                ShowWindow(hwnd, SW_HIDE);
                return 0;
            default:
                return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    void thread_main() {
        ui_tid_.store(GetCurrentThreadId());
        const HINSTANCE hinst = GetModuleHandleW(nullptr);
        border_brush_ = CreateSolidBrush(RGB(0, 180, 255));

        WNDCLASSEXW wc_b{};
        wc_b.cbSize = sizeof(wc_b);
        wc_b.lpfnWndProc = border_wnd_proc;
        wc_b.hInstance = hinst;
        wc_b.lpszClassName = L"WinCuaOverlayBorderWnd";
        RegisterClassExW(&wc_b);

        WNDCLASSEXW wc_bg{};
        wc_bg.cbSize = sizeof(wc_bg);
        wc_bg.lpfnWndProc = badge_wnd_proc;
        wc_bg.hInstance = hinst;
        wc_bg.lpszClassName = L"WinCuaOverlayBadgeWnd";
        RegisterClassExW(&wc_bg);

        WNDCLASSEXW wc_r{};
        wc_r.cbSize = sizeof(wc_r);
        wc_r.lpfnWndProc = ripple_wnd_proc;
        wc_r.hInstance = hinst;
        wc_r.lpszClassName = L"WinCuaOverlayRippleWnd";
        RegisterClassExW(&wc_r);

        constexpr DWORD kExStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                                   WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;

        HWND bh = CreateWindowExW(
            kExStyle,
            L"WinCuaOverlayBorderWnd",
            L"",
            WS_POPUP,
            0, 0, 100, 100,
            nullptr, nullptr, hinst, this
        );
        HWND bgh = CreateWindowExW(
            kExStyle,
            L"WinCuaOverlayBadgeWnd",
            L"",
            WS_POPUP,
            0, 0, 260, 36,
            nullptr, nullptr, hinst, this
        );
        HWND rh = CreateWindowExW(
            kExStyle,
            L"WinCuaOverlayRippleWnd",
            L"",
            WS_POPUP,
            0, 0, kRippleSizePx, kRippleSizePx,
            nullptr, nullptr, hinst, this
        );

        bool excluded = true;
        if (bh != nullptr) {
            SetLayeredWindowAttributes(bh, 0, 215, LWA_ALPHA);
            if (!SetWindowDisplayAffinity(bh, WDA_EXCLUDEFROMCAPTURE)) {
                excluded = false;
            }
        }
        if (bgh != nullptr) {
            if (!SetWindowDisplayAffinity(bgh, WDA_EXCLUDEFROMCAPTURE)) {
                excluded = false;
            }
        }
        if (rh != nullptr) {
            if (!SetWindowDisplayAffinity(rh, WDA_EXCLUDEFROMCAPTURE)) {
                excluded = false;
            }
        }

        capture_excluded_.store(excluded);
        border_hwnd_.store(bh);
        badge_hwnd_.store(bgh);
        ripple_hwnd_.store(rh);

        {
            std::lock_guard<std::mutex> lk(ready_mtx_);
            ready_ = true;
        }
        ready_cv_.notify_all();

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        border_hwnd_.store(nullptr);
        badge_hwnd_.store(nullptr);
        ripple_hwnd_.store(nullptr);
        if (border_brush_ != nullptr) {
            DeleteObject(border_brush_);
            border_brush_ = nullptr;
        }
    }

    std::mutex init_mtx_;
    bool started_ = false;
    std::atomic<bool> shutting_down_{false};
    std::thread ui_thread_;
    std::atomic<DWORD> ui_tid_{0};

    std::mutex ready_mtx_;
    std::condition_variable ready_cv_;
    bool ready_ = false;

    std::atomic<HWND> border_hwnd_{nullptr};
    std::atomic<HWND> badge_hwnd_{nullptr};
    std::atomic<HWND> ripple_hwnd_{nullptr};
    std::atomic<bool> capture_excluded_{true};

    std::mutex state_mtx_;
    RectPx pending_border_{};
    int pending_ripple_x_ = 0;
    int pending_ripple_y_ = 0;
    RippleKind pending_ripple_kind_ = RippleKind::LeftClick;

    // UI-thread-only fields
    HBRUSH border_brush_ = nullptr;
    int last_border_w_ = 0;
    int last_border_h_ = 0;
    bool badge_rendered_ = false;
    int badge_w_ = 0;
    int badge_h_ = 0;
    int badge_last_x_ = 0;
    int badge_last_y_ = 0;
    int active_ripple_x_ = 0;
    int active_ripple_y_ = 0;
    RippleKind active_ripple_kind_ = RippleKind::LeftClick;
    int ripple_frame_ = 0;
};

inline void show_border_for_rect(const RectPx& rect) {
    OverlayEngine::instance().show_border(rect);
}

inline void show_border_for_hwnd(const MonitorSnapshot& snap, HWND hwnd) {
    if (hwnd == nullptr) return;
    const HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    for (const auto& m : snap.monitors) {
        if (m.hmonitor == hmon) {
            OverlayEngine::instance().show_border(m.rect_px);
            return;
        }
    }
}

inline void show_ripple(int px, int py, RippleKind kind) {
    OverlayEngine::instance().show_ripple(px, py, kind);
}

inline bool is_overlay_hwnd(HWND hwnd) {
    return OverlayEngine::instance().is_overlay_hwnd(hwnd);
}

inline void hide_all_sync(DWORD timeout_ms = 80) {
    OverlayEngine::instance().hide_all_sync(timeout_ms);
}

inline void shutdown() {
    OverlayEngine::instance().shutdown();
}

struct ScopedCaptureHide {
    ScopedCaptureHide() {
        auto& eng = OverlayEngine::instance();
        if (eng.is_running() && !eng.is_excluded_from_capture()) {
            eng.hide_all_sync(80);
            Sleep(15);
        }
    }
    ScopedCaptureHide(const ScopedCaptureHide&) = delete;
    ScopedCaptureHide& operator=(const ScopedCaptureHide&) = delete;
};

struct OverlayShutdownGuard {
    ~OverlayShutdownGuard() {
        shutdown();
    }
};

// Non-visible OS capability probe for --self-test (zero screen flash).
inline bool probe_wda_exclude_from_capture() {
    HWND h = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"STATIC",
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr
    );
    if (h == nullptr) {
        return false;
    }
    const bool ok = (SetWindowDisplayAffinity(h, WDA_EXCLUDEFROMCAPTURE) != 0);
    DestroyWindow(h);
    return ok;
}

}  // namespace win_cua::overlay