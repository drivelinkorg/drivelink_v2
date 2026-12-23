#pragma once

/// The linear table lookup the hwcaps sources share.

#include <span>

namespace drivelink::hwcaps {

/// The first of `items` whose `key` member equals `value`, or nullptr. Forced inline: the
/// ESP32-S3 images build at -Og, where a call would cost more than the loop it replaced.
template <typename T, typename Key>
[[gnu::always_inline]] inline const T *findFirst(std::span<const T> items, Key T::*key, Key value) noexcept
{
    for (const T &item : items) {
        if (item.*key == value) {
            return &item;
        }
    }
    return nullptr;
}

} // namespace drivelink::hwcaps
