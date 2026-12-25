#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace drivelink::fixture {

/// An integer or an enum, sent as its little-endian bytes.
template <class T>
concept WireScalar = (std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool>) || std::is_enum_v<T>;

/// Reads or writes a payload's fields in order, without ever leaving the buffer. A step that
/// doesn't fit returns false, and so ends the message's `&&` chain.
template <bool Writing>
class PayloadIo {
public:
    using Byte = std::conditional_t<Writing, uint8_t, const uint8_t>;
    /// How a message is passed: read from when writing the payload, filled in when reading it.
    template <class Msg>
    using Ref = std::conditional_t<Writing, const Msg &, Msg &>;

    PayloadIo(Byte *buf, size_t size) : buf_(buf), size_(buf ? size : 0U) {}

    /// The scalars one after the other, without padding.
    template <WireScalar... Scalars>
    bool operator()(Scalars &...scalars)
    {
        return (transfer(&scalars, 1U) && ...);
    }

    /// The first `count` items of a std::array: scalars, or records with their own fields().
    /// False when the array is smaller.
    template <class Array>
    bool items(Array &array, size_t count)
    {
        if (count > array.size()) {
            return false;
        }
        if constexpr (WireScalar<typename Array::value_type>) {
            return transfer(array.data(), count);
        } else {
            for (size_t i = 0; i < count; ++i) {
                if (!fields(*this, array[i])) {
                    return false;
                }
            }
            return true;
        }
    }

    /// Bytes read or written so far.
    size_t used() const { return used_; }
    bool atEnd() const { return used_ == size_; }

private:
    template <class T>
    bool transfer(T *values, size_t count)
    {
        static_assert(std::endian::native == std::endian::little);
        const size_t bytes = count * sizeof(T);
        if (bytes > size_ - used_) {
            return false;
        }
        if constexpr (Writing) {
            std::memcpy(buf_ + used_, values, bytes);
        } else {
            std::memcpy(values, buf_ + used_, bytes);
        }
        used_ += bytes;
        return true;
    }

    Byte *buf_;
    size_t size_;
    size_t used_ = 0;
};

using PayloadWriter = PayloadIo<true>;
using PayloadReader = PayloadIo<false>;

} // namespace drivelink::fixture
