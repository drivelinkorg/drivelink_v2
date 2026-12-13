#include "drivelink/fixture/crc16.hpp"

namespace drivelink::fixture {

uint16_t crc16Ccitt(const uint8_t *data, size_t len)
{
    if (!data && len > 0) {
        return 0;
    }
    uint16_t crc = 0xFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8U;
        for (int bit = 0; bit < 8; ++bit) {
            if ((crc & 0x8000U) != 0U) {
                crc = static_cast<uint16_t>((crc << 1U) ^ 0x1021U);
            } else {
                crc = static_cast<uint16_t>(crc << 1U);
            }
        }
    }
    return crc;
}

} // namespace drivelink::fixture
