#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "utf_util.hpp"
#include "win_dpi_monitor.hpp"
#include "win_window.hpp"
#include "win_overlay.hpp"

namespace win_cua::safety {

struct WindowPolicy {
    std::vector<std::string> allowed_windows;
    std::vector<std::string> blocked_windows;

    bool empty() const {
        return allowed_windows.empty() && blocked_windows.empty();
    }
};

inline bool contains_icase_utf8(std::string_view haystack, std::string_view needle) {
    const std::string trimmed = trim_ascii(needle);
    if (trimmed.empty() || haystack.empty()) {
        return false;
    }
    auto hw = utf8_to_wide(haystack);
    auto nw = utf8_to_wide(trimmed);
    if (!hw || !nw || nw->empty()) {
        return false;
    }
    CharLowerBuffW(hw->data(), static_cast<DWORD>(hw->size()));
    CharLowerBuffW(nw->data(), static_cast<DWORD>(nw->size()));
    return hw->find(*nw) != std::wstring::npos;
}

inline std::string get_hwnd_title_utf8(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return {};
    }
    const int raw_len = GetWindowTextLengthW(hwnd);
    if (raw_len <= 0) {
        return {};
    }
    const int cap_len = raw_len > 512 ? 512 : raw_len;
    std::vector<wchar_t> buf(static_cast<std::size_t>(cap_len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, buf.data(), cap_len + 1);
    if (copied <= 0) {
        return {};
    }
    return trim_ascii(wide_to_utf8({buf.data(), static_cast<std::size_t>(copied)}));
}

inline std::string get_hwnd_process_name_utf8(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return {};
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return get_pid_process_name_utf8(pid);
}

inline bool pattern_matches_window(
    std::string_view pattern,
    std::string_view title,
    std::string_view process_name
) {
    const std::string trimmed = trim_ascii(pattern);
    if (trimmed.empty()) {
        return false;
    }
    const std::string lower = ascii_lower(trimmed);
    if (lower.rfind("exe:", 0) == 0) {
        const std::string target = ascii_lower(trim_ascii(trimmed.substr(4)));
        if (target.empty() || process_name.empty()) {
            return false;
        }
        const std::string actual = ascii_lower(process_name);
        if (target.size() >= 4 && target.compare(target.size() - 4, 4, ".exe") == 0) {
            return actual == target;
        }
        return actual.find(target) != std::string::npos;
    }
    return contains_icase_utf8(title, trimmed);
}

inline bool check_window_policy(
    const WindowPolicy* policy,
    std::string_view title,
    std::string_view process_name,
    std::string& error_out
) {
    if (policy == nullptr || policy->empty()) {
        return true;
    }

    const std::string desc = "'" + std::string(title) + "' (exe=" +
                             (process_name.empty() ? "unknown" : std::string(process_name)) + ")";

    for (const auto& pat : policy->blocked_windows) {
        if (!trim_ascii(pat).empty() && pattern_matches_window(pat, title, process_name)) {
            error_out = "Window policy blocked: target window " + desc +
                        " matches blocked pattern '" + pat + "'.";
            return false;
        }
    }

    bool has_valid_allow = false;
    bool matched_allow = false;
    for (const auto& pat : policy->allowed_windows) {
        if (trim_ascii(pat).empty()) {
            continue;
        }
        has_valid_allow = true;
        if (pattern_matches_window(pat, title, process_name)) {
            matched_allow = true;
            break;
        }
    }
    if (has_valid_allow && !matched_allow) {
        error_out = "Window policy blocked: target window " + desc +
                    " is not in allowed_windows.";
        return false;
    }
    return true;
}

inline bool check_hwnd_policy(
    const WindowPolicy* policy,
    HWND hwnd,
    std::string& error_out
) {
    if (policy == nullptr || policy->empty()) {
        return true;
    }
    return check_window_policy(policy, get_hwnd_title_utf8(hwnd), get_hwnd_process_name_utf8(hwnd), error_out);
}

inline bool is_f12_held() {
    return (GetAsyncKeyState(VK_F12) & 0x8000) != 0;
}

inline bool check_abort(std::string& error_out) {
    if (is_f12_held()) {
        error_out = "Aborted: F12 kill-switch key is currently held down.";
        return false;
    }
    return true;
}

inline bool sleep_with_abort(DWORD total_ms, std::string& error_out) {
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(total_ms);
    for (;;) {
        if (!check_abort(error_out)) {
            return false;
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return true;
        }
        const DWORD chunk = static_cast<DWORD>(std::min<ULONGLONG>(50ULL, deadline - now));
        Sleep(chunk);
    }
}

inline bool point_in_any_monitor(const MonitorSnapshot& snap, int px, int py) {
    for (const auto& m : snap.monitors) {
        if (m.rect_px.contains(px, py)) {
            return true;
        }
    }
    return false;
}

inline bool check_window_uipi(HWND hwnd, std::string& error_out, std::string* warning_out = nullptr) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return true;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    const auto self_elev = is_self_elevated();
    const auto target_elev = is_pid_elevated(pid);

    if (self_elev.has_value() && !(*self_elev)) {
        if (target_elev.has_value() && *target_elev) {
            error_out = "UIPI blocked: target window (pid=" + std::to_string(pid) +
                        ") is elevated (Administrator) while this server is non-elevated. hint: Stop and notify the user. Do not retry elevated input.";
            return false;
        }
        if (!target_elev.has_value() && warning_out != nullptr) {
            *warning_out = "Target process (pid=" + std::to_string(pid) +
                           ") elevation state is unknown (protected/system); OS UIPI may block input.";
        }
    }
    return true;
}

inline bool check_foreground_uipi(
    HWND& fg_out,
    std::string& error_out,
    std::string* warning_out = nullptr,
    const WindowPolicy* policy = nullptr
) {
    fg_out = GetForegroundWindow();
    if (fg_out == nullptr) {
        error_out = "No active foreground window available for keyboard input.";
        return false;
    }
    if (!check_hwnd_policy(policy, fg_out, error_out)) {
        return false;
    }
    return check_window_uipi(fg_out, error_out, warning_out);
}

inline bool check_point_target(
    const MonitorSnapshot& snap,
    int px,
    int py,
    std::string& error_out,
    std::string* warning_out = nullptr,
    const WindowPolicy* policy = nullptr
) {
    if (!point_in_any_monitor(snap, px, py)) {
        error_out = "Mapped pixel (" + std::to_string(px) + "," + std::to_string(py) +
                    ") falls outside all active monitors (non-rectangular virtual desktop gap).";
        return false;
    }

    HWND hwnd = WindowFromPoint(POINT{px, py});
    if (hwnd != nullptr && overlay::is_overlay_hwnd(hwnd)) {
        overlay::hide_all_sync(80);
        hwnd = WindowFromPoint(POINT{px, py});
    }
    if (hwnd == nullptr) {
        if (policy != nullptr && !policy->empty()) {
            if (!check_window_policy(policy, "", "", error_out)) {
                return false;
            }
        }
        if (warning_out != nullptr) {
            *warning_out = "WindowFromPoint returned null at target pixel; input may not reach a control.";
        }
        return true;
    }
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (root == nullptr) {
        root = hwnd;
    }
    if (!check_hwnd_policy(policy, root, error_out)) {
        return false;
    }
    return check_window_uipi(root, error_out, warning_out);
}

inline bool is_forbidden_chord(const std::vector<WORD>& vks, std::string& reason_out) {
    bool has_ctrl = false;
    bool has_alt = false;
    bool has_win = false;
    bool has_del = false;
    bool has_l = false;

    for (WORD vk : vks) {
        if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) has_ctrl = true;
        else if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) has_alt = true;
        else if (vk == VK_LWIN || vk == VK_RWIN) has_win = true;
        else if (vk == VK_DELETE) has_del = true;
        else if (vk == 'L') has_l = true;
    }

    if (has_ctrl && has_alt && has_del) {
        reason_out = "Blocked forbidden chord: Ctrl+Alt+Del (secure attention sequence).";
        return true;
    }
    if (has_win && has_l) {
        reason_out = "Blocked forbidden chord: Win+L (locks interactive desktop session).";
        return true;
    }
    return false;
}

}  // namespace win_cua::safety