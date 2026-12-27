#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace wt::transfer {

// CRC-16/XMODEM (polynomial 0x1021, start value 0).
inline constexpr auto kCrc16Table = [] {
    std::array<std::uint16_t, 256> table{};
    for (unsigned i = 0; i < 256; ++i) {
        unsigned crc = i << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000u) != 0 ? (crc << 1) ^ 0x1021u : crc << 1;
        }
        table[i] = static_cast<std::uint16_t>(crc);
    }
    return table;
}();

inline std::uint16_t crc16(std::string_view data, std::uint16_t crc = 0) {
    for (const char c : data) {
        crc = static_cast<std::uint16_t>((crc << 8) ^ kCrc16Table[((crc >> 8) ^ static_cast<unsigned char>(c)) & 0xFFu]);
    }
    return crc;
}

// The usual reflected CRC-32; start with 0xFFFFFFFF and invert the result.
inline constexpr auto kCrc32Table = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t crc = i;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) != 0 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
        table[i] = crc;
    }
    return table;
}();

inline std::uint32_t crc32Update(std::uint32_t crc, std::string_view data) {
    for (const char c : data) {
        crc = kCrc32Table[(crc ^ static_cast<unsigned char>(c)) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

} // namespace wt::transfer
