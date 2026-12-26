#pragma once

#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <stdexcept>
#include "win_batch.hpp"
#include "win_overlay.hpp"

namespace win_cua {

inline json read_hook_payload() {
    constexpr size_t limit = 4u * 1024u * 1024u;
    std::string body;
    char buf[8192];
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return nullptr;
    while (const auto n = std::fread(buf, 1, sizeof(buf), stdin)) {
        if (body.size() > limit - n) return nullptr;
        body.append(buf, n);
    }
    if (std::ferror(stdin) || body.find('\0') != std::string::npos) return nullptr;
    if (body.empty()) return nullptr;
    return json::parse(body, [](int depth, json::parse_event_t, json&) {
        if (depth > 64) throw std::length_error("hook nesting limit");
        return true;
    }, false);
}

inline bool valid_tool_call(const json& payload, const json& tools) {
    constexpr std::string_view prefix = "computer-use-for-windows-cpp_anti-cu_";
    if (payload.at("hookEventName") != "PreToolUse") return false;
    const auto& call = payload.at("toolCall");
    const auto& name = call.at("name").get_ref<const std::string&>();
    const auto it = call.find("args");
    const json empty_args = json::object();
    const auto& args = (it == call.end() || it->is_null()) ? empty_args : *it;
    if (!name.starts_with(prefix) || !args.is_object()) return false;
    const auto tool = name.substr(prefix.size());
    if (tool == "run_steps" || tool == "press_keys") {
        BatchRequest batch;
        int index = -1;
        std::string err;
        if (tool == "run_steps") return parse_batch_request(args, batch, index, err);
        json step = args;
        step["action"] = "press_keys";
        return parse_batch_request({{"steps", json::array({step})}}, batch, index, err);
    }
    for (const auto& spec : tools) {
        if (spec.at("name") == tool) {
            const auto& schema = spec.at("inputSchema");
            return !args.empty() || !schema.contains("required") || schema.at("required").empty();
        }
    }
    return false;
}

inline int run_hook(bool stop, const json& tools) {
    bool allowed = false;
    try {
        const auto payload = read_hook_payload();
        if (stop) {
            if (payload.at("hookEventName") == "Stop") {
                // Only the MCP process owns injected keys. Never release physical modifiers here.
                for (const auto cls : {L"WinCuaOverlayBorderWnd", L"WinCuaOverlayBadgeWnd", L"WinCuaOverlayRippleWnd"}) {
                    if (HWND hwnd = FindWindowW(cls, nullptr))
                        PostMessageW(hwnd, overlay::kMsgHideNow, 0, 0);
                }
            }
        } else {
            allowed = valid_tool_call(payload, tools);
        }
    } catch (...) {
        // Invalid input denies tool execution, but must never force a new turn.
    }
    const char* result = stop ? R"({"decision":"stop"})" : allowed ? R"({"decision":"allow"})"
        : R"({"decision":"deny","reason":"Invalid anti-cu request or forbidden key chord. Check arguments."})";
    return std::puts(result) < 0 || std::fflush(stdout) != 0 ? 1 : 0;
}

}  // namespace win_cua
