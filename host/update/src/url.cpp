#include "url.hpp"

#include <algorithm>
#include <charconv>

#include "drivelink/update/error.hpp"

namespace drivelink::update {
namespace {
[[noreturn]] void refuse(std::string_view text, const char *why)
{
    throw UpdateError(Code::Address, "can't download from " + std::string(text.substr(0, 200)) + ": " + why);
}
} // namespace

std::string Url::origin() const
{
    const bool six = host.find(':') != std::string::npos;
    return std::string(https ? "https://" : "http://") + (six ? "[" + host + "]" : host) + ":" + std::to_string(port);
}

Url parseUrl(std::string_view text, bool plain_to_this_pc)
{
    if (!std::ranges::all_of(text, [](char c) { return c > ' ' && c <= '~' && c != '\\'; })) {
        refuse("the given address", "it has characters that don't belong in one");
    }
    Url url;
    auto rest = text;
    if (rest.starts_with("https://")) {
        rest.remove_prefix(8);
    } else if (rest.starts_with("http://")) {
        rest.remove_prefix(7);
        url.https = false;
        url.port = 80;
    } else {
        refuse(text, "not an https address");
    }
    rest = rest.substr(0, rest.find('#'));
    const auto end = std::min(rest.find_first_of("/?"), rest.size());
    auto authority = rest.substr(0, end);
    url.target = rest.substr(end);
    if (!url.target.starts_with('/')) {
        url.target.insert(0, "/");
    }
    if (authority.find('@') != std::string_view::npos) {
        refuse(text, "it has a user name");
    }
    if (authority.starts_with('[')) {
        const auto close = authority.find(']');
        if (close == std::string_view::npos) {
            refuse(text, "the host is wrong");
        }
        url.host = authority.substr(1, close - 1);
        authority.remove_prefix(close + 1);
    } else {
        const auto colon = std::min(authority.find(':'), authority.size());
        url.host = authority.substr(0, colon);
        authority.remove_prefix(colon);
    }
    if (url.host.empty()) {
        refuse(text, "it has no host");
    }
    if (!authority.empty()) {
        const auto port = authority.substr(1);
        const auto [at, error] = std::from_chars(port.data(), port.data() + port.size(), url.port);
        if (authority[0] != ':' || error != std::errc{} || at != port.data() + port.size() || url.port == 0) {
            refuse(text, "the port is wrong");
        }
    }
    if (!url.https && !(plain_to_this_pc && url.thisPc())) {
        refuse(text, "not an https address");
    }
    return url;
}

Url redirected(const Url &from, std::string_view location, bool plain_to_this_pc)
{
    if (location.starts_with('/') && !location.starts_with("//")) {
        return parseUrl(from.origin() + std::string(location), plain_to_this_pc);
    }
    return parseUrl(location, plain_to_this_pc);
}
} // namespace drivelink::update
