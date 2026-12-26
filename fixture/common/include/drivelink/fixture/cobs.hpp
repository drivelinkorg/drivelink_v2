#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace drivelink::fixture {

/// Worst-case COBS encoded byte count (excluding trailing 0x00 delimiter).
constexpr size_t cobsMaxEncodedSize(size_t raw_len)
{
    return raw_len + (raw_len / 254U) + 1U;
}

/// COBS-encode `src[0..src_len)` into `dst[0..dst_cap)`.
/// @return Encoded byte count (excluding 0x00 delimiter), or 0 on invalid arguments / insufficient capacity.
size_t cobsEncode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap);

/// COBS-decode `src[0..src_len)` (containing no 0x00 bytes) into `dst[0..dst_cap)`.
/// @return Decoded byte count, or 0 on malformed COBS input or insufficient capacity.
size_t cobsDecode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap);

/// Bounded streaming COBS frame collector split on 0x00 delimiters.
template <size_t MaxEncoded>
class CobsStreamCollector {
public:
    enum class [[nodiscard]] FeedResult : uint8_t {
        NeedMore = 0,
        FrameReady = 1,
        Overflow = 2,
    };

    /// Feed one byte from the transport. When FrameReady is returned, `frameData()`
    /// and `frameSize()` remain valid until the next `feed()` call.
    FeedResult feed(uint8_t byte)
    {
        if (byte == 0x00) {
            if (overflow_) {
                reset();
                return FeedResult::Overflow;
            }
            if (len_ == 0) {
                return FeedResult::NeedMore;
            }
            ready_len_ = len_;
            len_ = 0;
            return FeedResult::FrameReady;
        }
        if (overflow_) {
            return FeedResult::NeedMore;
        }
        if (len_ >= MaxEncoded) {
            overflow_ = true;
            len_ = 0;
            return FeedResult::NeedMore;
        }
        buf_[len_++] = byte;
        return FeedResult::NeedMore;
    }

    void reset()
    {
        len_ = 0;
        ready_len_ = 0;
        overflow_ = false;
    }

    const uint8_t *frameData() const { return buf_.data(); }
    size_t frameSize() const { return ready_len_; }

private:
    std::array<uint8_t, MaxEncoded> buf_{};
    size_t len_ = 0;
    size_t ready_len_ = 0;
    bool overflow_ = false;
};

} // namespace drivelink::fixture
