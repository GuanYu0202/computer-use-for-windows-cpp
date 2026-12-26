#include <windows.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "base64.hpp"
#include "safety.hpp"
#include "utf_util.hpp"
#include "win_batch.hpp"
#include "win_capture.hpp"
#include "win_dpi_monitor.hpp"
#include "win_input.hpp"
#include "win_uia.hpp"
#include "win_window.hpp"
#include "win_overlay.hpp"
#include "win_hooks.hpp"

using json = nlohmann::json;

namespace {

constexpr const char* kServerName = "computer-use-for-windows-cpp";
constexpr const char* kServerVersion = "1.0.2";
constexpr const char* kServerAuthor = "zero_and_zero";
constexpr const char* kLatestProtocolVersion = "2025-11-25";
constexpr std::size_t kMaxRequestLineBytes = 4u * 1024u * 1024u;

const std::vector<std::string_view> kSupportedProtocolVersions = {
    "2025-11-25",
    "2025-06-18",
    "2025-03-26",
    "2024-11-05",
};

std::string negotiate_protocol_version(const json& params) {
    if (params.contains("protocolVersion") && params["protocolVersion"].is_string()) {
        const std::string req = params["protocolVersion"].get<std::string>();
        for (const auto ver : kSupportedProtocolVersions) {
            if (req == ver) {
                return req;
            }
        }
    }
    return kLatestProtocolVersion;
}

class Logger {
public:
    Logger() {
        const std::wstring log_path = win_cua::get_env_wide(L"COMPUTER_USE_FOR_WINDOWS_CPP_LOG");
        if (!log_path.empty()) {
            std::filesystem::path p(log_path);
            if (p.is_absolute()) {
                file_.open(p, std::ios::app | std::ios::binary);
            }
        }
    }

    void info(std::string_view msg) {
        std::string line;
        line.reserve(64 + msg.size());
        line.append("[");
        line.append(win_cua::local_timestamp_log());
        line.append("] [pid=");
        line.append(std::to_string(GetCurrentProcessId()));
        line.append("] ");
        line.append(msg);
        line.push_back('\n');

        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fflush(stderr);

        if (file_.is_open()) {
            file_.write(line.data(), static_cast<std::streamsize>(line.size()));
            file_.flush();
        }
    }

private:
    std::ofstream file_;
};

class StdinLineReader {
public:
    bool read_line(std::string& out, std::size_t max_bytes, bool& too_long) {
        out.clear();
        too_long = false;
        bool saw_any = false;

        for (;;) {
            if (pos_ >= len_) {
                pos_ = 0;
                len_ = 0;
                const int n = _read(_fileno(stdin), buf_, static_cast<unsigned int>(sizeof(buf_)));
                if (n <= 0) {
                    break;
                }
                len_ = static_cast<std::size_t>(n);
            }

            const char c = buf_[pos_++];
            saw_any = true;
            if (c == '\n') {
                break;
            }
            if (!too_long) {
                if (out.size() >= max_bytes) {
                    too_long = true;
                    out.clear();
                } else {
                    out.push_back(c);
                }
            }
        }

        if (!saw_any && len_ == 0) {
            return false;
        }
        if (!too_long && !out.empty() && out.back() == '\r') {
            out.pop_back();
        }
        return true;
    }

private:
    char buf_[16384]{};
    std::size_t pos_ = 0;
    std::size_t len_ = 0;
};

bool write_json_line(const json& msg) {
    std::string out = msg.dump(-1, ' ', false, json::error_handler_t::replace);
    out.push_back('\n');
    const std::size_t written = std::fwrite(out.data(), 1, out.size(), stdout);
    std::fflush(stdout);
    return written == out.size();
}

json make_result(const json& id, const json& result) {
    return {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"result", result},
    };
}

json make_error(const json& id, int code, std::string_view message) {
    return {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", {
            {"code", code},
            {"message", message},
        }},
    };
}

json make_tool_ok(const json& payload) {
    return {
        {"content", json::array({{
            {"type", "text"},
            {"text", payload.dump(2, ' ', false, json::error_handler_t::replace)},
        }})},
        {"isError", false},
    };
}

json make_tool_error(std::string_view message) {
    return {
        {"content", json::array({{
            {"type", "text"},
            {"text", message},
        }})},
        {"isError", true},
    };
}

bool get_opt_string(const json& args, const char* key, std::string& out, std::string& err) {
    if (!args.contains(key)) return true;
    if (!args[key].is_string()) {
        err = std::string("Argument '") + key + "' must be a string.";
        return false;
    }
    out = args[key].get<std::string>();
    return true;
}

bool get_req_string(const json& args, const char* key, std::string& out, std::string& err) {
    if (!args.contains(key) || !args[key].is_string()) {
        err = std::string("Argument '") + key + "' is required and must be a string.";
        return false;
    }
    out = args[key].get<std::string>();
    return true;
}

bool get_opt_bool(const json& args, const char* key, bool& out, std::string& err) {
    if (!args.contains(key)) return true;
    if (!args[key].is_boolean()) {
        err = std::string("Argument '") + key + "' must be a boolean.";
        return false;
    }
    out = args[key].get<bool>();
    return true;
}

bool get_opt_int(const json& args, const char* key, int& out, std::string& err) {
    if (!args.contains(key)) return true;
    if (!args[key].is_number_integer()) {
        err = std::string("Argument '") + key + "' must be an integer.";
        return false;
    }
    const std::int64_t val = args[key].get<std::int64_t>();
    if (val < -100000 || val > 100000) {
        err = std::string("Argument '") + key + "' is out of sane bounds.";
        return false;
    }
    out = static_cast<int>(val);
    return true;
}

bool get_req_int(const json& args, const char* key, int& out, std::string& err) {
    if (!args.contains(key) || !args[key].is_number_integer()) {
        err = std::string("Argument '") + key + "' is required and must be an integer.";
        return false;
    }
    return get_opt_int(args, key, out, err);
}

bool get_opt_double(const json& args, const char* key, double& out, std::string& err) {
    if (!args.contains(key)) return true;
    if (!args[key].is_number()) {
        err = std::string("Argument '") + key + "' must be a number.";
        return false;
    }
    const double val = args[key].get<double>();
    if (!std::isfinite(val)) {
        err = std::string("Argument '") + key + "' must be finite.";
        return false;
    }
    out = val;
    return true;
}

bool get_opt_uint64(const json& args, const char* key, std::uint64_t& out, std::string& err) {
    if (!args.contains(key)) return true;
    if (!args[key].is_number_unsigned()) {
        err = std::string("Argument '") + key + "' must be an unsigned integer.";
        return false;
    }
    out = args[key].get<std::uint64_t>();
    return true;
}

bool get_req_uint64(const json& args, const char* key, std::uint64_t& out, std::string& err) {
    if (!args.contains(key) || !args[key].is_number_unsigned()) {
        err = std::string("Argument '") + key + "' is required and must be an unsigned integer.";
        return false;
    }
    out = args[key].get<std::uint64_t>();
    return true;
}

bool get_req_string_array(const json& args, const char* key, std::vector<std::string>& out, std::string& err) {
    if (!args.contains(key) || !args[key].is_array()) {
        err = std::string("Argument '") + key + "' is required and must be an array of strings.";
        return false;
    }
    out.clear();
    for (const auto& item : args[key]) {
        if (!item.is_string()) {
            err = std::string("All items in '") + key + "' must be strings.";
            return false;
        }
        out.push_back(item.get<std::string>());
    }
    return true;
}

json build_tools_list() {
    return json::array({
        {
            {"name", "list_monitors"},
            {"description", "List active monitors, virtual desktop bounds (negative coords preserved), and per-monitor DPI scaling."},
            {"inputSchema", {{"type", "object"}, {"properties", json::object()}, {"additionalProperties", false}}},
        },
        {
            {"name", "list_windows"},
            {"description", "List visible non-cloaked app windows with HWND, process_name, monitor_id, UIPI flag, and DWM bounds."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"monitor_id", {{"type", "string"}}},
                    {"title_contains", {{"type", "string"}}},
                    {"include_minimized", {{"type", "boolean"}}},
                    {"include_shell", {{"type", "boolean"}}},
                }},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "get_foreground_window"},
            {"description", "Return metadata (incl. process_name) for the active foreground window and server elevation state."},
            {"inputSchema", {{"type", "object"}, {"properties", json::object()}, {"additionalProperties", false}}},
        },
        {
            {"name", "inspect_ui_tree"},
            {"description", "Inspect UI Automation controls of a window (default foreground) with watchdog timeout and clickable 0..1000 center coords."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"hwnd", {{"type", "integer"}, {"minimum", 1}}},
                    {"max_depth", {{"type", "integer"}, {"minimum", 1}, {"maximum", 10}}},
                    {"max_nodes", {{"type", "integer"}, {"minimum", 1}, {"maximum", 200}}},
                    {"timeout_ms", {{"type", "integer"}, {"minimum", 200}, {"maximum", 5000}}},
                    {"interactive_only", {{"type", "boolean"}}},
                    {"include_offscreen", {{"type", "boolean"}}},
                    {"name_contains", {{"type", "string"}}},
                }},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "take_screenshot"},
            {"description", "Capture a monitor or virtual desktop (optional 0..1000 zoom). Coords remain relative to target_rect_px."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"monitor_id", {{"type", "string"}}},
                    {"x1", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"y1", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"x2", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"y2", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"draw_grid", {{"type", "boolean"}, {"default", false}, {"description", "Label monitor-relative ticks on the image only."}}},
                    {"show_cursor", {{"type", "boolean"}}},
                    {"max_width", {{"type", "integer"}, {"minimum", 320}, {"maximum", 3840}}},
                    {"max_height", {{"type", "integer"}, {"minimum", 320}, {"maximum", 3840}}},
                    {"format", {{"type", "string"}, {"enum", json::array({"jpeg", "png"})}}},
                }},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "capture_window"},
            {"description", "Capture a non-minimized window via PrintWindow (works even if occluded) and return its monitor_norm_bounds."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"hwnd", {{"type", "integer"}, {"minimum", 1}}},
                    {"max_width", {{"type", "integer"}, {"minimum", 320}, {"maximum", 3840}}},
                    {"max_height", {{"type", "integer"}, {"minimum", 320}, {"maximum", 3840}}},
                    {"format", {{"type", "string"}, {"enum", json::array({"jpeg", "png"})}}},
                }},
                {"required", json::array({"hwnd"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "focus_window"},
            {"description", "Restore (if minimized) and focus a non-elevated window HWND; returns resolved_hwnd (auto-resolves Delphi TApplication wrappers)."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {{"hwnd", {{"type", "integer"}, {"minimum", 1}}}}},
                {"required", json::array({"hwnd"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "move_mouse"},
            {"description", "Move cursor to 0..1000 coords on monitor_id (no click)."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"monitor_id", {{"type", "string"}}},
                    {"x", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"y", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                }},
                {"required", json::array({"x", "y"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "click_at"},
            {"description", "Move to 0..1000 coords on monitor_id and click (UIPI-checked, RAII button release, F12 abort)."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"monitor_id", {{"type", "string"}}},
                    {"x", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"y", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"button", {{"type", "string"}, {"enum", json::array({"left", "right", "middle"})}}},
                    {"double_click", {{"type", "boolean"}}},
                }},
                {"required", json::array({"x", "y"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "drag_at"},
            {"description", "Drag mouse from (x1,y1) to (x2,y2) in 0..1000 coords on monitor_id (UIPI-checked, RAII release)."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"monitor_id", {{"type", "string"}}},
                    {"x1", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"y1", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"x2", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"y2", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"button", {{"type", "string"}, {"enum", json::array({"left", "right", "middle"})}}},
                    {"steps", {{"type", "integer"}, {"minimum", 1}, {"maximum", 40}}},
                    {"duration_ms", {{"type", "integer"}, {"minimum", 50}, {"maximum", 3000}}},
                }},
                {"required", json::array({"x1", "y1", "x2", "y2"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "scroll_at"},
            {"description", "Scroll mouse wheel at 0..1000 coords (positive=up/right, negative=down/left)."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"monitor_id", {{"type", "string"}}},
                    {"x", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"y", {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000}}},
                    {"clicks", {{"type", "integer"}, {"minimum", -20}, {"maximum", 20}}},
                    {"horizontal", {{"type", "boolean"}}},
                }},
                {"required", json::array({"x", "y", "clicks"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "type_text"},
            {"description", "Type UTF-8 text into focused control via KEYEVENTF_UNICODE (use paste_text for legacy GUI like Dev-C++)."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {{"text", {{"type", "string"}}}}},
                {"required", json::array({"text"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "paste_text"},
            {"description", "Paste UTF-8 text via clipboard Ctrl+V (CRLF-normalized, safe CF_UNICODETEXT restore) for legacy/self-drawn GUI."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"text", {{"type", "string"}}},
                    {"restore_clipboard", {{"type", "boolean"}}},
                    {"paste_delay_ms", {{"type", "integer"}, {"minimum", 50}, {"maximum", 1000}}},
                    {"use_scancode", {{"type", "boolean"}}},
                }},
                {"required", json::array({"text"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "press_keys"},
            {"description", "Press and release 1..5 key chord (optional use_scancode for legacy GUI). Blocks Ctrl+Alt+Del and Win+L."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"keys", {{"type", "array"}, {"items", {{"type", "string"}}}, {"minItems", 1}, {"maxItems", 5}}},
                    {"use_scancode", {{"type", "boolean"}}},
                }},
                {"required", json::array({"keys"})},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "wait"},
            {"description", "Wait 0..15 seconds while polling the F12 abort key."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {{"seconds", {{"type", "number"}, {"minimum", 0}, {"maximum", 15}}}}},
                {"additionalProperties", false},
            }},
        },
        {
            {"name", "run_steps"},
            {"description", "Execute 1..20 GUI steps fail-fast with pre-validation, foreground assertions, title or 'exe:' window whitelist/blacklist, and final screenshot."},
            {"inputSchema", {
                {"type", "object"},
                {"properties", {
                    {"steps", {
                        {"type", "array"},
                        {"minItems", 1},
                        {"maxItems", 20},
                        {"items", {
                            {"type", "object"},
                            {"properties", {{"action", {{"type", "string"}}}}},
                            {"required", json::array({"action"})},
                        }},
                    }},
                    {"allowed_windows", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                    {"blocked_windows", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                    {"assert_foreground_hwnd", {{"type", "integer"}, {"minimum", 1}}},
                    {"assert_foreground_title", {{"type", "string"}}},
                    {"step_delay_ms", {{"type", "integer"}, {"minimum", 0}, {"maximum", 2000}}},
                    {"capture_after", {{"type", "boolean"}}},
                    {"capture_monitor_id", {{"type", "string"}}},
                    {"capture_hwnd", {{"type", "integer"}, {"minimum", 1}}},
                    {"capture_format", {{"type", "string"}, {"enum", json::array({"jpeg", "png"})}}},
                }},
                {"required", json::array({"steps"})},
                {"additionalProperties", false},
            }},
        },
    });
}

json handle_tool_call(
    const std::string& tool_name,
    const json& args,
    const std::string& dpi_awareness,
    bool& unknown_tool
) {
    unknown_tool = false;
    std::string err;

    if (tool_name == "list_monitors") {
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto elev = win_cua::is_self_elevated();
        json payload = snap.to_json();
        payload["self_elevated"] = elev.has_value() ? json(*elev) : json(nullptr);
        return make_tool_ok(payload);
    }

    if (tool_name == "list_windows") {
        std::string monitor_filter;
        std::string title_contains;
        bool include_minimized = true;
        bool include_shell = false;
        if (!get_opt_string(args, "monitor_id", monitor_filter, err) ||
            !get_opt_string(args, "title_contains", title_contains, err) ||
            !get_opt_bool(args, "include_minimized", include_minimized, err) ||
            !get_opt_bool(args, "include_shell", include_shell, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        return make_tool_ok(win_cua::list_visible_windows(snap, monitor_filter, title_contains, include_minimized, include_shell));
    }

    if (tool_name == "get_foreground_window") {
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const HWND fg = GetForegroundWindow();
        const auto fg_info = win_cua::query_window_info(fg, snap, false);
        const auto elev = win_cua::is_self_elevated();
        return make_tool_ok({
            {"dpi_awareness", snap.dpi_awareness},
            {"self_elevated", elev.has_value() ? json(*elev) : json(nullptr)},
            {"foreground", fg_info.has_value() ? *fg_info : json(nullptr)},
        });
    }

    if (tool_name == "inspect_ui_tree") {
        win_cua::UiaInspectRequest req;
        if (!get_opt_uint64(args, "hwnd", req.hwnd, err) ||
            !get_opt_int(args, "max_depth", req.max_depth, err) ||
            !get_opt_int(args, "max_nodes", req.max_nodes, err) ||
            !get_opt_int(args, "timeout_ms", req.timeout_ms, err) ||
            !get_opt_bool(args, "interactive_only", req.interactive_only, err) ||
            !get_opt_bool(args, "include_offscreen", req.include_offscreen, err) ||
            !get_opt_string(args, "name_contains", req.name_contains, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::inspect_ui_tree_watchdog(req, snap, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "take_screenshot") {
        win_cua::CaptureRequest req;
        if (!get_opt_string(args, "monitor_id", req.monitor_id, err) ||
            !get_opt_int(args, "x1", req.x1, err) ||
            !get_opt_int(args, "y1", req.y1, err) ||
            !get_opt_int(args, "x2", req.x2, err) ||
            !get_opt_int(args, "y2", req.y2, err) ||
            !get_opt_bool(args, "draw_grid", req.draw_grid, err) ||
            !get_opt_bool(args, "show_cursor", req.show_cursor, err) ||
            !get_opt_int(args, "max_width", req.max_width, err) ||
            !get_opt_int(args, "max_height", req.max_height, err) ||
            !get_opt_string(args, "format", req.format, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto cap = win_cua::capture_screen(snap, req, err);
        if (!cap) return make_tool_error(err);
        return {
            {"content", json::array({
                {{"type", "text"}, {"text", cap->metadata.dump(2, ' ', false, json::error_handler_t::replace)}},
                {{"type", "image"}, {"data", win_cua::base64_encode(cap->encoded_bytes.data(), cap->encoded_bytes.size())}, {"mimeType", cap->mime_type}},
            })},
            {"isError", false},
        };
    }

    if (tool_name == "capture_window") {
        std::uint64_t hwnd = 0;
        int max_width = 1280;
        int max_height = 1280;
        std::string format = "jpeg";
        if (!get_req_uint64(args, "hwnd", hwnd, err) ||
            !get_opt_int(args, "max_width", max_width, err) ||
            !get_opt_int(args, "max_height", max_height, err) ||
            !get_opt_string(args, "format", format, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto cap = win_cua::capture_window_by_hwnd(hwnd, max_width, max_height, format, 88, snap, err);
        if (!cap) return make_tool_error(err);
        return {
            {"content", json::array({
                {{"type", "text"}, {"text", cap->metadata.dump(2, ' ', false, json::error_handler_t::replace)}},
                {{"type", "image"}, {"data", win_cua::base64_encode(cap->encoded_bytes.data(), cap->encoded_bytes.size())}, {"mimeType", cap->mime_type}},
            })},
            {"isError", false},
        };
    }

    if (tool_name == "focus_window") {
        if (!win_cua::safety::check_abort(err)) return make_tool_error(err);
        std::uint64_t hwnd = 0;
        if (!get_req_uint64(args, "hwnd", hwnd, err)) return make_tool_error(err);
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::focus_window_by_hwnd(hwnd, snap, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "move_mouse") {
        std::string monitor_id = "primary";
        int x = 0, y = 0;
        if (!get_opt_string(args, "monitor_id", monitor_id, err) ||
            !get_req_int(args, "x", x, err) ||
            !get_req_int(args, "y", y, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::move_mouse_norm(snap, monitor_id, x, y, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "click_at") {
        std::string monitor_id = "primary";
        std::string button = "left";
        bool double_click = false;
        int x = 0, y = 0;
        if (!get_opt_string(args, "monitor_id", monitor_id, err) ||
            !get_req_int(args, "x", x, err) ||
            !get_req_int(args, "y", y, err) ||
            !get_opt_string(args, "button", button, err) ||
            !get_opt_bool(args, "double_click", double_click, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::click_at_norm(snap, monitor_id, x, y, button, double_click, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "drag_at") {
        std::string monitor_id = "primary";
        std::string button = "left";
        int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        int steps = 12, duration_ms = 350;
        if (!get_opt_string(args, "monitor_id", monitor_id, err) ||
            !get_req_int(args, "x1", x1, err) ||
            !get_req_int(args, "y1", y1, err) ||
            !get_req_int(args, "x2", x2, err) ||
            !get_req_int(args, "y2", y2, err) ||
            !get_opt_string(args, "button", button, err) ||
            !get_opt_int(args, "steps", steps, err) ||
            !get_opt_int(args, "duration_ms", duration_ms, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::drag_at_norm(snap, monitor_id, x1, y1, x2, y2, button, steps, duration_ms, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "scroll_at") {
        std::string monitor_id = "primary";
        int x = 0, y = 0, clicks = 0;
        bool horizontal = false;
        if (!get_opt_string(args, "monitor_id", monitor_id, err) ||
            !get_req_int(args, "x", x, err) ||
            !get_req_int(args, "y", y, err) ||
            !get_req_int(args, "clicks", clicks, err) ||
            !get_opt_bool(args, "horizontal", horizontal, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::scroll_at_norm(snap, monitor_id, x, y, clicks, horizontal, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "type_text") {
        std::string text;
        if (!get_req_string(args, "text", text, err)) return make_tool_error(err);
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::type_text_unicode(text, snap, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "paste_text") {
        std::string text;
        bool restore_clipboard = true;
        int paste_delay_ms = 120;
        bool use_scancode = false;
        if (!get_req_string(args, "text", text, err) ||
            !get_opt_bool(args, "restore_clipboard", restore_clipboard, err) ||
            !get_opt_int(args, "paste_delay_ms", paste_delay_ms, err) ||
            !get_opt_bool(args, "use_scancode", use_scancode, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::paste_text_clipboard(text, restore_clipboard, paste_delay_ms, use_scancode, snap, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "press_keys") {
        std::vector<std::string> keys;
        bool use_scancode = false;
        if (!get_req_string_array(args, "keys", keys, err) ||
            !get_opt_bool(args, "use_scancode", use_scancode, err)) {
            return make_tool_error(err);
        }
        const auto snap = win_cua::query_monitors(dpi_awareness, err);
        if (!err.empty()) return make_tool_error(err);
        const auto res = win_cua::press_key_chord(keys, snap, err, use_scancode);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "wait") {
        double seconds = 1.0;
        if (!get_opt_double(args, "seconds", seconds, err)) return make_tool_error(err);
        const auto res = win_cua::wait_seconds(seconds, err);
        return res ? make_tool_ok(*res) : make_tool_error(err);
    }

    if (tool_name == "run_steps") {
        return win_cua::execute_batch_tool(args, dpi_awareness);
    }

    unknown_tool = true;
    return {};
}

bool test_grid() {
    using namespace win_cua;
    CaptureRequest req;
    if (req.draw_grid || grid_step(req) != 100 || grid_pixel(500, -1000, 1001, -1000, 1001, 501) != 250 ||
        grid_pixel(1000, 0, 1920, 0, 1920, 1280) != 1279) return false;
    req.draw_grid = true;
    req.x1 = 213; req.x2 = 813; req.y1 = 400; req.y2 = 700;
    if (grid_step(req) != 50) return false;
    req.x2 = 513;
    const RectPx target{-1000, 0, 1, 1001};
    std::string err;
    const auto crop = region_norm_to_px(target, req.x1, req.y1, req.x2, req.y2, err);
    if (!crop || grid_step(req) != 25 || grid_pixel(375, -1000, 1001, crop->left, crop->width(), 151) != 81)
        return false;
    Gdiplus::Bitmap bmp(301, 301, PixelFormat32bppRGB);
    {
        Gdiplus::Graphics g(&bmp);
        if (g.Clear(Gdiplus::Color(255, 0, 0, 0)) != Gdiplus::Ok ||
            !draw_capture_grid(g, req, target, *crop, 301, 301)) return false;
    }
    Gdiplus::Color vertical, horizontal, between;
    return bmp.GetPixel(162, 113, &vertical) == Gdiplus::Ok && vertical.GetBlue() > 0 &&
           bmp.GetPixel(170, 125, &horizontal) == Gdiplus::Ok && horizontal.GetBlue() > 0 &&
           bmp.GetPixel(170, 113, &between) == Gdiplus::Ok && between.GetBlue() == 0;
}

int run_self_test(
    const std::string& dpi_awareness,
    bool stdin_binary,
    bool stdout_binary,
    bool gdiplus_ok
) {
    std::string err;
    const auto snap = win_cua::query_monitors(dpi_awareness, err);
    if (!err.empty()) {
        const json fail = {{"stage", "v1.0.2"}, {"ok", false}, {"error", err}};
        std::string out = fail.dump(2) + "\n";
        std::fwrite(out.data(), 1, out.size(), stdout);
        return 1;
    }

    // 1. Process-aware ('exe:') + title policy unit test (prevents Chrome tab collision)
    win_cua::safety::WindowPolicy exe_pol{{"exe:devcpp.exe"}, {"exe:chrome.exe"}};
    std::string pol_err;
    const bool exe_policy_ok =
        win_cua::safety::check_window_policy(&exe_pol, "Untitled1 - Dev-C++ 5.11", "devcpp.exe", pol_err) &&
        !win_cua::safety::check_window_policy(&exe_pol, "Automating Dev-C++ Code C... - Google Chrome", "chrome.exe", pol_err) &&
        !win_cua::safety::check_window_policy(&exe_pol, "Dev-C++ Notes", "notepad.exe", pol_err);
    const bool delphi_wrapper_ok =
    win_cua::is_delphi_wrapper_class("TApplication") &&
    win_cua::is_delphi_wrapper_class("TPUtilWindow") &&
    !win_cua::is_delphi_wrapper_class("TMainForm");

    // 2. Watchdog UIA read-only smoke test on active foreground window
    win_cua::UiaInspectRequest uia_req;
    uia_req.hwnd = 0;
    uia_req.max_depth = 3;
    uia_req.max_nodes = 25;
    uia_req.timeout_ms = 1500;
    std::string uia_err;
    json uia_summary = nullptr;
    bool uia_ok = false;
    if (auto uia_res = win_cua::inspect_ui_tree_watchdog(uia_req, snap, uia_err)) {
        uia_ok = true;
        uia_summary = {
            {"hwnd", (*uia_res)["hwnd"]},
            {"title", (*uia_res)["title"]},
            {"process_name", (*uia_res)["process_name"]},
            {"elapsed_ms", (*uia_res)["elapsed_ms"]},
            {"visited_count", (*uia_res)["visited_count"]},
            {"returned_count", (*uia_res)["returned_count"]},
            {"truncated", (*uia_res)["truncated"]},
        };
    } else {
        uia_summary = {{"error", uia_err}};
    }

    const auto elev = win_cua::is_self_elevated();
    const bool grid_ok = gdiplus_ok && test_grid();
    json sparse = {{"returned_count", 6}}, dense = {{"returned_count", 7}};
    win_cua::add_uia_hint(sparse);
    win_cua::add_uia_hint(dense);
    const bool hints_ok = sparse.value("hint", "").find("draw_grid") != std::string::npos && !dense.contains("hint");
    const bool all_ok = grid_ok && hints_ok && build_tools_list().size() == 16 && exe_policy_ok && delphi_wrapper_ok && uia_ok && (sizeof(INPUT) == 40);
    
    const json report = {
        {"stage", "v1.0.2"},
        {"ok", all_ok},
        {"server", kServerName},
        {"version", kServerVersion},
        {"author", kServerAuthor},
        {"sizeof_INPUT", sizeof(INPUT)},
        {"self_elevated", elev.has_value() ? json(*elev) : json(nullptr)},
        {"stdin_binary_mode", stdin_binary},
        {"stdout_binary_mode", stdout_binary},
        {"dpi_awareness", snap.dpi_awareness},
        {"monitor_count", snap.monitors.size()},
        {"tool_count", build_tools_list().size()},
        {"grid_unit_test_ok", grid_ok},
        {"hint_unit_test_ok", hints_ok},
        {"exe_policy_unit_test_ok", exe_policy_ok},
        {"delphi_wrapper_unit_test_ok", delphi_wrapper_ok},
        {"overlay_enabled_by_env", win_cua::overlay::env_overlay_enabled()},
        {"overlay_wda_exclude_from_capture", win_cua::overlay::probe_wda_exclude_from_capture()},
        {"foreground_uia_check", uia_summary},
    };

    std::string out = report.dump(2, ' ', false, json::error_handler_t::replace);
    out.push_back('\n');
    std::fwrite(out.data(), 1, out.size(), stdout);
    std::fflush(stdout);
    return all_ok ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc == 2) {
        const std::wstring_view arg(argv[1]);
        if (arg == L"--hook-stop" || arg == L"--hook-pre-tool")
            return win_cua::run_hook(arg == L"--hook-stop", arg == L"--hook-stop" ? json() : build_tools_list());
    }
    const std::string dpi_awareness = win_cua::ensure_dpi_awareness();
    const bool stdin_binary = (_setmode(_fileno(stdin), _O_BINARY) != -1);
    const bool stdout_binary = (_setmode(_fileno(stdout), _O_BINARY) != -1);
    win_cua::GdiplusSession gdiplus;
    win_cua::overlay::OverlayShutdownGuard overlay_shutdown;

    for (int i = 1; i < argc; ++i) {
        if (std::wstring_view(argv[i]) == L"--self-test") {
            return run_self_test(dpi_awareness, stdin_binary, stdout_binary, gdiplus.ok());
        }
    }

    Logger logger;
    logger.info(std::string("v1.0.2 stdio server started (dpi=") + dpi_awareness +
                ", gdiplus=" + (gdiplus.ok() ? "ok" : "fail") + ")");

    StdinLineReader reader;
    std::string line;
    bool too_long = false;

    while (reader.read_line(line, kMaxRequestLineBytes, too_long)) {
        if (too_long) {
            logger.info("Invalid request: line exceeded maximum allowed size");
            if (!write_json_line(make_error(nullptr, -32600, "Request line exceeds maximum size"))) break;
            continue;
        }
        if (line.find_first_not_of(" \t") == std::string::npos) continue;

        const json req = json::parse(line, nullptr, false);
        if (req.is_discarded()) {
            logger.info("Parse error: invalid JSON frame");
            if (!write_json_line(make_error(nullptr, -32700, "Parse error"))) break;
            continue;
        }
        if (!req.is_object()) {
            if (!write_json_line(make_error(nullptr, -32600, "Invalid Request"))) break;
            continue;
        }

        const bool has_id = req.contains("id");
        const json id = has_id ? req["id"] : json(nullptr);
        if (req.value("jsonrpc", "") != "2.0" || !req.contains("method") || !req["method"].is_string()) {
            if (!write_json_line(make_error(id, -32600, "Invalid Request"))) break;
            continue;
        }

        const std::string method = req["method"].get<std::string>();
        const json params = (req.contains("params") && req["params"].is_object())
            ? req["params"]
            : json::object();

        if (!has_id || method.rfind("notifications/", 0) == 0) {
            logger.info("Notification received: " + method);
            continue;
        }

        logger.info("Request received: " + method);

        json resp;
        if (method == "initialize") {
            const std::string agreed_ver = negotiate_protocol_version(params);
            std::string client_summary = "unknown";
            if (params.contains("clientInfo") && params["clientInfo"].is_object()) {
                const auto& ci = params["clientInfo"];
                client_summary = ci.value("name", "unknown") + "/" + ci.value("version", "unknown");
            }
            logger.info("initialize agreed=" + agreed_ver + " client=" + client_summary);
            resp = make_result(id, {
                {"protocolVersion", agreed_ver},
                {"capabilities", {{"tools", json::object()}}},
                {"serverInfo", {{"name", kServerName}, {"version", kServerVersion}}},
            });
        } else if (method == "ping") {
            resp = make_result(id, json::object());
        } else if (method == "tools/list") {
            resp = make_result(id, {{"tools", build_tools_list()}});
        } else if (method == "tools/call") {
            if (!gdiplus.ok()) {
                resp = make_result(id, make_tool_error("GDI+ initialization failed on this system."));
            } else if (!params.contains("name") || !params["name"].is_string()) {
                resp = make_error(id, -32602, "Invalid params: missing tool name");
            } else {
                const std::string tool_name = params["name"].get<std::string>();
                logger.info("tools/call: " + tool_name);
                const json args = (params.contains("arguments") && params["arguments"].is_object())
                    ? params["arguments"]
                    : json::object();
                bool unknown_tool = false;
                const json tool_res = handle_tool_call(tool_name, args, dpi_awareness, unknown_tool);
                resp = unknown_tool
                    ? make_error(id, -32602, "Unknown tool: " + tool_name)
                    : make_result(id, tool_res);
            }
        } else {
            resp = make_error(id, -32601, "Method not found: " + method);
        }

        if (!write_json_line(resp)) {
            logger.info("stdout write failed; exiting");
            break;
        }
    }

    logger.info("EOF or stream closed; exiting cleanly");
    return 0;
}