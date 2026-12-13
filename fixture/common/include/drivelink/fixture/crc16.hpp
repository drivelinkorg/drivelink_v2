#pragma once

#include <cstddef>
#include <cstdint>

namespace drivelink::fixture {

/// CRC-16/CCITT-FALSE: polynomial 0x1021, initial value 0xFFFF, no reflection,
/// no final XOR ("123456789" -> 0x29B1). Matches drivelink::protocol::crc16Ccitt.
uint16_t crc16Ccitt(const uint8_t *data, size_t len);

} // namespace drivelink::fixture
