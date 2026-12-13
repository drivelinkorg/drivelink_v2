#include "drivelink/fixture/cobs.hpp"

namespace drivelink::fixture {

size_t cobsEncode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap)
{
    if (!dst || (src_len > 0 && !src) || dst_cap < cobsMaxEncodedSize(src_len)) {
        return 0;
    }

    size_t read_idx = 0;
    size_t write_idx = 1;
    size_t code_idx = 0;
    uint8_t code = 1;

    while (read_idx < src_len) {
        if (src[read_idx] == 0x00) {
            dst[code_idx] = code;
            code = 1;
            code_idx = write_idx++;
            ++read_idx;
        } else {
            dst[write_idx++] = src[read_idx++];
            ++code;
            if (code == 0xFF) {
                dst[code_idx] = code;
                code = 1;
                code_idx = write_idx++;
            }
        }
    }

    dst[code_idx] = code;
    return write_idx;
}

size_t cobsDecode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap)
{
    if (!src || !dst || src_len == 0) {
        return 0;
    }

    size_t read_idx = 0;
    size_t write_idx = 0;

    while (read_idx < src_len) {
        const uint8_t code = src[read_idx++];
        if (code == 0x00) {
            return 0;
        }
        const size_t copy_count = static_cast<size_t>(code) - 1U;
        if (read_idx + copy_count > src_len || write_idx + copy_count > dst_cap) {
            return 0;
        }
        for (size_t i = 0; i < copy_count; ++i) {
            const uint8_t b = src[read_idx++];
            if (b == 0x00) {
                return 0;
            }
            dst[write_idx++] = b;
        }
        if (code < 0xFF && read_idx < src_len) {
            if (write_idx >= dst_cap) {
                return 0;
            }
            dst[write_idx++] = 0x00;
        }
    }

    return write_idx;
}

} // namespace drivelink::fixture
