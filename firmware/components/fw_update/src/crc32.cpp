#include "fw_update/crc32.hpp"

#include <array>

namespace fw_update {
namespace {

// Nibble table: small enough for the loader, fast enough for 256-byte records.
constexpr std::array<uint32_t, 16> kNibble = [] {
    std::array<uint32_t, 16> table{};
    for (uint32_t i = 0; i < 16u; ++i) {
        uint32_t c = i;
        for (int bit = 0; bit < 4; ++bit) {
            c = (c & 1u) != 0u ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        }
        table[i] = c;
    }
    return table;
}();

}  // namespace

uint32_t crc32Update(uint32_t state, std::span<const uint8_t> bytes) {
    for (const uint8_t b : bytes) {
        state ^= b;
        state = (state >> 4) ^ kNibble[state & 0xFu];
        state = (state >> 4) ^ kNibble[state & 0xFu];
    }
    return state;
}

}  // namespace fw_update
