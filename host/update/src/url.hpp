#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace drivelink::update {
// An address that we download from.
struct Url
{
    bool https = true;
    std::string host; // without the brackets of an IPv6 address
    uint16_t port = 443;
    std::string target; // path and query, beginning with /

    bool thisPc() const { return host == "127.0.0.1" || host == "::1"; }
    std::string origin() const; // scheme, host and port
    std::string text() const { return origin() + target; }
};
// Throws UpdateError(Address) for anything but https://host[:port]/..., also for one with a user name.
// Plain http is good only for this PC, and only with `plain_to_this_pc`.
Url parseUrl(std::string_view text, bool plain_to_this_pc);
// Where a redirect from `from` leads: an absolute address, or a path of the same server.
Url redirected(const Url &from, std::string_view location, bool plain_to_this_pc);
} // namespace drivelink::update
