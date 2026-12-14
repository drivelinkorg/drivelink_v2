#pragma once

#include <cstdint>
#include <span>

namespace fw_update {

/// CRC-32 as zlib computes it (reflected polynomial 0xEDB88320, initial value
/// and final XOR 0xFFFFFFFF). The check value of "123456789" is 0xCBF43926.
/// Start with kCrc32Init, feed bytes with crc32Update(), finish with
/// crc32Final().
inline constexpr uint32_t kCrc32Init = 0xFFFFFFFFu;
uint32_t crc32Update(uint32_t state, std::span<const uint8_t> bytes);
inline constexpr uint32_t crc32Final(uint32_t state) { return state ^ 0xFFFFFFFFu; }
inline uint32_t crc32(std::span<const uint8_t> bytes) { return crc32Final(crc32Update(kCrc32Init, bytes)); }

}  // namespace fw_update
