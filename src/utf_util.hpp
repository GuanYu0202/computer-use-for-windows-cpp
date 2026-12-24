#pragma once

#include <windows.h>

#include <cctype>
#include <climits>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace win_cua {

inline std::string wide_to_utf8(std::wstring_view ws) {
    if (ws.empty() || ws.size() > static_cast<std::size_t>(INT_MAX)) {
        return {};
    }
    const int src_len = static_cast<int>(ws.size());
    const int needed = WideCharToMultiByte(CP_UTF8, 0, ws.data(), src_len, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    const int written = WideCharToMultiByte(CP_UTF8, 0, ws.data(), src_len, out.data(), needed, nullptr, nullptr);
    if (written <= 0) {
        return {};
    }
    return out;
}

inline std::optional<std::wstring> utf8_to_wide(std::string_view s) {
    if (s.empty()) {
        return std::wstring{};
    }
    if (s.size() > static_cast<std::size_t>(INT_MAX)) {
        return std::nullopt;
    }
    const int src_len = static_cast<int>(s.size());
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), src_len, nullptr, 0);
    if (needed <= 0) {
        return std::nullopt;
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), src_len, out.data(), needed);
    if (written <= 0) {
        return std::nullopt;
    }
    return out;
}

inline std::string ascii_upper(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return out;
}

inline std::string ascii_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

inline std::string trim_ascii(std::string_view sv) {
    const std::size_t start = sv.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos) {
        return {};
    }
    const std::size_t end = sv.find_last_not_of(" \t\r\n");
    return std::string(sv.substr(start, end - start + 1));
}

inline std::string truncate_utf8(std::string_view s, std::size_t max_bytes) {
    if (s.size() <= max_bytes) {
        return std::string(s);
    }
    std::size_t len = max_bytes;
    while (len > 0 && (static_cast<unsigned char>(s[len]) & 0xC0u) == 0x80u) {
        --len;
    }
    std::string out(s.substr(0, len));
    out.append("...");
    return out;
}

inline std::wstring get_env_wide(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) {
        return {};
    }
    std::vector<wchar_t> buf(needed);
    const DWORD written = GetEnvironmentVariableW(name, buf.data(), needed);
    if (written == 0 || written >= needed) {
        return {};
    }
    return std::wstring(buf.data(), written);
}

inline std::string get_exe_path_utf8() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size()) {
            return wide_to_utf8({buf.data(), len});
        }
        if (buf.size() >= 32768) {
            return {};
        }
        buf.resize(buf.size() * 2);
    }
}

inline std::string get_cwd_utf8() {
    const DWORD needed = GetCurrentDirectoryW(0, nullptr);
    if (needed == 0) {
        return {};
    }
    std::vector<wchar_t> buf(needed);
    const DWORD written = GetCurrentDirectoryW(needed, buf.data());
    if (written == 0 || written >= needed) {
        return {};
    }
    return wide_to_utf8({buf.data(), written});
}

inline std::string local_timestamp_compact() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char ts[32]{};
    std::snprintf(
        ts,
        sizeof(ts),
        "%04u%02u%02u_%02u%02u%02u_%03u",
        st.wYear,
        st.wMonth,
        st.wDay,
        st.wHour,
        st.wMinute,
        st.wSecond,
        st.wMilliseconds
    );
    return ts;
}

inline std::string local_timestamp_log() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char ts[32]{};
    std::snprintf(
        ts,
        sizeof(ts),
        "%04u-%02u-%02u %02u:%02u:%02u.%03u",
        st.wYear,
        st.wMonth,
        st.wDay,
        st.wHour,
        st.wMinute,
        st.wSecond,
        st.wMilliseconds
    );
    return ts;
}

}  // namespace win_cua