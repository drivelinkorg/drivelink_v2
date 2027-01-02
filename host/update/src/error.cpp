#include "drivelink/update/error.hpp"

#include <array>

namespace drivelink::update {
const char *codeName(Code code) noexcept
{
    static constexpr std::array names{"envelope", "newer",    "no_key",  "unknown_key", "old_key",
                                      "signature", "schema",  "channel", "sequence",    "content",
                                      "record",    "package", "image",   "address",     "network",
                                      "server",    "too_large", "wrong_file", "storage", "cancelled",
                                      "in_use",    "setup"};
    const auto i = static_cast<size_t>(code);
    return i < names.size() ? names[i] : "unknown";
}
} // namespace drivelink::update
