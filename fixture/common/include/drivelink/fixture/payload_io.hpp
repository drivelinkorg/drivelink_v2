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

    PayloadIo(Byte *buf, size_t size) : buf_(buf), size_(buf ? size : 0U) {}

    /// The scalars one after the other, without padding.
    template <WireScalar... Scalars>
    bool operator()(Scalars &...scalars)
    {
        return (transfer(&scalars, 1U) && ...);
    }

    /// The first `count` items of a std::array: scalars, or structs that fields() accepts.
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

    /// A count and then that many items.
    bool counted(auto &count, auto &array) { return (*this)(count) && items(array, count); }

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

/// Stands in for a member of any type, to count the members of a struct.
struct AnyMember {
    template <class T>
    operator T() const;
};

template <class Struct, class... Members>
consteval size_t memberCount()
{
    if constexpr (requires { Struct{Members{}..., AnyMember{}}; }) {
        return memberCount<Struct, Members..., AnyMember>();
    } else {
        return sizeof...(Members);
    }
}

/// The payload of a struct of scalars: its members in the order they are declared. A message
/// with a counted array or a value to check has its own overload in payload.hpp.
bool fields(auto &io, auto &m)
{
    constexpr size_t count = memberCount<std::remove_const_t<std::remove_reference_t<decltype(m)>>>();
    if constexpr (count == 0) {
        return true;
    } else if constexpr (count == 1) {
        auto &[a] = m;
        return io(a);
    } else if constexpr (count == 2) {
        auto &[a, b] = m;
        return io(a, b);
    } else if constexpr (count == 3) {
        auto &[a, b, c] = m;
        return io(a, b, c);
    } else if constexpr (count == 4) {
        auto &[a, b, c, d] = m;
        return io(a, b, c, d);
    } else if constexpr (count == 5) {
        auto &[a, b, c, d, e] = m;
        return io(a, b, c, d, e);
    } else if constexpr (count == 6) {
        auto &[a, b, c, d, e, f] = m;
        return io(a, b, c, d, e, f);
    } else if constexpr (count == 7) {
        auto &[a, b, c, d, e, f, g] = m;
        return io(a, b, c, d, e, f, g);
    } else {
        static_assert(count == 12, "add a branch for this number of members");
        auto &[a, b, c, d, e, f, g, h, i, j, k, l] = m;
        return io(a, b, c, d, e, f, g, h, i, j, k, l);
    }
}

} // namespace drivelink::fixture
