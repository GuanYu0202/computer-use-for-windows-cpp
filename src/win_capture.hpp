#pragma once

#include <windows.h>
#include <objidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus

#pragma warning(push, 0)
#include <gdiplus.h>
#pragma warning(pop)

#include <nlohmann/json.hpp>

#include "base64.hpp"
#include "utf_util.hpp"
#include "win_dpi_monitor.hpp"
#include "win_window.hpp"
#include "win_overlay.hpp"

namespace win_cua {

using json = nlohmann::json;

struct ScreenDcGuard {
    HDC dc = nullptr;
    explicit ScreenDcGuard(HDC d) : dc(d) {}
    ~ScreenDcGuard() {
        if (dc != nullptr) {
            ReleaseDC(nullptr, dc);
        }
    }
    ScreenDcGuard(const ScreenDcGuard&) = delete;
    ScreenDcGuard& operator=(const ScreenDcGuard&) = delete;
};

struct MemDcGuard {
    HDC dc = nullptr;
    explicit MemDcGuard(HDC d) : dc(d) {}
    ~MemDcGuard() {
        if (dc != nullptr) {
            DeleteDC(dc);
        }
    }
    MemDcGuard(const MemDcGuard&) = delete;
    MemDcGuard& operator=(const MemDcGuard&) = delete;
};

struct GdiObjectGuard {
    HGDIOBJ obj = nullptr;
    explicit GdiObjectGuard(HGDIOBJ o) : obj(o) {}
    ~GdiObjectGuard() {
        if (obj != nullptr) {
            DeleteObject(obj);
        }
    }
    GdiObjectGuard(const GdiObjectGuard&) = delete;
    GdiObjectGuard& operator=(const GdiObjectGuard&) = delete;
};

struct SelectObjectGuard {
    HDC dc = nullptr;
    HGDIOBJ old_obj = nullptr;
    SelectObjectGuard(HDC d, HGDIOBJ new_obj) : dc(d), old_obj(SelectObject(d, new_obj)) {}
    ~SelectObjectGuard() {
        if (dc != nullptr && old_obj != nullptr && old_obj != HGDI_ERROR) {
            SelectObject(dc, old_obj);
        }
    }
    bool ok() const { return old_obj != nullptr && old_obj != HGDI_ERROR; }
    SelectObjectGuard(const SelectObjectGuard&) = delete;
    SelectObjectGuard& operator=(const SelectObjectGuard&) = delete;
};

struct StreamGuard {
    IStream* s = nullptr;
    StreamGuard() = default;
    ~StreamGuard() {
        if (s != nullptr) {
            s->Release();
        }
    }
    StreamGuard(const StreamGuard&) = delete;
    StreamGuard& operator=(const StreamGuard&) = delete;
};

class GdiplusSession {
public:
    GdiplusSession() {
        Gdiplus::GdiplusStartupInput input;
        ok_ = (Gdiplus::GdiplusStartup(&token_, &input, nullptr) == Gdiplus::Ok);
    }
    ~GdiplusSession() {
        if (ok_) {
            Gdiplus::GdiplusShutdown(token_);
        }
    }
    bool ok() const { return ok_; }
    GdiplusSession(const GdiplusSession&) = delete;
    GdiplusSession& operator=(const GdiplusSession&) = delete;

private:
    ULONG_PTR token_ = 0;
    bool ok_ = false;
};

struct CaptureRequest {
    std::string monitor_id = "primary";
    int x1 = 0;
    int y1 = 0;
    int x2 = 1000;
    int y2 = 1000;
    bool show_cursor = true;
    bool draw_grid = false;
    int max_width = 1280;
    int max_height = 1280;
    std::string format = "jpeg";  // "jpeg" or "png"
    ULONG jpeg_quality = 88;
};

struct CaptureResult {
    std::vector<std::uint8_t> encoded_bytes;
    std::string mime_type;
    json metadata;
};

inline bool raw_capture_enabled() {
    const std::string v = ascii_lower(trim_ascii(wide_to_utf8(get_env_wide(L"COMPUTER_USE_FOR_WINDOWS_CPP_SAVE_RAW"))));
    return v == "1" || v == "true" || v == "yes";
}

inline std::optional<std::filesystem::path> resolve_raw_capture_dir(std::string& error_out) {
    const std::wstring override_dir = get_env_wide(L"COMPUTER_USE_FOR_WINDOWS_CPP_RAW_DIR");
    if (!override_dir.empty()) {
        std::filesystem::path p(override_dir);
        if (!p.is_absolute()) {
            error_out = "COMPUTER_USE_FOR_WINDOWS_CPP_RAW_DIR must be an absolute path.";
            return std::nullopt;
        }
        return p;
    }
    const std::wstring local_app_data = get_env_wide(L"LOCALAPPDATA");
    if (local_app_data.empty()) {
        error_out = "LOCALAPPDATA environment variable is unavailable.";
        return std::nullopt;
    }
    return std::filesystem::path(local_app_data) / L"computer-use-for-windows-cpp" / L"captures";
}

inline std::optional<CLSID> get_encoder_clsid(const wchar_t* mime_type) {
    UINT num = 0;
    UINT size = 0;
    if (Gdiplus::GetImageEncodersSize(&num, &size) != Gdiplus::Ok || size == 0 || num == 0) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> buf(size);
    auto* infos = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(num, size, infos) != Gdiplus::Ok) {
        return std::nullopt;
    }
    for (UINT i = 0; i < num; ++i) {
        if (infos[i].MimeType != nullptr && wcscmp(infos[i].MimeType, mime_type) == 0) {
            return infos[i].Clsid;
        }
    }
    return std::nullopt;
}

inline bool encode_bitmap(
    Gdiplus::Bitmap& bmp,
    bool as_png,
    ULONG jpeg_quality,
    std::vector<std::uint8_t>& out_bytes,
    std::string& error_out
) {
    const wchar_t* mime = as_png ? L"image/png" : L"image/jpeg";
    const auto clsid = get_encoder_clsid(mime);
    if (!clsid) {
        error_out = "GDI+ image encoder not found.";
        return false;
    }

    StreamGuard stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream.s)) || stream.s == nullptr) {
        error_out = "CreateStreamOnHGlobal failed.";
        return false;
    }

    Gdiplus::Status st = Gdiplus::GenericError;
    if (as_png) {
        st = bmp.Save(stream.s, &(*clsid), nullptr);
    } else {
        ULONG q = std::clamp<ULONG>(jpeg_quality, 40, 95);
        Gdiplus::EncoderParameters params{};
        params.Count = 1;
        params.Parameter[0].Guid = Gdiplus::EncoderQuality;
        params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
        params.Parameter[0].NumberOfValues = 1;
        params.Parameter[0].Value = &q;
        st = bmp.Save(stream.s, &(*clsid), &params);
    }

    if (st != Gdiplus::Ok) {
        error_out = "GDI+ Bitmap::Save failed (status=" + std::to_string(static_cast<int>(st)) + ").";
        return false;
    }

    HGLOBAL h_mem = nullptr;
    if (FAILED(GetHGlobalFromStream(stream.s, &h_mem)) || h_mem == nullptr) {
        error_out = "GetHGlobalFromStream failed.";
        return false;
    }

    const SIZE_T mem_size = GlobalSize(h_mem);
    if (mem_size == 0) {
        error_out = "Encoded image buffer is empty.";
        return false;
    }

    void* locked = GlobalLock(h_mem);
    if (locked == nullptr) {
        error_out = "GlobalLock failed.";
        return false;
    }
    out_bytes.resize(static_cast<std::size_t>(mem_size));
    std::memcpy(out_bytes.data(), locked, static_cast<std::size_t>(mem_size));
    GlobalUnlock(h_mem);
    return true;
}

inline void try_save_raw_png(
    Gdiplus::Bitmap& src_bmp,
    std::string_view tag,
    json& saved_path_out,
    json& save_error_out
) {
    saved_path_out = nullptr;
    save_error_out = nullptr;
    if (!raw_capture_enabled()) {
        return;
    }
    std::string dir_err;
    auto dir = resolve_raw_capture_dir(dir_err);
    if (!dir) {
        save_error_out = dir_err;
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(*dir, ec);
    if (ec) {
        save_error_out = "Failed to create raw capture directory: " + ec.message();
        return;
    }
    static std::atomic<std::uint32_t> seq{0};
    const std::uint32_t idx = ++seq;
    const std::string fname = local_timestamp_compact() + "_" + std::string(tag) + "_" + std::to_string(idx) + ".png";
    const auto fname_w = utf8_to_wide(fname);
    if (!fname_w) {
        save_error_out = "Failed to encode raw filename.";
        return;
    }
    const std::filesystem::path full_path = *dir / *fname_w;
    std::vector<std::uint8_t> png_bytes;
    std::string enc_err;
    if (!encode_bitmap(src_bmp, true, 100, png_bytes, enc_err)) {
        save_error_out = enc_err;
        return;
    }
    std::ofstream ofs(full_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        save_error_out = "Failed opening raw PNG file for write.";
        return;
    }
    ofs.write(reinterpret_cast<const char*>(png_bytes.data()), static_cast<std::streamsize>(png_bytes.size()));
    ofs.flush();
    if (!ofs.good()) {
        save_error_out = "Failed writing raw PNG file.";
        return;
    }
    saved_path_out = wide_to_utf8(full_path.wstring());
}

inline bool is_dib_likely_blank_black(const void* dib_bits, int width, int height) {
    if (dib_bits == nullptr || width <= 0 || height <= 0) {
        return true;
    }
    const auto* pixels = static_cast<const std::uint32_t*>(dib_bits);
    const std::size_t total = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t step = std::max<std::size_t>(1, total / 4096);
    for (std::size_t i = 0; i < total; i += step) {
        if ((pixels[i] & 0x00FFFFFFu) != 0u) {
            return false;
        }
    }
    return true;
}

inline void draw_pill_label(
    Gdiplus::Graphics& g,
    Gdiplus::REAL x,
    Gdiplus::REAL y,
    const std::wstring& text,
    bool align_right,
    bool align_bottom
) {
    Gdiplus::FontFamily mono(L"Consolas");
    const Gdiplus::FontFamily* fam = mono.IsAvailable() ? &mono : Gdiplus::FontFamily::GenericMonospace();
    Gdiplus::Font font(fam, 11.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    const Gdiplus::StringFormat* sf = Gdiplus::StringFormat::GenericTypographic();

    Gdiplus::RectF bounds{};
    g.MeasureString(text.c_str(), -1, &font, Gdiplus::PointF(0.0f, 0.0f), sf, &bounds);

    constexpr Gdiplus::REAL kPadX = 6.0f;
    constexpr Gdiplus::REAL kPadY = 3.0f;
    const Gdiplus::REAL w = bounds.Width + kPadX * 2.0f;
    const Gdiplus::REAL h = bounds.Height + kPadY * 2.0f;
    const Gdiplus::REAL rx = align_right ? (x - w) : x;
    const Gdiplus::REAL ry = align_bottom ? (y - h) : y;

    Gdiplus::SolidBrush bg(Gdiplus::Color(220, 20, 20, 20));
    Gdiplus::SolidBrush fg(Gdiplus::Color(255, 255, 255, 255));
    g.FillRectangle(&bg, rx, ry, w, h);
    g.DrawString(text.c_str(), -1, &font, Gdiplus::PointF(rx + kPadX, ry + kPadY), sf, &fg);
}

inline int grid_step(const CaptureRequest& req) {
    const int span = std::max(req.x2 - req.x1, req.y2 - req.y1);
    return span > 600 ? 100 : (span > 300 ? 50 : 25);
}

// Use the same rounded source pixel as mouse input, including negative monitor origins.
inline int grid_pixel(int tick, int origin, int extent, int start, int length, int output) {
    std::string err;
    const auto px = norm_to_pixel_coord(tick, origin, extent, "tick", err);
    if (!px || length <= 1 || output <= 1) return 0;
    return static_cast<int>(std::lround(static_cast<double>(*px - start) * (output - 1) / (length - 1)));
}

inline bool draw_capture_grid(Gdiplus::Graphics& g, const CaptureRequest& req,
                              const RectPx& target, const RectPx& crop, int w, int h) {
    const int step = grid_step(req);
    Gdiplus::Pen pen(Gdiplus::Color(100, 0, 200, 255), 1.0f);
    g.SetSmoothingMode(Gdiplus::SmoothingModeNone);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeNone);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    // Draw both axes before labels. Skip labels that would collide on small captures.
    for (bool labels : {false, true}) {
        for (bool x : {true, false}) {
            const int lo = x ? req.x1 : req.y1;
            const int hi = x ? req.x2 : req.y2;
            int next = x ? 0 : 21;
            for (int t = ((lo + step - 1) / step) * step; t <= hi; t += step) {
                const int p = x ? grid_pixel(t, target.left, target.width(), crop.left, crop.width(), w)
                                : grid_pixel(t, target.top, target.height(), crop.top, crop.height(), h);
                if (!labels) {
                    if (g.DrawLine(&pen, x ? p : 0, x ? 0 : p, x ? p : w - 1, x ? h - 1 : p) != Gdiplus::Ok)
                        return false;
                } else if (w >= 42 && h >= 21) {
                    const int pos = x ? std::clamp(p - 20, 0, w - 42) : std::clamp(p - 10, 0, h - 21);
                    if (pos < next) continue;
                    draw_pill_label(g, x ? static_cast<float>(pos) : 0.0f,
                                    x ? 0.0f : static_cast<float>(pos), std::to_wstring(t), false, false);
                    next = pos + (x ? 42 : 21);
                }
            }
        }
    }
    return g.GetLastStatus() == Gdiplus::Ok;
}

inline std::optional<CaptureResult> capture_screen(
    const MonitorSnapshot& snap,
    const CaptureRequest& req,
    std::string& error_out
) {
    const std::string fmt = ascii_lower(trim_ascii(req.format));
    if (fmt != "jpeg" && fmt != "png") {
        error_out = "Invalid format '" + req.format + "'. Use 'jpeg' or 'png'.";
        return std::nullopt;
    }
    if (req.max_width < 320 || req.max_width > 3840) {
        error_out = "max_width must be in 320..3840.";
        return std::nullopt;
    }
    if (req.max_height < 320 || req.max_height > 3840) {
        error_out = "max_height must be in 320..3840.";
        return std::nullopt;
    }

    const auto target = resolve_capture_target(snap, req.monitor_id, error_out);
    if (!target) {
        return std::nullopt;
    }

    const auto region_px = region_norm_to_px(target->rect_px, req.x1, req.y1, req.x2, req.y2, error_out);
    if (!region_px) {
        return std::nullopt;
    }

    const int cap_w = region_px->width();
    const int cap_h = region_px->height();
    constexpr std::uint64_t kMaxCapturePixels = 134217728ULL;  // ~512 MiB 32bpp guard
    if (cap_w <= 0 || cap_h <= 0 ||
        static_cast<std::uint64_t>(cap_w) * static_cast<std::uint64_t>(cap_h) > kMaxCapturePixels) {
        error_out = "Requested capture dimensions are invalid or too large.";
        return std::nullopt;
    }

    overlay::ScopedCaptureHide overlay_hide_guard;
    ScreenDcGuard screen_dc(GetDC(nullptr));
    if (screen_dc.dc == nullptr) {
        error_out = "GetDC(nullptr) failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }
    MemDcGuard mem_dc(CreateCompatibleDC(screen_dc.dc));
    if (mem_dc.dc == nullptr) {
        error_out = "CreateCompatibleDC failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cap_w;
    bmi.bmiHeader.biHeight = -cap_h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* dib_bits = nullptr;
    GdiObjectGuard dib(CreateDIBSection(screen_dc.dc, &bmi, DIB_RGB_COLORS, &dib_bits, nullptr, 0));
    if (dib.obj == nullptr || dib_bits == nullptr) {
        error_out = "CreateDIBSection failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }

    SelectObjectGuard sel(mem_dc.dc, dib.obj);
    if (!sel.ok()) {
        error_out = "SelectObject failed.";
        return std::nullopt;
    }

    if (!BitBlt(mem_dc.dc, 0, 0, cap_w, cap_h, screen_dc.dc, region_px->left, region_px->top, SRCCOPY)) {
        error_out = "BitBlt failed (session may be locked, UAC secure desktop active, or disconnected; Win32 error=" +
                    std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }
    GdiFlush();

    Gdiplus::Bitmap src_bmp(cap_w, cap_h, cap_w * 4, PixelFormat32bppRGB, static_cast<BYTE*>(dib_bits));
    if (src_bmp.GetLastStatus() != Gdiplus::Ok) {
        error_out = "Failed to wrap captured DIB in GDI+ Bitmap.";
        return std::nullopt;
    }
    src_bmp.SetResolution(96.0f, 96.0f);

    json raw_saved_path = nullptr;
    json raw_save_error = nullptr;
    const std::string tag = target->id + "_" + std::to_string(req.x1) + "_" + std::to_string(req.y1) + "_" +
                            std::to_string(req.x2) + "_" + std::to_string(req.y2);
    try_save_raw_png(src_bmp, tag, raw_saved_path, raw_save_error);

    const double scale_w = static_cast<double>(req.max_width) / static_cast<double>(cap_w);
    const double scale_h = static_cast<double>(req.max_height) / static_cast<double>(cap_h);
    const double scale = std::min({1.0, scale_w, scale_h});
    const int dst_w = std::max(1, static_cast<int>(std::lround(static_cast<double>(cap_w) * scale)));
    const int dst_h = std::max(1, static_cast<int>(std::lround(static_cast<double>(cap_h) * scale)));

    Gdiplus::Bitmap dst_bmp(dst_w, dst_h, PixelFormat32bppRGB);
    if (dst_bmp.GetLastStatus() != Gdiplus::Ok) {
        error_out = "Failed to allocate destination GDI+ Bitmap.";
        return std::nullopt;
    }
    dst_bmp.SetResolution(96.0f, 96.0f);

    Gdiplus::Graphics g(&dst_bmp);
    g.SetInterpolationMode(
        (dst_w == cap_w && dst_h == cap_h)
            ? Gdiplus::InterpolationModeNearestNeighbor
            : Gdiplus::InterpolationModeHighQualityBicubic
    );
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    const Gdiplus::Status draw_st = g.DrawImage(
        &src_bmp,
        Gdiplus::Rect(0, 0, dst_w, dst_h),
        0,
        0,
        cap_w,
        cap_h,
        Gdiplus::UnitPixel
    );
    if (draw_st != Gdiplus::Ok) {
        error_out = "GDI+ DrawImage failed.";
        return std::nullopt;
    }

    bool cursor_known = false;
    bool cursor_visible = false;
    bool cursor_in_region = false;
    POINT cursor_pt{};

    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (GetCursorInfo(&ci)) {
        cursor_known = true;
        cursor_visible = (ci.flags & CURSOR_SHOWING) != 0;
        cursor_pt = ci.ptScreenPos;
    } else if (GetCursorPos(&cursor_pt)) {
        cursor_known = true;
        cursor_visible = true;
    }

    json cursor_json = nullptr;
    if (cursor_known) {
        cursor_in_region = cursor_visible && region_px->contains(cursor_pt.x, cursor_pt.y);
        cursor_json = {
            {"visible", cursor_visible},
            {"in_region", cursor_in_region},
            {"pixel_x", static_cast<int>(cursor_pt.x)},
            {"pixel_y", static_cast<int>(cursor_pt.y)},
        };
        if (target->rect_px.contains(cursor_pt.x, cursor_pt.y)) {
            cursor_json["norm_x"] = pixel_to_norm(cursor_pt.x, target->rect_px.left, target->rect_px.width());
            cursor_json["norm_y"] = pixel_to_norm(cursor_pt.y, target->rect_px.top, target->rect_px.height());
        }

        if (req.show_cursor && cursor_in_region) {
            const auto cx = static_cast<Gdiplus::REAL>(
                static_cast<double>(cursor_pt.x - region_px->left) * static_cast<double>(dst_w) / static_cast<double>(cap_w)
            );
            const auto cy = static_cast<Gdiplus::REAL>(
                static_cast<double>(cursor_pt.y - region_px->top) * static_cast<double>(dst_h) / static_cast<double>(cap_h)
            );
            constexpr Gdiplus::REAL kR = 9.0f;
            Gdiplus::Pen white_pen(Gdiplus::Color(255, 255, 255, 255), 3.0f);
            Gdiplus::Pen red_pen(Gdiplus::Color(255, 230, 40, 40), 1.8f);
            g.DrawEllipse(&white_pen, cx - kR, cy - kR, kR * 2.0f, kR * 2.0f);
            g.DrawEllipse(&red_pen, cx - kR, cy - kR, kR * 2.0f, kR * 2.0f);
            g.DrawLine(&red_pen, cx - kR - 5.0f, cy, cx - kR + 2.0f, cy);
            g.DrawLine(&red_pen, cx + kR - 2.0f, cy, cx + kR + 5.0f, cy);
            g.DrawLine(&red_pen, cx, cy - kR - 5.0f, cx, cy - kR + 2.0f);
            g.DrawLine(&red_pen, cx, cy + kR - 2.0f, cx, cy + kR + 5.0f);
        }
    }

    const bool is_zoomed = (req.x1 != 0 || req.y1 != 0 || req.x2 != 1000 || req.y2 != 1000);
    if (req.draw_grid) {
        if (!draw_capture_grid(g, req, target->rect_px, *region_px, dst_w, dst_h)) {
            error_out = "GDI+ grid rendering failed.";
            return std::nullopt;
        }
    } else if (is_zoomed || target->is_virtual) {
        const auto tl_w = utf8_to_wide(
            target->id + " (" + std::to_string(req.x1) + "," + std::to_string(req.y1) + ")"
        );
        const auto br_w = utf8_to_wide(
            "(" + std::to_string(req.x2) + "," + std::to_string(req.y2) + ")"
        );
        if (tl_w) {
            draw_pill_label(g, 4.0f, 4.0f, *tl_w, false, false);
        }
        if (br_w) {
            draw_pill_label(g, static_cast<Gdiplus::REAL>(dst_w - 4), static_cast<Gdiplus::REAL>(dst_h - 4), *br_w, true, true);
        }
    }

    CaptureResult res;
    const bool as_png = (fmt == "png");
    if (!encode_bitmap(dst_bmp, as_png, req.jpeg_quality, res.encoded_bytes, error_out)) {
        return std::nullopt;
    }
    res.mime_type = as_png ? "image/png" : "image/jpeg";
    res.metadata = {
        {"monitor_id", target->id},
        {"is_virtual", target->is_virtual},
        {"non_rectangular_gaps", target->non_rectangular_gaps},
        {"target_rect_px", target->rect_px.to_json()},
        {"region_norm", {{"x1", req.x1}, {"y1", req.y1}, {"x2", req.x2}, {"y2", req.y2}}},
        {"region_px", region_px->to_json()},
        {"image_size_px", {{"width", dst_w}, {"height", dst_h}}},
        {"format", fmt},
        {"encoded_bytes", res.encoded_bytes.size()},
        {"coord_note", "Coordinates (0..1000) are relative to target_rect_px for this monitor_id, even when zoomed."},
        {"cursor", cursor_json},
        {"raw_saved_path", raw_saved_path},
    };
    if (req.draw_grid) {
        res.metadata["grid_enabled"] = true;
        res.metadata["grid_step_norm"] = grid_step(req);
    }
    if (!raw_save_error.is_null()) {
        res.metadata["raw_save_error"] = raw_save_error;
    }
    return res;
}

inline std::optional<CaptureResult> capture_window_by_hwnd(
    std::uint64_t raw_hwnd,
    int max_width,
    int max_height,
    std::string_view format,
    ULONG jpeg_quality,
    const MonitorSnapshot& snap,
    std::string& error_out
) {
    if (raw_hwnd == 0) {
        error_out = "Invalid hwnd=0.";
        return std::nullopt;
    }
    const std::string fmt = ascii_lower(trim_ascii(format));
    if (fmt != "jpeg" && fmt != "png") {
        error_out = "Invalid format '" + std::string(format) + "'. Use 'jpeg' or 'png'.";
        return std::nullopt;
    }
    if (max_width < 320 || max_width > 3840 || max_height < 320 || max_height > 3840) {
        error_out = "max_width and max_height must be in 320..3840.";
        return std::nullopt;
    }

    HWND target = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(raw_hwnd));
    if (!IsWindow(target)) {
        error_out = "Window hwnd=" + std::to_string(raw_hwnd) + " does not exist.";
        return std::nullopt;
    }
    const std::uint64_t original_hwnd = raw_hwnd;
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        RECT rc_chk{};
        const bool zero_rect = !GetWindowRect(target, &rc_chk) ||
                               (rc_chk.right - rc_chk.left <= 0) ||
                               (rc_chk.bottom - rc_chk.top <= 0);
        if (is_delphi_wrapper_class(get_window_class_utf8(target)) || (!IsIconic(target) && zero_rect)) {
            HWND real_h = resolve_real_window_for_pid(pid, target);
            if (real_h != nullptr && real_h != target) {
                target = real_h;
                raw_hwnd = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target));
            }
        }
    }
    if (IsIconic(target)) {
        error_out = "Target window is minimized; call focus_window first before capture_window.";
        return std::nullopt;
    }

    RECT rc{};
    if (!GetWindowRect(target, &rc)) {
        error_out = "GetWindowRect failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }
    const RectPx win_rect{rc.left, rc.top, rc.right, rc.bottom};
    const int cap_w = win_rect.width();
    const int cap_h = win_rect.height();
    constexpr std::uint64_t kMaxCapturePixels = 134217728ULL;
    if (cap_w <= 0 || cap_h <= 0 ||
        static_cast<std::uint64_t>(cap_w) * static_cast<std::uint64_t>(cap_h) > kMaxCapturePixels) {
        error_out = "Target window dimensions are invalid or too large.";
        return std::nullopt;
    }

    overlay::ScopedCaptureHide overlay_hide_guard;
    ScreenDcGuard screen_dc(GetDC(nullptr));
    if (screen_dc.dc == nullptr) {
        error_out = "GetDC(nullptr) failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }
    MemDcGuard mem_dc(CreateCompatibleDC(screen_dc.dc));
    if (mem_dc.dc == nullptr) {
        error_out = "CreateCompatibleDC failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cap_w;
    bmi.bmiHeader.biHeight = -cap_h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* dib_bits = nullptr;
    GdiObjectGuard dib(CreateDIBSection(screen_dc.dc, &bmi, DIB_RGB_COLORS, &dib_bits, nullptr, 0));
    if (dib.obj == nullptr || dib_bits == nullptr) {
        error_out = "CreateDIBSection failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }

    SelectObjectGuard sel(mem_dc.dc, dib.obj);
    if (!sel.ok()) {
        error_out = "SelectObject failed.";
        return std::nullopt;
    }

    std::string capture_method = "PrintWindow(PW_RENDERFULLCONTENT)";
    if (!PrintWindow(target, mem_dc.dc, PW_RENDERFULLCONTENT)) {
        capture_method = "PrintWindow(legacy)";
        if (!PrintWindow(target, mem_dc.dc, 0)) {
            error_out = "PrintWindow failed for hwnd=" + std::to_string(raw_hwnd) +
                        " (Win32 error=" + std::to_string(GetLastError()) +
                        "). Fallback: call focus_window and take_screenshot.";
            return std::nullopt;
        }
    }
    GdiFlush();

    const bool likely_blank = is_dib_likely_blank_black(dib_bits, cap_w, cap_h);

    Gdiplus::Bitmap src_bmp(cap_w, cap_h, cap_w * 4, PixelFormat32bppRGB, static_cast<BYTE*>(dib_bits));
    if (src_bmp.GetLastStatus() != Gdiplus::Ok) {
        error_out = "Failed to wrap PrintWindow DIB in GDI+ Bitmap.";
        return std::nullopt;
    }
    src_bmp.SetResolution(96.0f, 96.0f);

    json raw_saved_path = nullptr;
    json raw_save_error = nullptr;
    try_save_raw_png(src_bmp, "hwnd_" + std::to_string(raw_hwnd), raw_saved_path, raw_save_error);

    const double scale_w = static_cast<double>(max_width) / static_cast<double>(cap_w);
    const double scale_h = static_cast<double>(max_height) / static_cast<double>(cap_h);
    const double scale = std::min({1.0, scale_w, scale_h});
    const int dst_w = std::max(1, static_cast<int>(std::lround(static_cast<double>(cap_w) * scale)));
    const int dst_h = std::max(1, static_cast<int>(std::lround(static_cast<double>(cap_h) * scale)));

    Gdiplus::Bitmap dst_bmp(dst_w, dst_h, PixelFormat32bppRGB);
    if (dst_bmp.GetLastStatus() != Gdiplus::Ok) {
        error_out = "Failed to allocate destination GDI+ Bitmap.";
        return std::nullopt;
    }
    dst_bmp.SetResolution(96.0f, 96.0f);

    Gdiplus::Graphics g(&dst_bmp);
    g.SetInterpolationMode(
        (dst_w == cap_w && dst_h == cap_h)
            ? Gdiplus::InterpolationModeNearestNeighbor
            : Gdiplus::InterpolationModeHighQualityBicubic
    );
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    if (g.DrawImage(&src_bmp, Gdiplus::Rect(0, 0, dst_w, dst_h), 0, 0, cap_w, cap_h, Gdiplus::UnitPixel) != Gdiplus::Ok) {
        error_out = "GDI+ DrawImage failed.";
        return std::nullopt;
    }

    CaptureResult res;
    const bool as_png = (fmt == "png");
    if (!encode_bitmap(dst_bmp, as_png, jpeg_quality, res.encoded_bytes, error_out)) {
        return std::nullopt;
    }
    res.mime_type = as_png ? "image/png" : "image/jpeg";

    const std::string mon_id = find_monitor_id_for_hwnd(snap, target);
    json mon_norm_bounds = nullptr;
    bool partially_off_monitor = false;
    for (const auto& m : snap.monitors) {
        if (m.id == mon_id) {
            const int cl = std::clamp(win_rect.left, m.rect_px.left, m.rect_px.right - 1);
            const int ct = std::clamp(win_rect.top, m.rect_px.top, m.rect_px.bottom - 1);
            const int cr = std::clamp(win_rect.right - 1, m.rect_px.left, m.rect_px.right - 1);
            const int cb = std::clamp(win_rect.bottom - 1, m.rect_px.top, m.rect_px.bottom - 1);
            partially_off_monitor =
                (win_rect.left < m.rect_px.left || win_rect.top < m.rect_px.top ||
                 win_rect.right > m.rect_px.right || win_rect.bottom > m.rect_px.bottom);
            mon_norm_bounds = {
                {"x1", pixel_to_norm(cl, m.rect_px.left, m.rect_px.width())},
                {"y1", pixel_to_norm(ct, m.rect_px.top, m.rect_px.height())},
                {"x2", pixel_to_norm(cr, m.rect_px.left, m.rect_px.width())},
                {"y2", pixel_to_norm(cb, m.rect_px.top, m.rect_px.height())},
            };
            break;
        }
    }

    const auto win_info = query_window_info(target, snap, false);
    res.metadata = {
        {"hwnd", raw_hwnd},
        {"title", win_info.has_value() ? (*win_info)["title"] : json(nullptr)},
        {"class_name", win_info.has_value() ? (*win_info)["class_name"] : json(nullptr)},
        {"monitor_id", mon_id},
        {"window_rect_px", win_rect.to_json()},
        {"monitor_norm_bounds", mon_norm_bounds},
        {"partially_off_monitor", partially_off_monitor},
        {"capture_method", capture_method},
        {"likely_blank", likely_blank},
        {"image_size_px", {{"width", dst_w}, {"height", dst_h}}},
        {"format", fmt},
        {"encoded_bytes", res.encoded_bytes.size()},
        {"raw_saved_path", raw_saved_path},
    };
    if (raw_hwnd != original_hwnd) {
        res.metadata["redirected_from_hwnd"] = original_hwnd;
    }
    if (likely_blank) {
        res.metadata["warning"] = "Captured window appears solid black (possible GPU/DRM overlay).";
        res.metadata["hint"] = "Use focus_window then take_screenshot on the target monitor.";
    }
    if (!raw_save_error.is_null()) {
        res.metadata["raw_save_error"] = raw_save_error;
    }
    return res;
}

}  // namespace win_cua