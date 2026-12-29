#pragma once
#include <cstdint>

/// A register that calls `onRead(this, kWhich)` before a read takes `value`, and
/// `onWrite(this, kWhich, written)` in place of a write, both from the namespace
/// of `kWhich`'s enum. A read gives a reference, because drivers read some
/// registers back through one.
template <auto kWhich>
struct HookedReg {
    uint32_t value = 0; ///< the stored word; the model reads and writes it directly
    operator const uint32_t &() const
    {
        onRead(this, kWhich);
        return value;
    }
    HookedReg &operator=(uint32_t v)
    {
        onWrite(this, kWhich, v);
        return *this;
    }
};
