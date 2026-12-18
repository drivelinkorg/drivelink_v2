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

/// One table lookup per byte; for an 8-bit CRC the shifted-out part is zero,
/// so this is the plain `table[crc ^ byte]` step.
template <typename T>
T crcUpdate(const std::array<T, 256> &table, T crc, const uint8_t *data, size_t len)
{
    constexpr unsigned kTopShift = (sizeof(T) - 1U) * 8U;
    for (size_t i = 0; (data != nullptr) && (i < len); ++i) {
        const auto index = static_cast<uint8_t>((crc >> kTopShift) ^ data[i]);
        crc = static_cast<T>((static_cast<uint32_t>(crc) << 8U) ^ table[index]);
    }
    return crc;
}

constexpr std::array<uint16_t, 256> kCrc16Table = makeCrcTable<uint16_t, 0x1021U>();
constexpr std::array<uint8_t, 256> kCrc8Table = makeCrcTable<uint8_t, 0x07U>();

} // namespace

uint16_t crc16Ccitt(const uint8_t *data, size_t len)
{
    return crcUpdate<uint16_t>(kCrc16Table, 0xFFFFU, data, len);
}

uint8_t crc8(const uint8_t *data, size_t len)
{
    return crcUpdate<uint8_t>(kCrc8Table, 0x00U, data, len);
}

} // namespace drivelink::protocol
