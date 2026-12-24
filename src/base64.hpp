#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace win_cua {

inline std::string base64_encode(const std::uint8_t* data, std::size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    if (len == 0 || data == nullptr) {
        return {};
    }

    std::string out;
    out.reserve(((len + 2) / 3) * 4);

    std::size_t i = 0;
    while (i + 2 < len) {
        const std::uint32_t n =
            (static_cast<std::uint32_t>(data[i]) << 16) |
            (static_cast<std::uint32_t>(data[i + 1]) << 8) |
            static_cast<std::uint32_t>(data[i + 2]);
        out.push_back(kTable[(n >> 18) & 0x3Fu]);
        out.push_back(kTable[(n >> 12) & 0x3Fu]);
        out.push_back(kTable[(n >> 6) & 0x3Fu]);
        out.push_back(kTable[n & 0x3Fu]);
        i += 3;
    }

    const std::size_t rem = len - i;
    if (rem == 1) {
        const std::uint32_t n = static_cast<std::uint32_t>(data[i]) << 16;
        out.push_back(kTable[(n >> 18) & 0x3Fu]);
        out.push_back(kTable[(n >> 12) & 0x3Fu]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const std::uint32_t n =
            (static_cast<std::uint32_t>(data[i]) << 16) |
            (static_cast<std::uint32_t>(data[i + 1]) << 8);
        out.push_back(kTable[(n >> 18) & 0x3Fu]);
        out.push_back(kTable[(n >> 12) & 0x3Fu]);
        out.push_back(kTable[(n >> 6) & 0x3Fu]);
        out.push_back('=');
    }

    return out;
}

}  // namespace win_cua