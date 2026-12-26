#pragma once

#include <windows.h>
#include <dwmapi.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

#include "utf_util.hpp"
#include "win_dpi_monitor.hpp"

namespace win_cua {

using json = nlohmann::json;

struct HandleGuard {
    HANDLE h = nullptr;
    explicit HandleGuard(HANDLE handle) : h(handle) {}
    ~HandleGuard() {
        if (h != nullptr && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;
};

struct AttachThreadGuard {
    DWORD from_tid = 0;
    DWORD to_tid = 0;
    bool attached = false;

    AttachThreadGuard(DWORD from, DWORD to) : from_tid(from), to_tid(to) {
        if (from_tid != 0 && to_tid != 0 && from_tid != to_tid) {
            attached = (AttachThreadInput(from_tid, to_tid, TRUE) != 0);
        }
    }
    ~AttachThreadGuard() {
        if (attached) {
            AttachThreadInput(from_tid, to_tid, FALSE);
        }
    }
    AttachThreadGuard(const AttachThreadGuard&) = delete;
    AttachThreadGuard& operator=(const AttachThreadGuard&) = delete;
};

inline std::optional<bool> is_process_elevated(HANDLE h_proc) {
    if (h_proc == nullptr) {
        return std::nullopt;
    }
    HANDLE raw_token = nullptr;
    if (!OpenProcessToken(h_proc, TOKEN_QUERY, &raw_token)) {
        return std::nullopt;
    }
    HandleGuard token(raw_token);

    TOKEN_ELEVATION elev{};
    DWORD ret_len = 0;
    if (!GetTokenInformation(token.h, TokenElevation, &elev, sizeof(elev), &ret_len)) {
        return std::nullopt;
    }
    return elev.TokenIsElevated != 0;
}

inline std::optional<bool> is_self_elevated() {
    return is_process_elevated(GetCurrentProcess());
}

inline std::optional<bool> is_pid_elevated(DWORD pid) {
    HANDLE raw_proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (raw_proc == nullptr) {
        return std::nullopt;
    }
    HandleGuard proc(raw_proc);
    return is_process_elevated(proc.h);
}

inline std::string get_pid_process_name_utf8(DWORD pid) {
    if (pid == 0) {
        return {};
    }
    HANDLE raw_proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (raw_proc == nullptr) {
        return {};
    }
    HandleGuard proc(raw_proc);

    std::vector<wchar_t> buf(1024, L'\0');
    DWORD size = static_cast<DWORD>(buf.size());
    if (!QueryFullProcessImageNameW(proc.h, 0, buf.data(), &size) || size == 0) {
        return {};
    }
    std::wstring_view full(buf.data(), size);
    const std::size_t slash = full.find_last_of(L"\\/");
    const std::wstring_view base = (slash == std::wstring_view::npos) ? full : full.substr(slash + 1);
    return wide_to_utf8(base);
}

inline bool is_window_cloaked(HWND hwnd) {
    DWORD cloaked = 0;
    const HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != 0;
}

inline std::string get_window_class_utf8(HWND hwnd) {
    wchar_t buf[256]{};
    const int len = GetClassNameW(hwnd, buf, 256);
    if (len <= 0) {
        return {};
    }
    return wide_to_utf8({buf, static_cast<std::size_t>(len)});
}

inline bool is_shell_window_class(std::string_view cls) {
    return cls == "Progman" ||
           cls == "WorkerW" ||
           cls == "Shell_TrayWnd" ||
           cls == "Shell_SecondaryTrayWnd";
}

inline bool is_delphi_wrapper_class(std::string_view cls) {
    return cls == "TApplication" || cls == "TPUtilWindow";
}

inline RectPx get_window_visible_rect(HWND hwnd, std::string& source_out) {
    RECT rc{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        source_out = "dwm";
        return {rc.left, rc.top, rc.right, rc.bottom};
    }
    if (GetWindowRect(hwnd, &rc)) {
        source_out = "win32";
        return {rc.left, rc.top, rc.right, rc.bottom};
    }
    source_out = "unavailable";
    return {};
}

inline HWND resolve_real_window_for_pid(DWORD pid, HWND preferred_hwnd) {
    if (pid == 0) {
        return preferred_hwnd;
    }
    struct FindCtx {
        DWORD pid = 0;
        HWND best = nullptr;
        std::int64_t best_score = -1;
    } ctx{pid, nullptr, -1};

    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<FindCtx*>(lp);
            if (!IsWindowVisible(h) || is_window_cloaked(h) || IsIconic(h)) {
                return TRUE;
            }
            DWORD p = 0;
            GetWindowThreadProcessId(h, &p);
            if (p != c->pid) {
                return TRUE;
            }
            const std::string cls = get_window_class_utf8(h);
            if (is_delphi_wrapper_class(cls) || is_shell_window_class(cls)) {
                return TRUE;
            }
            std::string src;
            const RectPx r = get_window_visible_rect(h, src);
            if (r.width() <= 0 || r.height() <= 0) {
                return TRUE;
            }
            const std::int64_t area =
                static_cast<std::int64_t>(r.width()) * static_cast<std::int64_t>(r.height());
            const bool unowned = (GetWindow(h, GW_OWNER) == nullptr);
            const std::int64_t score = area + (unowned ? 1000000000LL : 0LL);
            if (score > c->best_score) {
                c->best_score = score;
                c->best = h;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx)
    );

    return (ctx.best != nullptr) ? ctx.best : preferred_hwnd;
}

inline std::string find_monitor_id_for_hwnd(const MonitorSnapshot& snap, HWND hwnd) {
    const HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    for (const auto& m : snap.monitors) {
        if (m.hmonitor == hmon) {
            return m.id;
        }
    }
    return "unknown";
}

inline std::optional<json> query_window_info(HWND hwnd, const MonitorSnapshot& snap, bool skip_empty_non_minimized = true) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return std::nullopt;
    }

    const int raw_len = GetWindowTextLengthW(hwnd);
    if (raw_len <= 0) {
        return std::nullopt;
    }
    const int cap_len = raw_len > 512 ? 512 : raw_len;
    std::vector<wchar_t> buf(static_cast<std::size_t>(cap_len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, buf.data(), cap_len + 1);
    if (copied <= 0) {
        return std::nullopt;
    }
    const std::string title = truncate_utf8(trim_ascii(wide_to_utf8({buf.data(), static_cast<std::size_t>(copied)})), 240);
    if (title.empty()) {
        return std::nullopt;
    }

    const bool minimized = IsIconic(hwnd) != 0;
    std::string rect_source;
    const RectPx rect = get_window_visible_rect(hwnd, rect_source);
    if (skip_empty_non_minimized && !minimized && (rect.width() <= 0 || rect.height() <= 0)) {
        return std::nullopt;
    }

    const std::string class_name = get_window_class_utf8(hwnd);
    const bool is_shell = is_shell_window_class(class_name);
    const bool is_wrapper = is_delphi_wrapper_class(class_name);

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    const auto elev = is_pid_elevated(pid);
    const std::string proc_name = get_pid_process_name_utf8(pid);

    json out = {
        {"hwnd", static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hwnd))},
        {"title", title},
        {"process_name", proc_name.empty() ? json(nullptr) : json(proc_name)},
        {"class_name", class_name},
        {"is_shell", is_shell},
        {"is_wrapper", is_wrapper},
        {"pid", static_cast<std::uint32_t>(pid)},
        {"monitor_id", find_monitor_id_for_hwnd(snap, hwnd)},
        {"is_elevated", elev.has_value() ? json(*elev) : json(nullptr)},
        {"minimized", minimized},
        {"rect_px", rect.to_json()},
        {"rect_source", rect_source},
    };
    if (is_wrapper) {
        out["note"] = "Delphi wrapper window (e.g., minimized app); call focus_window to restore and use its returned resolved_hwnd.";
    }
    return out;
}

inline json list_visible_windows(
    const MonitorSnapshot& snap,
    std::string_view monitor_filter,
    std::string_view title_contains,
    bool include_minimized,
    bool include_shell = false,
    std::size_t max_count = 60
) {
    struct EnumCtx {
        const MonitorSnapshot* snap;
        std::string monitor_key;
        std::wstring title_filter_lower;
        bool include_minimized;
        bool include_shell;
        std::vector<json> raw_windows;
        std::unordered_set<std::uint32_t> pids_with_real_window;
    };

    EnumCtx ctx{};
    ctx.snap = &snap;
    ctx.monitor_key = monitor_filter.empty() ? "" : normalize_monitor_key(monitor_filter);
    ctx.include_minimized = include_minimized;
    ctx.include_shell = include_shell;

    if (!title_contains.empty()) {
        if (auto wide = utf8_to_wide(title_contains)) {
            ctx.title_filter_lower = *wide;
            if (!ctx.title_filter_lower.empty()) {
                CharLowerBuffW(ctx.title_filter_lower.data(), static_cast<DWORD>(ctx.title_filter_lower.size()));
            }
        }
    }

    if (ctx.monitor_key == "PRIMARY") {
        for (const auto& m : snap.monitors) {
            if (m.is_primary) {
                ctx.monitor_key = normalize_monitor_key(m.id);
                break;
            }
        }
    }

    EnumWindows(
        [](HWND hwnd, LPARAM lparam) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lparam);
            if (c->raw_windows.size() >= 256) {
                return FALSE;
            }
            if (!IsWindowVisible(hwnd) || is_window_cloaked(hwnd)) {
                return TRUE;
            }
            const bool minimized = IsIconic(hwnd) != 0;
            if (!c->include_minimized && minimized) {
                return TRUE;
            }
            auto info = query_window_info(hwnd, *c->snap, true);
            if (!info.has_value()) {
                return TRUE;
            }
            const bool is_shell = info->value("is_shell", false);
            const bool is_wrapper = info->value("is_wrapper", false);
            if (!c->include_shell && is_shell) {
                return TRUE;
            }

            if (!is_wrapper && !is_shell && !minimized) {
                const auto& r = (*info)["rect_px"];
                if (r.value("width", 0) > 0 && r.value("height", 0) > 0) {
                    c->pids_with_real_window.insert(info->value("pid", 0u));
                }
            }

            if (!c->monitor_key.empty() && c->monitor_key != "VIRTUAL") {
                if (normalize_monitor_key((*info)["monitor_id"].get<std::string>()) != c->monitor_key) {
                    return TRUE;
                }
            }
            if (!c->title_filter_lower.empty()) {
                auto title_w = utf8_to_wide((*info)["title"].get<std::string>());
                if (!title_w) {
                    return TRUE;
                }
                if (!title_w->empty()) {
                    CharLowerBuffW(title_w->data(), static_cast<DWORD>(title_w->size()));
                }
                if (title_w->find(c->title_filter_lower) == std::wstring::npos) {
                    return TRUE;
                }
            }
            c->raw_windows.push_back(std::move(*info));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx)
    );

    json windows = json::array();
    std::size_t total_matched = 0;
    for (auto& w : ctx.raw_windows) {
        if (!include_shell && w.value("is_wrapper", false) &&
            ctx.pids_with_real_window.contains(w.value("pid", 0u))) {
            continue;
        }
        ++total_matched;
        if (windows.size() < max_count) {
            windows.push_back(std::move(w));
        }
    }

    const HWND fg = GetForegroundWindow();
    const auto self_elev = is_self_elevated();
    return {
        {"dpi_awareness", snap.dpi_awareness},
        {"self_elevated", self_elev.has_value() ? json(*self_elev) : json(nullptr)},
        {"foreground_hwnd", static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(fg))},
        {"include_shell", include_shell},
        {"total_matched", total_matched},
        {"returned_count", windows.size()},
        {"truncated", total_matched > windows.size()},
        {"windows", windows},
    };
}

inline std::optional<json> focus_window_by_hwnd(
    std::uint64_t raw_hwnd,
    const MonitorSnapshot& snap,
    std::string& error_out
) {
    if (raw_hwnd == 0) {
        error_out = "Invalid hwnd=0.";
        return std::nullopt;
    }
    HWND target = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(raw_hwnd));
    if (!IsWindow(target)) {
        error_out = "Window hwnd=" + std::to_string(raw_hwnd) + " does not exist.";
        return std::nullopt;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(target, &pid);
    const auto self_elev = is_self_elevated();
    const auto target_elev = is_pid_elevated(pid);
    if (self_elev.has_value() && !(*self_elev) && target_elev.has_value() && *target_elev) {
        error_out = "UIPI blocked: target window is elevated (Administrator) while this server is non-elevated. hint: Stop and notify the user. Do not retry elevated input.";
        return std::nullopt;
    }

    const bool started_as_wrapper = is_delphi_wrapper_class(get_window_class_utf8(target));
    if (started_as_wrapper) {
        HWND real_now = resolve_real_window_for_pid(pid, target);
        if (real_now != nullptr && real_now != target) {
            target = real_now;
        }
    }

    if (IsIconic(target)) {
        ShowWindow(target, SW_RESTORE);
        Sleep(80);
    }

    SetForegroundWindow(target);
    Sleep(50);

    if (GetForegroundWindow() != target) {
        const HWND fg = GetForegroundWindow();
        const DWORD cur_tid = GetCurrentThreadId();
        const DWORD fg_tid = (fg != nullptr) ? GetWindowThreadProcessId(fg, nullptr) : 0;
        if (fg_tid != 0 && fg_tid != cur_tid) {
            AttachThreadGuard guard(cur_tid, fg_tid);
            if (guard.attached) {
                BringWindowToTop(target);
                SetForegroundWindow(target);
            }
        }
        Sleep(60);
    }

    // If restoring a Delphi TApplication popped up its real TMainForm of the same PID, resolve to it.
    HWND actual_fg = GetForegroundWindow();
    if (started_as_wrapper || is_delphi_wrapper_class(get_window_class_utf8(target))) {
        DWORD fg_pid = 0;
        if (actual_fg != nullptr) {
            GetWindowThreadProcessId(actual_fg, &fg_pid);
        }
        if (actual_fg != nullptr && fg_pid == pid && !is_delphi_wrapper_class(get_window_class_utf8(actual_fg))) {
            target = actual_fg;
        } else {
            HWND real_after = resolve_real_window_for_pid(pid, target);
            if (real_after != nullptr && real_after != target) {
                target = real_after;
                SetForegroundWindow(target);
                Sleep(50);
                actual_fg = GetForegroundWindow();
            }
        }
    }

    const std::uint64_t resolved_hwnd = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target));
    const bool focused = (actual_fg == target);
    const auto info = query_window_info(target, snap, false);

    json out = {
        {"focused", focused},
        {"requested_hwnd", raw_hwnd},
        {"resolved_hwnd", resolved_hwnd},
        {"actual_foreground_hwnd", static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(actual_fg))},
        {"target", info.has_value() ? *info : json(nullptr)},
        {"note", focused ? "OK" : "Windows blocked foreground activation or target window rejected focus."},
    };
    if (!focused) out["hint"] = "Check elevation and activate the taskbar entry or title bar before retrying.";
    if (resolved_hwnd != raw_hwnd) {
        out["redirected_from_hwnd"] = raw_hwnd;
    }
    return out;
}

}  // namespace win_cua