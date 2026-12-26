#include "drivelink/protocol/crc.hpp"

#include <array>

namespace drivelink::protocol {

namespace {

/// The 256-entry lookup table of an MSB-first (non-reflected) CRC of width
/// 8 * sizeof(T), built at compile time.
template <typename T, T Polynomial>
constexpr std::array<T, 256> makeCrcTable()
{
    constexpr unsigned kTopShift = (sizeof(T) - 1U) * 8U;
    constexpr T kTopBit = static_cast<T>(T{1} << (sizeof(T) * 8U - 1U));
    std::array<T, 256> table{};
    for (size_t i = 0; i < table.size(); ++i) {
        auto crc = static_cast<T>(i << kTopShift);
        for (int bit = 0; bit < 8; ++bit) {
            crc = static_cast<T>(((crc & kTopBit) != 0U) ? ((crc << 1U) ^ Polynomial) : (crc << 1U));
        }
        table[i] = crc;
    }
    return table;
}

constexpr std::array<uint16_t, 256> kCrc16Table = makeCrcTable<uint16_t, 0x1021U>();
constexpr std::array<uint8_t, 256> kCrc8Table = makeCrcTable<uint8_t, 0x07U>();

} // namespace

uint16_t crc16Ccitt(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFU;
    for (size_t i = 0; (data != nullptr) && (i < len); ++i) {
        crc = static_cast<uint16_t>((crc << 8U) ^ kCrc16Table[static_cast<uint8_t>((crc >> 8U) ^ data[i])]);
    }
    return crc;
}

uint8_t crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0x00U;
    for (size_t i = 0; (data != nullptr) && (i < len); ++i) {
        crc = kCrc8Table[static_cast<uint8_t>(crc ^ data[i])];
    }
    return crc;
}

} // namespace drivelink::protocol

namespace {
// Planted for the gate of static_analysis Q5a; the next commit removes it.
[[maybe_unused]] long long plantedFinding(unsigned count) { return 4U * count; }
} // namespace
