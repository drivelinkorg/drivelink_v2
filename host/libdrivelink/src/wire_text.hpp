#pragma once
#include "drivelink/error.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include <string>

namespace drivelink::detail
{
// A string of a device's reply: a u16 length and UTF-8 bytes (core.md, Encodings).
inline std::string readText(protocol::wire::Reader &r)
{
    const auto n = r.readU16Le();
    if (!r.ok() || n > r.remaining()) { throw Error(ErrorKind::Protocol, "malformed device response"); }
    std::string out;
    out.reserve(n);
    for (unsigned i = 0; i < n; ++i) { out += static_cast<char>(r.readU8()); }
    return out;
}
} // namespace drivelink::detail
