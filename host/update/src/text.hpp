#pragma once
#include <string_view>

namespace drivelink::update {
// Whether `text` starts with the prefix, which is then taken away.
inline bool take(std::string_view &text, std::string_view prefix)
{
    if (!text.starts_with(prefix)) {
        return false;
    }
    text.remove_prefix(prefix.size());
    return true;
}
} // namespace drivelink::update
