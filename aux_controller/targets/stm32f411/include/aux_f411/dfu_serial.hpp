#pragma once

// The serial number the F411's ROM USB DFU loader reports, from the 96-bit
// UID (three little-endian words at UID_BASE): word0 + word2 in 8 upper-case
// hex digits, then the top half of word1 in 4. AN2606 does not give the
// derivation; it is ST's USB device examples', the one tools/bench_fw.py
// stm32_dfu_serial() uses, and the bench confirms it for the F411 (B1).
// Pure: the console prints it so bench_fw.py f411 can pick the board.

#include <array>
#include <cstdint>

namespace aux_f411 {

inline constexpr std::size_t kUidBytes = 12;

constexpr std::array<char, 13> dfuSerial(const std::array<uint8_t, kUidBytes>& uid) noexcept
{
    const auto word = [&uid](std::size_t index) {
        return static_cast<uint32_t>(uid[4 * index]) | (static_cast<uint32_t>(uid[4 * index + 1]) << 8) |
               (static_cast<uint32_t>(uid[4 * index + 2]) << 16) | (static_cast<uint32_t>(uid[4 * index + 3]) << 24);
    };
    const uint32_t high = word(0) + word(2);
    const uint32_t low = word(1) >> 16;
    constexpr char kHex[] = "0123456789ABCDEF";
    std::array<char, 13> out{};
    for (std::size_t i = 0; i < 8; ++i) {
        out[i] = kHex[(high >> (28 - 4 * i)) & 0xF];
    }
    for (std::size_t i = 0; i < 4; ++i) {
        out[8 + i] = kHex[(low >> (12 - 4 * i)) & 0xF];
    }
    return out;
}

} // namespace aux_f411
