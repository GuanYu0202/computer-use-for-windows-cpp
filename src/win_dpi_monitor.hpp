#pragma once

#include <windows.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "utf_util.hpp"

namespace win_cua {

using json = nlohmann::json;

struct RectPx {
    int left = 0;
    int top = 0;
    int right = 0;   // exclusive
    int bottom = 0;  // exclusive

    int width() const { return right - left; }
    int height() const { return bottom - top; }

    bool contains(int x, int y) const {
        return x >= left && x < right && y >= top && y < bottom;
    }

    json to_json() const {
        return {
            {"left", left},
            {"top", top},
            {"right", right},
            {"bottom", bottom},
            {"width", width()},
            {"height", height()},
        };
    }
};

struct MonitorInfo {
    std::string id;
    std::string device_name;
    bool is_primary = false;
    RectPx rect_px{};
    RectPx work_area_px{};
    std::uint32_t dpi_x = 96;
    std::uint32_t dpi_y = 96;
    int scale_percent = 100;
    std::string dpi_source;
    HMONITOR hmonitor = nullptr;

    json to_json() const {
        return {
            {"id", id},
            {"device_name", device_name},
            {"is_primary", is_primary},
            {"rect_px", rect_px.to_json()},
            {"work_area_px", work_area_px.to_json()},
            {"dpi_x", dpi_x},
            {"dpi_y", dpi_y},
            {"scale_percent", scale_percent},
            {"dpi_source", dpi_source},
        };
    }
};

struct MonitorSnapshot {
    std::string dpi_awareness;
    RectPx virtual_desktop_px{};
    std::vector<MonitorInfo> monitors;
    bool non_rectangular_gaps = false;

    json to_json() const {
        json arr = json::array();
        for (const auto& m : monitors) {
            arr.push_back(m.to_json());
        }
        return {
            {"dpi_awareness", dpi_awareness},
            {"virtual_desktop_px", virtual_desktop_px.to_json()},
            {"non_rectangular_gaps", non_rectangular_gaps},
            {"monitor_count", monitors.size()},
            {"monitors", arr},
        };
    }
};

struct CaptureTarget {
    std::string id;
    RectPx rect_px{};
    bool is_virtual = false;
    bool non_rectangular_gaps = false;
};

inline std::string ensure_dpi_awareness() {
    const DPI_AWARENESS_CONTEXT current = GetThreadDpiAwarenessContext();
    if (AreDpiAwarenessContextsEqual(current, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        return "per_monitor_v2 (manifest)";
    }

    if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        return "per_monitor_v2 (runtime)";
    }

    const HRESULT hr = SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
    if (hr == S_OK) {
        return "per_monitor_v1 (runtime)";
    }
    if (hr == E_ACCESSDENIED) {
        return "already_set_by_host_or_manifest";
    }
    return "fallback_unknown";
}

inline std::string normalize_monitor_key(std::string_view raw) {
    std::string s = ascii_upper(trim_ascii(raw));
    if (s.rfind("\\\\.\\", 0) == 0 || s.rfind("//./", 0) == 0) {
        s = s.substr(4);
    }
    return s;
}

inline std::string make_short_device_id(std::string_view device_name) {
    std::string key = normalize_monitor_key(device_name);
    if (key.empty()) {
        return "MONITOR";
    }
    std::string sanitized;
    sanitized.reserve(key.size());
    for (char c : key) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '_' || c == '-') {
            sanitized.push_back(c);
        } else {
            sanitized.push_back('_');
        }
    }
    return sanitized.empty() ? "MONITOR" : sanitized;
}

inline MonitorSnapshot query_monitors(const std::string& dpi_awareness, std::string& error_out) {
    MonitorSnapshot snap;
    snap.dpi_awareness = dpi_awareness;

    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR hmon, HDC, LPRECT, LPARAM lparam) -> BOOL {
            auto* list = reinterpret_cast<std::vector<MonitorInfo>*>(lparam);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(hmon, &mi)) {
                return TRUE;
            }

            MonitorInfo info;
            info.hmonitor = hmon;
            info.device_name = wide_to_utf8(mi.szDevice);
            info.id = make_short_device_id(info.device_name);
            info.is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            info.rect_px = {mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
            info.work_area_px = {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};

            UINT dx = 96;
            UINT dy = 96;
            if (GetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dx, &dy) == S_OK && dx > 0 && dy > 0) {
                info.dpi_x = dx;
                info.dpi_y = dy;
                info.dpi_source = "shcore";
            } else {
                info.dpi_x = 96;
                info.dpi_y = 96;
                info.dpi_source = "fallback_96";
            }
            info.scale_percent = static_cast<int>(std::lround(static_cast<double>(info.dpi_x) * 100.0 / 96.0));
            list->push_back(std::move(info));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&snap.monitors)
    );

    if (snap.monitors.empty()) {
        error_out = "No active display monitors returned by EnumDisplayMonitors.";
        return snap;
    }

    // Deterministic order: primary first, then left-to-right, top-to-bottom.
    std::sort(snap.monitors.begin(), snap.monitors.end(), [](const MonitorInfo& a, const MonitorInfo& b) {
        if (a.is_primary != b.is_primary) {
            return a.is_primary > b.is_primary;
        }
        if (a.rect_px.left != b.rect_px.left) {
            return a.rect_px.left < b.rect_px.left;
        }
        if (a.rect_px.top != b.rect_px.top) {
            return a.rect_px.top < b.rect_px.top;
        }
        return a.device_name < b.device_name;
    });

    // Guarantee unique IDs even if virtual display drivers report duplicate device names.
    std::unordered_map<std::string, int> seen;
    for (auto& m : snap.monitors) {
        const int count = ++seen[m.id];
        if (count > 1) {
            m.id = m.id + "_" + std::to_string(count);
        }
    }

    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw > 0 && vh > 0) {
        snap.virtual_desktop_px = {vx, vy, vx + vw, vy + vh};
    } else {
        int min_l = snap.monitors[0].rect_px.left;
        int min_t = snap.monitors[0].rect_px.top;
        int max_r = snap.monitors[0].rect_px.right;
        int max_b = snap.monitors[0].rect_px.bottom;
        for (const auto& m : snap.monitors) {
            min_l = std::min(min_l, m.rect_px.left);
            min_t = std::min(min_t, m.rect_px.top);
            max_r = std::max(max_r, m.rect_px.right);
            max_b = std::max(max_b, m.rect_px.bottom);
        }
        snap.virtual_desktop_px = {min_l, min_t, max_r, max_b};
    }

    std::uint64_t monitor_area_sum = 0;
    for (const auto& m : snap.monitors) {
        if (m.rect_px.width() > 0 && m.rect_px.height() > 0) {
            monitor_area_sum += static_cast<std::uint64_t>(m.rect_px.width()) *
                                static_cast<std::uint64_t>(m.rect_px.height());
        }
    }
    const std::uint64_t virtual_area =
        static_cast<std::uint64_t>(std::max(0, snap.virtual_desktop_px.width())) *
        static_cast<std::uint64_t>(std::max(0, snap.virtual_desktop_px.height()));
    snap.non_rectangular_gaps = (monitor_area_sum < virtual_area);

    return snap;
}

inline std::optional<CaptureTarget> resolve_capture_target(
    const MonitorSnapshot& snap,
    std::string_view monitor_id,
    std::string& error_out
) {
    const std::string key = normalize_monitor_key(monitor_id.empty() ? "primary" : monitor_id);

    if (key == "VIRTUAL") {
        return CaptureTarget{
            "virtual",
            snap.virtual_desktop_px,
            true,
            snap.non_rectangular_gaps,
        };
    }

    if (key == "PRIMARY") {
        for (const auto& m : snap.monitors) {
            if (m.is_primary) {
                return CaptureTarget{m.id, m.rect_px, false, false};
            }
        }
        return CaptureTarget{snap.monitors[0].id, snap.monitors[0].rect_px, false, false};
    }

    for (const auto& m : snap.monitors) {
        if (normalize_monitor_key(m.id) == key || normalize_monitor_key(m.device_name) == key) {
            return CaptureTarget{m.id, m.rect_px, false, false};
        }
    }

    std::string available = "primary, virtual";
    for (const auto& m : snap.monitors) {
        available += ", " + m.id;
    }
    error_out = "Unknown monitor_id '" + std::string(monitor_id) + "'. Available: " + available + ".";
    return std::nullopt;
}

inline std::optional<int> norm_to_pixel_coord(int norm, int origin, int extent, std::string_view name, std::string& error_out) {
    if (norm < 0 || norm > 1000) {
        error_out = std::string(name) + "=" + std::to_string(norm) +
                    " out of range. Use normalized coordinates 0..1000 (not raw pixels).";
        return std::nullopt;
    }
    if (extent <= 0) {
        error_out = "Target extent must be positive.";
        return std::nullopt;
    }
    if (extent == 1) {
        return origin;
    }
    const double offset = (static_cast<double>(norm) / 1000.0) * static_cast<double>(extent - 1);
    return origin + static_cast<int>(std::lround(offset));
}

inline int pixel_to_norm(int px, int origin, int extent) {
    if (extent <= 1) {
        return 0;
    }
    const double norm = static_cast<double>(px - origin) * 1000.0 / static_cast<double>(extent - 1);
    return static_cast<int>(std::lround(norm));
}

inline std::optional<RectPx> region_norm_to_px(
    const RectPx& target,
    int x1,
    int y1,
    int x2,
    int y2,
    std::string& error_out
) {
    const auto px1 = norm_to_pixel_coord(x1, target.left, target.width(), "x1", error_out);
    if (!px1) return std::nullopt;
    const auto py1 = norm_to_pixel_coord(y1, target.top, target.height(), "y1", error_out);
    if (!py1) return std::nullopt;
    const auto px2 = norm_to_pixel_coord(x2, target.left, target.width(), "x2", error_out);
    if (!px2) return std::nullopt;
    const auto py2 = norm_to_pixel_coord(y2, target.top, target.height(), "y2", error_out);
    if (!py2) return std::nullopt;

    if (x1 >= x2 || y1 >= y2) {
        error_out = "Invalid normalized region (" + std::to_string(x1) + "," + std::to_string(y1) + ")-(" +
                    std::to_string(x2) + "," + std::to_string(y2) + "); require x1 < x2 and y1 < y2.";
        return std::nullopt;
    }
    if (*px2 < *px1 || *py2 < *py1) {
        error_out = "Mapped pixel region is empty.";
        return std::nullopt;
    }
    return RectPx{*px1, *py1, *px2 + 1, *py2 + 1};
}

}  // namespace win_cua