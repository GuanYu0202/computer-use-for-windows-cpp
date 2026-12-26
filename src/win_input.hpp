#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "safety.hpp"
#include "utf_util.hpp"
#include "win_dpi_monitor.hpp"
#include "win_window.hpp"
#include "win_overlay.hpp"

#ifndef MOUSEEVENTF_HWHEEL
#define MOUSEEVENTF_HWHEEL 0x01000
#endif

#ifndef MAPVK_VK_TO_VSC
#define MAPVK_VK_TO_VSC 0
#endif

namespace win_cua {

using json = nlohmann::json;

inline bool is_extended_vk(WORD vk) {
    switch (vk) {
        case VK_PRIOR:
        case VK_NEXT:
        case VK_END:
        case VK_HOME:
        case VK_LEFT:
        case VK_UP:
        case VK_RIGHT:
        case VK_DOWN:
        case VK_INSERT:
        case VK_DELETE:
        case VK_LWIN:
        case VK_RWIN:
        case VK_APPS:
        case VK_RCONTROL:
        case VK_RMENU:
        case VK_DIVIDE:
            return true;
        default:
            return false;
    }
}

inline std::optional<DWORD> resolve_mouse_up_flag(std::string_view button, std::string& error_out) {
    const std::string b = ascii_lower(trim_ascii(button));
    if (b.empty() || b == "left") return MOUSEEVENTF_LEFTUP;
    if (b == "right") return MOUSEEVENTF_RIGHTUP;
    if (b == "middle") return MOUSEEVENTF_MIDDLEUP;
    error_out = "Invalid mouse button '" + std::string(button) + "'. Use 'left', 'right', or 'middle'.";
    return std::nullopt;
}

inline std::optional<WORD> resolve_key_vk(std::string_view raw) {
    static const std::unordered_map<std::string, WORD> kMap = [] {
        std::unordered_map<std::string, WORD> m{
            {"ctrl", VK_CONTROL}, {"control", VK_CONTROL}, {"lctrl", VK_LCONTROL}, {"rctrl", VK_RCONTROL},
            {"shift", VK_SHIFT}, {"lshift", VK_LSHIFT}, {"rshift", VK_RSHIFT},
            {"alt", VK_MENU}, {"menu", VK_MENU}, {"lalt", VK_LMENU}, {"ralt", VK_RMENU},
            {"win", VK_LWIN}, {"super", VK_LWIN}, {"meta", VK_LWIN}, {"lwin", VK_LWIN}, {"rwin", VK_RWIN},
            {"enter", VK_RETURN}, {"return", VK_RETURN},
            {"esc", VK_ESCAPE}, {"escape", VK_ESCAPE},
            {"tab", VK_TAB}, {"space", VK_SPACE},
            {"backspace", VK_BACK}, {"bs", VK_BACK},
            {"delete", VK_DELETE}, {"del", VK_DELETE},
            {"insert", VK_INSERT}, {"ins", VK_INSERT},
            {"home", VK_HOME}, {"end", VK_END},
            {"pageup", VK_PRIOR}, {"pgup", VK_PRIOR},
            {"pagedown", VK_NEXT}, {"pgdn", VK_NEXT},
            {"left", VK_LEFT}, {"up", VK_UP}, {"right", VK_RIGHT}, {"down", VK_DOWN},
            {"apps", VK_APPS}, {"contextmenu", VK_APPS},
            {"capslock", VK_CAPITAL}, {"printscreen", VK_SNAPSHOT}, {"prtsc", VK_SNAPSHOT},
            {"minus", VK_OEM_MINUS}, {"-", VK_OEM_MINUS},
            {"plus", VK_OEM_PLUS}, {"equal", VK_OEM_PLUS}, {"=", VK_OEM_PLUS},
            {"comma", VK_OEM_COMMA}, {",", VK_OEM_COMMA},
            {"period", VK_OEM_PERIOD}, {".", VK_OEM_PERIOD},
            {"slash", VK_OEM_2}, {"/", VK_OEM_2},
            {"[", VK_OEM_4}, {"]", VK_OEM_6},
        };
        for (int i = 1; i <= 12; ++i) {
            m["f" + std::to_string(i)] = static_cast<WORD>(VK_F1 + (i - 1));
        }
        for (char c = 'a'; c <= 'z'; ++c) {
            m[std::string(1, c)] = static_cast<WORD>('A' + (c - 'a'));
        }
        for (char c = '0'; c <= '9'; ++c) {
            m[std::string(1, c)] = static_cast<WORD>(c);
        }
        return m;
    }();

    const std::string key = ascii_lower(trim_ascii(raw));
    const auto it = kMap.find(key);
    if (it == kMap.end()) {
        return std::nullopt;
    }
    return it->second;
}

class MouseButtonGuard {
public:
    explicit MouseButtonGuard(DWORD up_flag) : up_flag_(up_flag) {}
    ~MouseButtonGuard() {
        release(nullptr);
    }

    bool press(std::string& error_out) {
        DWORD down_flag = 0;
        if (up_flag_ == MOUSEEVENTF_LEFTUP) down_flag = MOUSEEVENTF_LEFTDOWN;
        else if (up_flag_ == MOUSEEVENTF_RIGHTUP) down_flag = MOUSEEVENTF_RIGHTDOWN;
        else if (up_flag_ == MOUSEEVENTF_MIDDLEUP) down_flag = MOUSEEVENTF_MIDDLEDOWN;
        else {
            error_out = "Internal error: invalid mouse button flag.";
            return false;
        }

        INPUT inp{};
        inp.type = INPUT_MOUSE;
        inp.mi.dwFlags = down_flag;
        if (SendInput(1, &inp, static_cast<int>(sizeof(INPUT))) != 1) {
            error_out = "SendInput mouse-down failed (Win32 error=" + std::to_string(GetLastError()) + ").";
            return false;
        }
        pressed_ = true;
        return true;
    }

    bool release(std::string* error_out) {
        if (!pressed_) {
            return true;
        }
        pressed_ = false;
        INPUT inp{};
        inp.type = INPUT_MOUSE;
        inp.mi.dwFlags = up_flag_;
        if (SendInput(1, &inp, static_cast<int>(sizeof(INPUT))) != 1) {
            if (error_out != nullptr) {
                *error_out = "SendInput mouse-up failed (Win32 error=" + std::to_string(GetLastError()) + ").";
            }
            return false;
        }
        return true;
    }

    MouseButtonGuard(const MouseButtonGuard&) = delete;
    MouseButtonGuard& operator=(const MouseButtonGuard&) = delete;

private:
    DWORD up_flag_ = 0;
    bool pressed_ = false;
};

class KeyChordGuard {
public:
    struct PressedKey {
        WORD vk = 0;
        WORD scan = 0;
        bool scancode = false;
    };

    KeyChordGuard() = default;
    ~KeyChordGuard() {
        release_all(nullptr);
    }

    bool press_vk(WORD vk, std::string& error_out, bool use_scancode = false) {
        INPUT inp{};
        inp.type = INPUT_KEYBOARD;

        PressedKey rec{vk, 0, false};
        const DWORD ext = is_extended_vk(vk) ? KEYEVENTF_EXTENDEDKEY : 0;
        if (use_scancode) {
            const UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
            if (sc != 0) {
                rec.scan = static_cast<WORD>(sc);
                rec.scancode = true;
                inp.ki.wVk = 0;
                inp.ki.wScan = rec.scan;
                inp.ki.dwFlags = KEYEVENTF_SCANCODE | ext;
            }
        }
        if (!rec.scancode) {
            inp.ki.wVk = vk;
            inp.ki.dwFlags = ext;
        }

        if (SendInput(1, &inp, static_cast<int>(sizeof(INPUT))) != 1) {
            error_out = "SendInput key-down failed (vk=" + std::to_string(vk) +
                        ", Win32 error=" + std::to_string(GetLastError()) + ").";
            return false;
        }
        pressed_.push_back(rec);
        return true;
    }

    bool release_all(std::string* error_out) {
        bool all_ok = true;
        while (!pressed_.empty()) {
            const PressedKey rec = pressed_.back();
            pressed_.pop_back();

            INPUT inp{};
            inp.type = INPUT_KEYBOARD;
            const DWORD ext = is_extended_vk(rec.vk) ? KEYEVENTF_EXTENDEDKEY : 0;
            if (rec.scancode) {
                inp.ki.wVk = 0;
                inp.ki.wScan = rec.scan;
                inp.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP | ext;
            } else {
                inp.ki.wVk = rec.vk;
                inp.ki.dwFlags = KEYEVENTF_KEYUP | ext;
            }

            if (SendInput(1, &inp, static_cast<int>(sizeof(INPUT))) != 1) {
                all_ok = false;
                if (error_out != nullptr && error_out->empty()) {
                    *error_out = "SendInput key-up failed (vk=" + std::to_string(rec.vk) +
                                 ", Win32 error=" + std::to_string(GetLastError()) + ").";
                }
            }
            Sleep(8);
        }
        return all_ok;
    }

    KeyChordGuard(const KeyChordGuard&) = delete;
    KeyChordGuard& operator=(const KeyChordGuard&) = delete;

private:
    std::vector<PressedKey> pressed_;
};

class ClipboardGuard {
public:
    ClipboardGuard() = default;
    ~ClipboardGuard() {
        close();
    }

    bool open(std::string& error_out) {
        for (int attempt = 0; attempt < 6; ++attempt) {
            if (OpenClipboard(nullptr)) {
                open_ = true;
                return true;
            }
            Sleep(20);
        }
        error_out = "OpenClipboard failed after retries (clipboard locked by another app; Win32 error=" +
                    std::to_string(GetLastError()) + ").";
        return false;
    }

    void close() {
        if (open_) {
            CloseClipboard();
            open_ = false;
        }
    }

    ClipboardGuard(const ClipboardGuard&) = delete;
    ClipboardGuard& operator=(const ClipboardGuard&) = delete;

private:
    bool open_ = false;
};

inline std::wstring normalize_crlf_wide(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size() + 16);
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == L'\r') {
            if (i + 1 < in.size() && in[i + 1] == L'\n') {
                ++i;
            }
            out.append(L"\r\n");
        } else if (in[i] == L'\n') {
            out.append(L"\r\n");
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

inline bool write_clipboard_unicode_text(const std::wstring& text, std::string& error_out) {
    const std::size_t byte_len = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL h_mem = GlobalAlloc(GMEM_MOVEABLE, byte_len);
    if (h_mem == nullptr) {
        error_out = "GlobalAlloc failed for clipboard text.";
        return false;
    }
    void* dst = GlobalLock(h_mem);
    if (dst == nullptr) {
        GlobalFree(h_mem);
        error_out = "GlobalLock failed for clipboard text.";
        return false;
    }
    std::memcpy(dst, text.c_str(), byte_len);
    GlobalUnlock(h_mem);

    if (!EmptyClipboard()) {
        GlobalFree(h_mem);
        error_out = "EmptyClipboard failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return false;
    }
    if (SetClipboardData(CF_UNICODETEXT, h_mem) == nullptr) {
        GlobalFree(h_mem);
        error_out = "SetClipboardData(CF_UNICODETEXT) failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return false;
    }
    // Ownership of h_mem transferred to Windows on success.
    return true;
}

inline constexpr char kDriftHint[] = "Check cursor confinement and monitor_id. Re-locate with take_screenshot draw_grid:true before further input.";

inline bool move_cursor_checked(int px, int py, POINT& actual_out, bool& drifted_out, std::string& error_out) {
    if (!SetCursorPos(px, py)) {
        error_out = "SetCursorPos failed (Win32 error=" + std::to_string(GetLastError()) + "). hint: Check desktop access and elevation before retrying.";
        return false;
    }
    actual_out = POINT{px, py};
    drifted_out = false;
    if (GetCursorPos(&actual_out)) {
        drifted_out = (std::abs(actual_out.x - px) > 2 || std::abs(actual_out.y - py) > 2);
    }
    return true;
}

inline std::optional<json> move_mouse_norm(
    const MonitorSnapshot& snap,
    std::string_view monitor_id,
    int x,
    int y,
    std::string& error_out,
    const safety::WindowPolicy* policy = nullptr
) {
    if (!safety::check_abort(error_out)) return std::nullopt;
    const auto target = resolve_capture_target(snap, monitor_id, error_out);
    if (!target) return std::nullopt;
    const auto px = norm_to_pixel_coord(x, target->rect_px.left, target->rect_px.width(), "x", error_out);
    if (!px) return std::nullopt;
    const auto py = norm_to_pixel_coord(y, target->rect_px.top, target->rect_px.height(), "y", error_out);
    if (!py) return std::nullopt;
    if (!safety::point_in_any_monitor(snap, *px, *py)) {
        error_out = "Target pixel (" + std::to_string(*px) + "," + std::to_string(*py) +
                    ") falls in a non-rectangular virtual desktop gap.";
        return std::nullopt;
    }

    std::string warning;
    if (!safety::check_point_target(snap, *px, *py, error_out, &warning, policy)) return std::nullopt;
    POINT actual{};
    bool drifted = false;
    if (!move_cursor_checked(*px, *py, actual, drifted, error_out)) return std::nullopt;

    json out = {
        {"monitor_id", target->id},
        {"norm", {{"x", x}, {"y", y}}},
        {"requested_pixel", {{"x", *px}, {"y", *py}}},
        {"actual_pixel", {{"x", static_cast<int>(actual.x)}, {"y", static_cast<int>(actual.y)}}},
    };
    if (!warning.empty()) out["warning"] = warning;
    if (drifted) {
        out["warning"] = "Actual cursor differs from requested pixel (possible ClipCursor or monitor boundary).";
    }
    if (drifted) out["hint"] = kDriftHint;
    return out;
}

inline std::optional<json> click_at_norm(
    const MonitorSnapshot& snap,
    std::string_view monitor_id,
    int x,
    int y,
    std::string_view button,
    bool double_click,
    std::string& error_out,
    const safety::WindowPolicy* policy = nullptr
) {
    if (!safety::check_abort(error_out)) return std::nullopt;
    const auto up_flag = resolve_mouse_up_flag(button, error_out);
    if (!up_flag) return std::nullopt;
    const auto target = resolve_capture_target(snap, monitor_id, error_out);
    if (!target) return std::nullopt;
    const auto px = norm_to_pixel_coord(x, target->rect_px.left, target->rect_px.width(), "x", error_out);
    if (!px) return std::nullopt;
    const auto py = norm_to_pixel_coord(y, target->rect_px.top, target->rect_px.height(), "y", error_out);
    if (!py) return std::nullopt;

    std::string warning;
    if (!safety::check_point_target(snap, *px, *py, error_out, &warning, policy)) return std::nullopt;

    POINT actual{};
    bool drifted = false;
    if (!move_cursor_checked(*px, *py, actual, drifted, error_out)) return std::nullopt;
    overlay::show_border_for_rect(target->rect_px);
    const auto rkind = (*up_flag == MOUSEEVENTF_RIGHTUP) ? overlay::RippleKind::RightClick
                     : (*up_flag == MOUSEEVENTF_MIDDLEUP) ? overlay::RippleKind::MiddleOrScroll
                                                          : overlay::RippleKind::LeftClick;
    overlay::show_ripple(*px, *py, rkind);
    if (!safety::sleep_with_abort(40, error_out)) return std::nullopt;

    const int clicks = double_click ? 2 : 1;
    for (int i = 0; i < clicks; ++i) {
        if (!safety::check_abort(error_out)) return std::nullopt;
        MouseButtonGuard guard(*up_flag);
        if (!guard.press(error_out)) return std::nullopt;
        const bool slept = safety::sleep_with_abort(30, error_out);
        std::string rel_err;
        const bool released = guard.release(&rel_err);
        if (!slept) return std::nullopt;
        if (!released) {
            error_out = rel_err;
            return std::nullopt;
        }
        if (i == 0 && clicks == 2) {
            if (!safety::sleep_with_abort(60, error_out)) return std::nullopt;
        }
    }

    json out = {
        {"action", double_click ? "double_click" : "click"},
        {"button", ascii_lower(trim_ascii(button.empty() ? "left" : button))},
        {"monitor_id", target->id},
        {"norm", {{"x", x}, {"y", y}}},
        {"requested_pixel", {{"x", *px}, {"y", *py}}},
        {"actual_pixel", {{"x", static_cast<int>(actual.x)}, {"y", static_cast<int>(actual.y)}}},
    };
    if (!warning.empty()) {
        out["warning"] = warning;
    } else if (drifted) {
        out["warning"] = "Actual cursor differs from requested pixel (possible ClipCursor or monitor boundary).";
    }
    if (drifted) out["hint"] = kDriftHint;
    return out;
}

inline std::optional<json> drag_at_norm(
    const MonitorSnapshot& snap,
    std::string_view monitor_id,
    int x1,
    int y1,
    int x2,
    int y2,
    std::string_view button,
    int steps,
    int duration_ms,
    std::string& error_out,
    const safety::WindowPolicy* policy = nullptr
) {
    if (!safety::check_abort(error_out)) return std::nullopt;
    if (steps < 1 || steps > 40) {
        error_out = "steps must be in 1..40.";
        return std::nullopt;
    }
    if (duration_ms < 50 || duration_ms > 3000) {
        error_out = "duration_ms must be in 50..3000.";
        return std::nullopt;
    }
    const auto up_flag = resolve_mouse_up_flag(button, error_out);
    if (!up_flag) return std::nullopt;
    const auto target = resolve_capture_target(snap, monitor_id, error_out);
    if (!target) return std::nullopt;

    const auto sx = norm_to_pixel_coord(x1, target->rect_px.left, target->rect_px.width(), "x1", error_out);
    if (!sx) return std::nullopt;
    const auto sy = norm_to_pixel_coord(y1, target->rect_px.top, target->rect_px.height(), "y1", error_out);
    if (!sy) return std::nullopt;
    const auto ex = norm_to_pixel_coord(x2, target->rect_px.left, target->rect_px.width(), "x2", error_out);
    if (!ex) return std::nullopt;
    const auto ey = norm_to_pixel_coord(y2, target->rect_px.top, target->rect_px.height(), "y2", error_out);
    if (!ey) return std::nullopt;

    std::string warning;
    if (!safety::check_point_target(snap, *sx, *sy, error_out, &warning, policy)) return std::nullopt;
    if (!safety::point_in_any_monitor(snap, *ex, *ey)) {
        error_out = "Drag end pixel (" + std::to_string(*ex) + "," + std::to_string(*ey) +
                    ") falls in a non-rectangular virtual desktop gap.";
        return std::nullopt;
    }

    POINT start_actual{};
    bool start_drifted = false;
    if (!move_cursor_checked(*sx, *sy, start_actual, start_drifted, error_out)) return std::nullopt;
    overlay::show_border_for_rect(target->rect_px);
    overlay::show_ripple(*sx, *sy, overlay::RippleKind::Drag);
    if (!safety::sleep_with_abort(35, error_out)) return std::nullopt;

    MouseButtonGuard guard(*up_flag);
    if (!guard.press(error_out)) return std::nullopt;

    const DWORD per_step_ms = static_cast<DWORD>(std::max(5, duration_ms / steps));
    for (int s = 1; s <= steps; ++s) {
        if (!safety::check_abort(error_out)) {
            guard.release(nullptr);
            return std::nullopt;
        }
        const double t = static_cast<double>(s) / static_cast<double>(steps);
        const int ix = *sx + static_cast<int>(std::lround(static_cast<double>(*ex - *sx) * t));
        const int iy = *sy + static_cast<int>(std::lround(static_cast<double>(*ey - *sy) * t));
        SetCursorPos(ix, iy);
        if (!safety::sleep_with_abort(per_step_ms, error_out)) {
            guard.release(nullptr);
            return std::nullopt;
        }
    }

    std::string rel_err;
    if (!guard.release(&rel_err)) {
        error_out = rel_err;
        return std::nullopt;
    }
    overlay::show_ripple(*ex, *ey, overlay::RippleKind::Drag);

    POINT end_actual{};
    const bool end_known = GetCursorPos(&end_actual) != FALSE;

    json out = {
        {"action", "drag"},
        {"button", ascii_lower(trim_ascii(button.empty() ? "left" : button))},
        {"monitor_id", target->id},
        {"from_pixel", {{"x", *sx}, {"y", *sy}}},
        {"to_pixel", {{"x", *ex}, {"y", *ey}}},
        {"end_actual_pixel", {{"x", static_cast<int>(end_actual.x)}, {"y", static_cast<int>(end_actual.y)}}},
        {"steps", steps},
    };
    if (!warning.empty()) {
        out["warning"] = warning;
    }
    if (start_drifted || !end_known || std::abs(end_actual.x - *ex) > 2 || std::abs(end_actual.y - *ey) > 2) {
        out["hint"] = kDriftHint;
    }
    return out;
}

inline std::optional<json> scroll_at_norm(
    const MonitorSnapshot& snap,
    std::string_view monitor_id,
    int x,
    int y,
    int clicks,
    bool horizontal,
    std::string& error_out,
    const safety::WindowPolicy* policy = nullptr
) {
    if (!safety::check_abort(error_out)) return std::nullopt;
    if (clicks == 0 || clicks < -20 || clicks > 20) {
        error_out = "clicks must be a non-zero integer in -20..20.";
        return std::nullopt;
    }
    const auto target = resolve_capture_target(snap, monitor_id, error_out);
    if (!target) return std::nullopt;
    const auto px = norm_to_pixel_coord(x, target->rect_px.left, target->rect_px.width(), "x", error_out);
    if (!px) return std::nullopt;
    const auto py = norm_to_pixel_coord(y, target->rect_px.top, target->rect_px.height(), "y", error_out);
    if (!py) return std::nullopt;

    std::string warning;
    if (!safety::check_point_target(snap, *px, *py, error_out, &warning, policy)) return std::nullopt;

    POINT actual{};
    bool drifted = false;
    if (!move_cursor_checked(*px, *py, actual, drifted, error_out)) return std::nullopt;
    overlay::show_border_for_rect(target->rect_px);
    overlay::show_ripple(*px, *py, overlay::RippleKind::MiddleOrScroll);
    if (!safety::sleep_with_abort(30, error_out)) return std::nullopt;

    INPUT inp{};
    inp.type = INPUT_MOUSE;
    inp.mi.dwFlags = horizontal ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL;
    inp.mi.mouseData = static_cast<DWORD>(static_cast<LONG>(clicks * WHEEL_DELTA));
    if (SendInput(1, &inp, static_cast<int>(sizeof(INPUT))) != 1) {
        error_out = "SendInput wheel failed (Win32 error=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }

    json out = {
        {"action", horizontal ? "scroll_horizontal" : "scroll_vertical"},
        {"clicks", clicks},
        {"monitor_id", target->id},
        {"norm", {{"x", x}, {"y", y}}},
        {"pixel", {{"x", static_cast<int>(actual.x)}, {"y", static_cast<int>(actual.y)}}},
    };
    if (!warning.empty()) {
        out["warning"] = warning;
    }
    return out;
}

inline std::optional<json> type_text_unicode(
    std::string_view text,
    const MonitorSnapshot& snap,
    std::string& error_out,
    const safety::WindowPolicy* policy = nullptr
) {
    if (!safety::check_abort(error_out)) return std::nullopt;
    if (text.find('\0') != std::string_view::npos) {
        error_out = "text must not contain null bytes.";
        return std::nullopt;
    }
    if (text.size() > 8000) {
        error_out = "text exceeds maximum byte length (8000); split into smaller chunks or use paste_text.";
        return std::nullopt;
    }
    const auto wide_opt = utf8_to_wide(text);
    if (!wide_opt) {
        error_out = "text is not valid UTF-8.";
        return std::nullopt;
    }
    const std::wstring& w = *wide_opt;
    if (w.size() > 2000) {
        error_out = "text exceeds 2000 UTF-16 code units; split into smaller chunks or use paste_text.";
        return std::nullopt;
    }

    HWND fg = nullptr;
    std::string warning;
    if (!safety::check_foreground_uipi(fg, error_out, &warning, policy)) return std::nullopt;
    overlay::show_border_for_hwnd(snap, fg);

    std::size_t typed_count = 0;
    for (std::size_t i = 0; i < w.size(); ++i) {
        if (typed_count % 8 == 0 && !safety::check_abort(error_out)) {
            return std::nullopt;
        }
        wchar_t ch = w[i];
        if (ch == L'\r') {
            if (i + 1 < w.size() && w[i + 1] == L'\n') {
                ++i;
            }
            ch = L'\n';
        }

        if (ch == L'\n' || ch == L'\t') {
            KeyChordGuard kg;
            const WORD vk = (ch == L'\n') ? VK_RETURN : VK_TAB;
            if (!kg.press_vk(vk, error_out, false)) return std::nullopt;
            Sleep(5);
            std::string rel_err;
            if (!kg.release_all(&rel_err)) {
                error_out = rel_err;
                return std::nullopt;
            }
        } else if (ch >= 0xD800 && ch <= 0xDBFF && (i + 1) < w.size() && w[i + 1] >= 0xDC00 && w[i + 1] <= 0xDFFF) {
            const wchar_t hi = ch;
            const wchar_t lo = w[++i];
            INPUT batch[4]{};
            batch[0].type = INPUT_KEYBOARD;
            batch[0].ki.wScan = hi;
            batch[0].ki.dwFlags = KEYEVENTF_UNICODE;
            batch[1].type = INPUT_KEYBOARD;
            batch[1].ki.wScan = lo;
            batch[1].ki.dwFlags = KEYEVENTF_UNICODE;
            batch[2].type = INPUT_KEYBOARD;
            batch[2].ki.wScan = hi;
            batch[2].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            batch[3].type = INPUT_KEYBOARD;
            batch[3].ki.wScan = lo;
            batch[3].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            if (SendInput(4, batch, static_cast<int>(sizeof(INPUT))) != 4) {
                error_out = "SendInput Unicode surrogate pair failed (Win32 error=" +
                            std::to_string(GetLastError()) + ").";
                return std::nullopt;
            }
        } else {
            INPUT batch[2]{};
            batch[0].type = INPUT_KEYBOARD;
            batch[0].ki.wScan = ch;
            batch[0].ki.dwFlags = KEYEVENTF_UNICODE;
            batch[1].type = INPUT_KEYBOARD;
            batch[1].ki.wScan = ch;
            batch[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            if (SendInput(2, batch, static_cast<int>(sizeof(INPUT))) != 2) {
                error_out = "SendInput Unicode char failed (Win32 error=" +
                            std::to_string(GetLastError()) + ").";
                return std::nullopt;
            }
        }
        ++typed_count;
        Sleep(2);
    }

    const auto fg_info = query_window_info(fg, snap, false);
    json out = {
        {"typed_units", typed_count},
        {"method", "KEYEVENTF_UNICODE"},
        {"foreground_hwnd", static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(fg))},
        {"foreground_title", fg_info.has_value() ? (*fg_info)["title"] : json(nullptr)},
    };
    if (!warning.empty()) {
        out["warning"] = warning;
    }
    return out;
}

inline std::optional<json> press_key_chord(
    const std::vector<std::string>& key_names,
    const MonitorSnapshot& snap,
    std::string& error_out,
    bool use_scancode = false,
    const safety::WindowPolicy* policy = nullptr
) {
    if (!safety::check_abort(error_out)) return std::nullopt;
    if (key_names.empty() || key_names.size() > 5) {
        error_out = "keys must contain 1..5 key names.";
        return std::nullopt;
    }

    std::vector<WORD> vks;
    vks.reserve(key_names.size());
    for (const auto& name : key_names) {
        const auto vk = resolve_key_vk(name);
        if (!vk) {
            error_out = "Unsupported key name: '" + name + "'.";
            return std::nullopt;
        }
        if (std::find(vks.begin(), vks.end(), *vk) != vks.end()) {
            error_out = "Duplicate key in chord: '" + name + "'.";
            return std::nullopt;
        }
        vks.push_back(*vk);
    }

    if (safety::is_forbidden_chord(vks, error_out)) {
        return std::nullopt;
    }

    HWND fg = nullptr;
    std::string warning;
    if (!safety::check_foreground_uipi(fg, error_out, &warning, policy)) return std::nullopt;
	overlay::show_border_for_hwnd(snap, fg);

    KeyChordGuard guard;
    for (WORD vk : vks) {
        if (!guard.press_vk(vk, error_out, use_scancode)) return std::nullopt;
        Sleep(15);
    }
    Sleep(30);
    std::string rel_err;
    if (!guard.release_all(&rel_err)) {
        error_out = rel_err;
        return std::nullopt;
    }

    const auto fg_info = query_window_info(fg, snap, false);
    json out = {
        {"pressed_keys", key_names},
        {"use_scancode", use_scancode},
        {"foreground_hwnd", static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(fg))},
        {"foreground_title", fg_info.has_value() ? (*fg_info)["title"] : json(nullptr)},
    };
    if (!warning.empty()) {
        out["warning"] = warning;
    }
    return out;
}

inline std::optional<json> paste_text_clipboard(
    std::string_view text,
    bool restore_clipboard,
    int paste_delay_ms,
    bool use_scancode,
    const MonitorSnapshot& snap,
    std::string& error_out,
    const safety::WindowPolicy* policy = nullptr
) {
    if (!safety::check_abort(error_out)) return std::nullopt;
    if (paste_delay_ms < 50 || paste_delay_ms > 1000) {
        error_out = "paste_delay_ms must be in 50..1000.";
        return std::nullopt;
    }
    if (text.find('\0') != std::string_view::npos) {
        error_out = "text must not contain null bytes.";
        return std::nullopt;
    }
    if (text.size() > 32000) {
        error_out = "text exceeds maximum byte length (32000) for paste_text.";
        return std::nullopt;
    }
    const auto wide_opt = utf8_to_wide(text);
    if (!wide_opt) {
        error_out = "text is not valid UTF-8.";
        return std::nullopt;
    }
    if (wide_opt->size() > 10000) {
        error_out = "text exceeds 10000 UTF-16 code units.";
        return std::nullopt;
    }

    HWND fg = nullptr;
    std::string warning;
    if (!safety::check_foreground_uipi(fg, error_out, &warning, policy)) return std::nullopt;
	overlay::show_border_for_hwnd(snap, fg);

    const std::wstring normalized = normalize_crlf_wide(*wide_opt);
    std::optional<std::wstring> prev_text;

    {
        ClipboardGuard cb;
        if (!cb.open(error_out)) return std::nullopt;

        // Only snapshot CF_UNICODETEXT to avoid Office/Excel delayed-rendering hangs.
        if (restore_clipboard && IsClipboardFormatAvailable(CF_UNICODETEXT)) {
            HANDLE h_prev = GetClipboardData(CF_UNICODETEXT);
            if (h_prev != nullptr) {
                const SIZE_T bytes = GlobalSize(h_prev);
                const auto* ptr = static_cast<const wchar_t*>(GlobalLock(h_prev));
                if (ptr != nullptr) {
                    const std::size_t max_chars = bytes / sizeof(wchar_t);
                    std::size_t len = 0;
                    while (len < max_chars && ptr[len] != L'\0') {
                        ++len;
                    }
                    if (len <= 200000) {
                        prev_text.emplace(ptr, len);
                    }
                    GlobalUnlock(h_prev);
                }
            }
        }

        if (!write_clipboard_unicode_text(normalized, error_out)) {
            return std::nullopt;
        }
        cb.close();
    }

    auto restore_fn = [&]() -> bool {
        if (!restore_clipboard || !prev_text.has_value()) {
            return false;
        }
        ClipboardGuard cb;
        std::string ignore_err;
        if (!cb.open(ignore_err)) {
            return false;
        }
        const bool ok = write_clipboard_unicode_text(*prev_text, ignore_err);
        cb.close();
        return ok;
    };

    const auto paste_res = press_key_chord({"ctrl", "v"}, snap, error_out, use_scancode, policy);
    if (!paste_res) {
        restore_fn();
        return std::nullopt;
    }

    const bool slept = safety::sleep_with_abort(static_cast<DWORD>(paste_delay_ms), error_out);
    const bool restored = restore_fn();
    if (!slept) {
        return std::nullopt;
    }

    const auto fg_info = query_window_info(fg, snap, false);
    json out = {
        {"pasted_units", wide_opt->size()},
        {"method", "clipboard_ctrl_v"},
        {"use_scancode", use_scancode},
        {"previous_text_restored", restored},
        {"foreground_hwnd", static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(fg))},
        {"foreground_title", fg_info.has_value() ? (*fg_info)["title"] : json(nullptr)},
    };
    if (!warning.empty()) {
        out["warning"] = warning;
    }
    return out;
}

inline std::optional<json> wait_seconds(double seconds, std::string& error_out) {
    if (!std::isfinite(seconds) || seconds < 0.0 || seconds > 15.0) {
        error_out = "seconds must be a finite number in 0..15.";
        return std::nullopt;
    }
    const DWORD ms = static_cast<DWORD>(std::lround(seconds * 1000.0));
    if (!safety::sleep_with_abort(ms, error_out)) {
        return std::nullopt;
    }
    return json{{"waited_seconds", seconds}};
}

}  // namespace win_cua