#pragma once

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "base64.hpp"
#include "safety.hpp"
#include "utf_util.hpp"
#include "win_capture.hpp"
#include "win_dpi_monitor.hpp"
#include "win_input.hpp"
#include "win_window.hpp"

namespace win_cua {

using json = nlohmann::json;

enum class BatchAction {
    FocusWindow,
    MoveMouse,
    ClickAt,
    DragAt,
    ScrollAt,
    TypeText,
    PasteText,
    PressKeys,
    Wait,
    AssertForeground,
};

struct ParsedStep {
    BatchAction action = BatchAction::Wait;
    std::string action_name;

    std::uint64_t hwnd = 0;
    std::string monitor_id = "primary";
    int x = 0;
    int y = 0;
    int x1 = 0;
    int y1 = 0;
    int x2 = 0;
    int y2 = 0;
    std::string button = "left";
    bool double_click = false;
    int drag_steps = 12;
    int duration_ms = 350;
    int clicks = 0;
    bool horizontal = false;
    std::string text;
    bool restore_clipboard = true;
    int paste_delay_ms = 120;
    std::vector<std::string> keys;
    bool use_scancode = false;
    double seconds = 0.5;
    std::string title_contains;
};

struct BatchRequest {
    std::vector<ParsedStep> steps;
    safety::WindowPolicy policy;
    std::uint64_t assert_foreground_hwnd = 0;
    std::string assert_foreground_title;
    int step_delay_ms = 80;
    bool capture_after = true;
    std::string capture_monitor_id = "primary";
    std::uint64_t capture_hwnd = 0;
    std::string capture_format = "jpeg";
};

inline bool parse_batch_int(const json& obj, const char* key, bool required, int min_v, int max_v, int& out, std::string& err) {
    if (!obj.contains(key)) {
        if (required) {
            err = std::string("Missing required integer '") + key + "'.";
            return false;
        }
        return true;
    }
    if (!obj[key].is_number_integer()) {
        err = std::string("Field '") + key + "' must be an integer.";
        return false;
    }
    const std::int64_t v = obj[key].get<std::int64_t>();
    if (v < min_v || v > max_v) {
        err = std::string("Field '") + key + "' out of range [" + std::to_string(min_v) + ".." + std::to_string(max_v) + "].";
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

inline bool parse_batch_str(const json& obj, const char* key, bool required, std::string& out, std::string& err) {
    if (!obj.contains(key)) {
        if (required) {
            err = std::string("Missing required string '") + key + "'.";
            return false;
        }
        return true;
    }
    if (!obj[key].is_string()) {
        err = std::string("Field '") + key + "' must be a string.";
        return false;
    }
    out = obj[key].get<std::string>();
    return true;
}

inline bool parse_batch_bool(const json& obj, const char* key, bool& out, std::string& err) {
    if (!obj.contains(key)) return true;
    if (!obj[key].is_boolean()) {
        err = std::string("Field '") + key + "' must be a boolean.";
        return false;
    }
    out = obj[key].get<bool>();
    return true;
}

inline bool parse_batch_uint64(const json& obj, const char* key, bool required, std::uint64_t& out, std::string& err) {
    if (!obj.contains(key)) {
        if (required) {
            err = std::string("Missing required unsigned integer '") + key + "'.";
            return false;
        }
        return true;
    }
    if (!obj[key].is_number_unsigned()) {
        err = std::string("Field '") + key + "' must be an unsigned integer.";
        return false;
    }
    out = obj[key].get<std::uint64_t>();
    return true;
}

inline bool parse_batch_str_array(const json& obj, const char* key, bool required, std::vector<std::string>& out, std::string& err) {
    if (!obj.contains(key)) {
        if (required) {
            err = std::string("Missing required string array '") + key + "'.";
            return false;
        }
        return true;
    }
    if (!obj[key].is_array()) {
        err = std::string("Field '") + key + "' must be an array of strings.";
        return false;
    }
    out.clear();
    for (const auto& item : obj[key]) {
        if (!item.is_string()) {
            err = std::string("All elements in '") + key + "' must be strings.";
            return false;
        }
        out.push_back(item.get<std::string>());
    }
    return true;
}

inline bool parse_batch_request(const json& args, BatchRequest& out, int& failed_step_index, std::string& err) {
    failed_step_index = -1;
    if (!args.contains("steps") || !args["steps"].is_array()) {
        err = "Argument 'steps' is required and must be an array of 1..20 step objects.";
        return false;
    }
    const auto& steps_arr = args["steps"];
    if (steps_arr.empty() || steps_arr.size() > 20) {
        err = "Argument 'steps' must contain 1..20 steps.";
        return false;
    }

    if (!parse_batch_str_array(args, "allowed_windows", false, out.policy.allowed_windows, err) ||
        !parse_batch_str_array(args, "blocked_windows", false, out.policy.blocked_windows, err) ||
        !parse_batch_uint64(args, "assert_foreground_hwnd", false, out.assert_foreground_hwnd, err) ||
        !parse_batch_str(args, "assert_foreground_title", false, out.assert_foreground_title, err) ||
        !parse_batch_int(args, "step_delay_ms", false, 0, 2000, out.step_delay_ms, err) ||
        !parse_batch_bool(args, "capture_after", out.capture_after, err) ||
        !parse_batch_str(args, "capture_monitor_id", false, out.capture_monitor_id, err) ||
        !parse_batch_uint64(args, "capture_hwnd", false, out.capture_hwnd, err) ||
        !parse_batch_str(args, "capture_format", false, out.capture_format, err)) {
        return false;
    }

    const std::string fmt = ascii_lower(trim_ascii(out.capture_format));
    if (fmt != "jpeg" && fmt != "png") {
        err = "capture_format must be 'jpeg' or 'png'.";
        return false;
    }
    out.capture_format = fmt;

    out.steps.clear();
    out.steps.reserve(steps_arr.size());

    for (std::size_t i = 0; i < steps_arr.size(); ++i) {
        const auto& s = steps_arr[i];
        failed_step_index = static_cast<int>(i);
        if (!s.is_object()) {
            err = "Step " + std::to_string(i) + " must be an object.";
            return false;
        }
        std::string act;
        if (!parse_batch_str(s, "action", true, act, err)) {
            err = "Step " + std::to_string(i) + ": " + err;
            return false;
        }
        act = ascii_lower(trim_ascii(act));

        ParsedStep ps;
        ps.action_name = act;

        if (act == "focus_window") {
            ps.action = BatchAction::FocusWindow;
            if (!parse_batch_uint64(s, "hwnd", true, ps.hwnd, err) || ps.hwnd == 0) {
                if (err.empty()) err = "hwnd must be > 0.";
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
        } else if (act == "move_mouse") {
            ps.action = BatchAction::MoveMouse;
            if (!parse_batch_str(s, "monitor_id", false, ps.monitor_id, err) ||
                !parse_batch_int(s, "x", true, 0, 1000, ps.x, err) ||
                !parse_batch_int(s, "y", true, 0, 1000, ps.y, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
        } else if (act == "click_at") {
            ps.action = BatchAction::ClickAt;
            if (!parse_batch_str(s, "monitor_id", false, ps.monitor_id, err) ||
                !parse_batch_int(s, "x", true, 0, 1000, ps.x, err) ||
                !parse_batch_int(s, "y", true, 0, 1000, ps.y, err) ||
                !parse_batch_str(s, "button", false, ps.button, err) ||
                !parse_batch_bool(s, "double_click", ps.double_click, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
            if (!resolve_mouse_up_flag(ps.button, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
        } else if (act == "drag_at") {
            ps.action = BatchAction::DragAt;
            if (!parse_batch_str(s, "monitor_id", false, ps.monitor_id, err) ||
                !parse_batch_int(s, "x1", true, 0, 1000, ps.x1, err) ||
                !parse_batch_int(s, "y1", true, 0, 1000, ps.y1, err) ||
                !parse_batch_int(s, "x2", true, 0, 1000, ps.x2, err) ||
                !parse_batch_int(s, "y2", true, 0, 1000, ps.y2, err) ||
                !parse_batch_str(s, "button", false, ps.button, err) ||
                !parse_batch_int(s, "steps", false, 1, 40, ps.drag_steps, err) ||
                !parse_batch_int(s, "duration_ms", false, 50, 3000, ps.duration_ms, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
            if (!resolve_mouse_up_flag(ps.button, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
        } else if (act == "scroll_at") {
            ps.action = BatchAction::ScrollAt;
            if (!parse_batch_str(s, "monitor_id", false, ps.monitor_id, err) ||
                !parse_batch_int(s, "x", true, 0, 1000, ps.x, err) ||
                !parse_batch_int(s, "y", true, 0, 1000, ps.y, err) ||
                !parse_batch_int(s, "clicks", true, -20, 20, ps.clicks, err) ||
                !parse_batch_bool(s, "horizontal", ps.horizontal, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
            if (ps.clicks == 0) {
                err = "Step " + std::to_string(i) + ": clicks must be non-zero.";
                return false;
            }
        } else if (act == "type_text") {
            ps.action = BatchAction::TypeText;
            if (!parse_batch_str(s, "text", true, ps.text, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
        } else if (act == "paste_text") {
            ps.action = BatchAction::PasteText;
            if (!parse_batch_str(s, "text", true, ps.text, err) ||
                !parse_batch_bool(s, "restore_clipboard", ps.restore_clipboard, err) ||
                !parse_batch_int(s, "paste_delay_ms", false, 50, 1000, ps.paste_delay_ms, err) ||
                !parse_batch_bool(s, "use_scancode", ps.use_scancode, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
        } else if (act == "press_keys") {
            ps.action = BatchAction::PressKeys;
            if (!parse_batch_str_array(s, "keys", true, ps.keys, err) ||
                !parse_batch_bool(s, "use_scancode", ps.use_scancode, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
            if (ps.keys.empty() || ps.keys.size() > 5) {
                err = "Step " + std::to_string(i) + ": keys must contain 1..5 items.";
                return false;
            }
            std::vector<WORD> vks;
            for (const auto& k : ps.keys) {
                auto vk = resolve_key_vk(k);
                if (!vk) {
                    err = "Step " + std::to_string(i) + ": unsupported key '" + k + "'.";
                    return false;
                }
                vks.push_back(*vk);
            }
            if (safety::is_forbidden_chord(vks, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
        } else if (act == "wait") {
            ps.action = BatchAction::Wait;
            if (!s.contains("seconds") || !s["seconds"].is_number()) {
                err = "Step " + std::to_string(i) + ": 'seconds' is required and must be a number in 0..15.";
                return false;
            }
            ps.seconds = s["seconds"].get<double>();
            if (!std::isfinite(ps.seconds) || ps.seconds < 0.0 || ps.seconds > 15.0) {
                err = "Step " + std::to_string(i) + ": 'seconds' must be in 0..15.";
                return false;
            }
        } else if (act == "assert_foreground") {
            ps.action = BatchAction::AssertForeground;
            if (!parse_batch_uint64(s, "hwnd", false, ps.hwnd, err) ||
                !parse_batch_str(s, "title_contains", false, ps.title_contains, err)) {
                err = "Step " + std::to_string(i) + ": " + err;
                return false;
            }
            if (ps.hwnd == 0 && trim_ascii(ps.title_contains).empty()) {
                err = "Step " + std::to_string(i) + ": assert_foreground requires 'hwnd' or 'title_contains'.";
                return false;
            }
        } else {
            err = "Step " + std::to_string(i) + ": unknown action '" + act + "'.";
            return false;
        }

        out.steps.push_back(std::move(ps));
    }

    failed_step_index = -1;
    return true;
}

inline bool check_foreground_assertion(
    std::uint64_t expected_hwnd,
    std::string_view expected_title,
    std::string& error_out
) {
    if (expected_hwnd == 0 && trim_ascii(expected_title).empty()) {
        return true;
    }
    const HWND fg = GetForegroundWindow();
    const std::uint64_t actual_hwnd = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(fg));
    const std::string actual_title = safety::get_hwnd_title_utf8(fg);

    if (expected_hwnd != 0 && actual_hwnd != expected_hwnd) {
        error_out = "Foreground assertion failed: expected hwnd=" + std::to_string(expected_hwnd) +
                    ", actual hwnd=" + std::to_string(actual_hwnd) + " ('" + actual_title + "').";
        return false;
    }
    if (!trim_ascii(expected_title).empty() && !safety::contains_icase_utf8(actual_title, expected_title)) {
        error_out = "Foreground assertion failed: expected title containing '" + std::string(expected_title) +
                    "', actual foreground is '" + actual_title + "' (hwnd=" + std::to_string(actual_hwnd) + ").";
        return false;
    }
    return true;
}

inline bool is_input_step(BatchAction a) {
    return a == BatchAction::ClickAt ||
           a == BatchAction::DragAt ||
           a == BatchAction::ScrollAt ||
           a == BatchAction::TypeText ||
           a == BatchAction::PasteText ||
           a == BatchAction::PressKeys;
}

inline json execute_batch_tool(const json& args, const std::string& dpi_awareness) {
    BatchRequest req;
    int pre_fail_idx = -1;
    std::string pre_err;
    if (!parse_batch_request(args, req, pre_fail_idx, pre_err)) {
        const json payload = {
            {"ok", false},
            {"phase", "pre_validation"},
            {"executed_steps", 0},
            {"failed_step_index", pre_fail_idx},
            {"error", pre_err},
        };
        return {
            {"content", json::array({{{"type", "text"}, {"text", payload.dump(2, ' ', false, json::error_handler_t::replace)}}})},
            {"isError", true},
        };
    }

    std::string snap_err;
    const auto snap = query_monitors(dpi_awareness, snap_err);
    if (!snap_err.empty()) {
        return {
            {"content", json::array({{{"type", "text"}, {"text", snap_err}}})},
            {"isError", true},
        };
    }

    const safety::WindowPolicy* pol = req.policy.empty() ? nullptr : &req.policy;
    json step_results = json::array();
    bool all_ok = true;
    int failed_idx = -1;
    std::string fail_err;

    for (std::size_t i = 0; i < req.steps.size(); ++i) {
        const auto& st = req.steps[i];
        std::string step_err;
        if (!safety::check_abort(step_err)) {
            all_ok = false;
            failed_idx = static_cast<int>(i);
            fail_err = step_err;
            break;
        }

        if (is_input_step(st.action)) {
            if (!check_foreground_assertion(req.assert_foreground_hwnd, req.assert_foreground_title, step_err)) {
                all_ok = false;
                failed_idx = static_cast<int>(i);
                fail_err = step_err;
                break;
            }
        }

        std::optional<json> res;
        switch (st.action) {
            case BatchAction::FocusWindow: {
                HWND target = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(st.hwnd));
                if (!IsWindow(target)) {
                    step_err = "Window hwnd=" + std::to_string(st.hwnd) + " does not exist.";
                } else if (safety::check_hwnd_policy(pol, target, step_err)) {
                    res = focus_window_by_hwnd(st.hwnd, snap, step_err);
                    if (res && !res->value("focused", false)) {
                        step_err = res->value("note", "focus_window did not activate target window.") +
                                   " hint: " + res->value("hint", "Check focus.");
                        res.reset();
                    }
                }
                break;
            }
            case BatchAction::MoveMouse:
                res = move_mouse_norm(snap, st.monitor_id, st.x, st.y, step_err, pol);
                break;
            case BatchAction::ClickAt:
                res = click_at_norm(snap, st.monitor_id, st.x, st.y, st.button, st.double_click, step_err, pol);
                break;
            case BatchAction::DragAt:
                res = drag_at_norm(snap, st.monitor_id, st.x1, st.y1, st.x2, st.y2, st.button, st.drag_steps, st.duration_ms, step_err, pol);
                break;
            case BatchAction::ScrollAt:
                res = scroll_at_norm(snap, st.monitor_id, st.x, st.y, st.clicks, st.horizontal, step_err, pol);
                break;
            case BatchAction::TypeText:
                res = type_text_unicode(st.text, snap, step_err, pol);
                break;
            case BatchAction::PasteText:
                res = paste_text_clipboard(st.text, st.restore_clipboard, st.paste_delay_ms, st.use_scancode, snap, step_err, pol);
                break;
            case BatchAction::PressKeys:
                res = press_key_chord(st.keys, snap, step_err, st.use_scancode, pol);
                break;
            case BatchAction::Wait:
                res = wait_seconds(st.seconds, step_err);
                break;
            case BatchAction::AssertForeground:
                if (check_foreground_assertion(st.hwnd, st.title_contains, step_err)) {
                    const HWND fg = GetForegroundWindow();
                    res = json{
                        {"asserted", true},
                        {"foreground_hwnd", static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(fg))},
                        {"foreground_title", safety::get_hwnd_title_utf8(fg)},
                    };
                }
                break;
        }

        if (!res) {
            all_ok = false;
            failed_idx = static_cast<int>(i);
            fail_err = step_err.empty() ? "Step failed." : step_err;
            step_results.push_back({
                {"index", i},
                {"action", st.action_name},
                {"ok", false},
                {"error", fail_err},
            });
            break;
        }

        step_results.push_back({
            {"index", i},
            {"action", st.action_name},
            {"ok", true},
            {"result", *res},
        });

        if (i + 1 < req.steps.size() && req.step_delay_ms > 0) {
            std::string sleep_err;
            if (!safety::sleep_with_abort(static_cast<DWORD>(req.step_delay_ms), sleep_err)) {
                all_ok = false;
                failed_idx = static_cast<int>(i + 1);
                fail_err = sleep_err;
                break;
            }
        }
    }

    const HWND final_fg = GetForegroundWindow();
    json report = {
        {"ok", all_ok},
        {"total_steps", req.steps.size()},
        {"executed_steps", step_results.size()},
        {"failed_step_index", failed_idx},
        {"final_foreground_hwnd", static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(final_fg))},
        {"final_foreground_title", safety::get_hwnd_title_utf8(final_fg)},
        {"steps", step_results},
    };
    if (!all_ok) {
        report["error"] = fail_err;
    }

    json content = json::array();
    std::optional<CaptureResult> cap;
    if (req.capture_after) {
        std::string cap_err;
        if (req.capture_hwnd != 0) {
            cap = capture_window_by_hwnd(req.capture_hwnd, 1280, 1280, req.capture_format, 88, snap, cap_err);
        } else {
            CaptureRequest creq;
            creq.monitor_id = req.capture_monitor_id;
            creq.format = req.capture_format;
            cap = capture_screen(snap, creq, cap_err);
        }
        if (cap) {
            report["final_capture"] = cap->metadata;
        } else {
            report["final_capture_error"] = cap_err;
        }
    }

    content.push_back({
        {"type", "text"},
        {"text", report.dump(2, ' ', false, json::error_handler_t::replace)},
    });
    if (cap) {
        content.push_back({
            {"type", "image"},
            {"data", base64_encode(cap->encoded_bytes.data(), cap->encoded_bytes.size())},
            {"mimeType", cap->mime_type},
        });
    }

    return {
        {"content", content},
        {"isError", !all_ok},
    };
}

}  // namespace win_cua