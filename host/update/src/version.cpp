#include "drivelink/update/version.hpp"

#include <algorithm>

namespace drivelink::update {
namespace {

bool isDigit(char c) { return c >= '0' && c <= '9'; }

std::string takeNumber(std::string_view &text)
{
    const auto end = std::ranges::find_if_not(text, isDigit);
    std::string number(text.begin(), end);
    text.remove_prefix(number.size());
    return number;
}

bool take(std::string_view &text, std::string_view prefix)
{
    if (!text.starts_with(prefix)) {
        return false;
    }
    text.remove_prefix(prefix.size());
    return true;
}

// 0, or digits without a leading zero.
bool plain(const std::string &number) { return !number.empty() && (number == "0" || number.front() != '0'); }

std::strong_ordering compareNumbers(std::string_view a, std::string_view b)
{
    const auto strip = [](std::string_view &text) { text.remove_prefix(std::min(text.find_first_not_of('0'), text.size())); };
    strip(a);
    strip(b);
    return a.size() != b.size() ? a.size() <=> b.size() : a.compare(b) <=> 0;
}

bool isMainSuffix(std::string_view rest, std::string &count)
{
    if (!take(rest, "-main.")) {
        return false;
    }
    count = takeNumber(rest);
    return plain(count) && count != "0" && take(rest, "+g") && rest.size() == 7 &&
           std::ranges::all_of(rest, [](char c) { return isDigit(c) || (c >= 'a' && c <= 'f'); });
}

} // namespace

const char *channelName(Channel channel) noexcept
{
    switch (channel) {
    case Channel::Release: return "release";
    case Channel::Main: return "main";
    case Channel::Dev: break;
    }
    return "dev";
}

std::optional<Channel> channelFromName(std::string_view name) noexcept
{
    for (const auto channel : {Channel::Release, Channel::Main, Channel::Dev}) {
        if (name == channelName(channel)) {
            return channel;
        }
    }
    return std::nullopt;
}

bool Version::sameNumbers(const Version &other) const
{
    return compareNumbers(major, other.major) == 0 && compareNumbers(minor, other.minor) == 0 &&
           compareNumbers(patch, other.patch) == 0;
}

std::optional<Version> parseVersion(std::string_view text)
{
    Version version;
    bool all_plain = true;
    for (const auto part : {&Version::major, &Version::minor, &Version::patch}) {
        if (part != &Version::major && !take(text, ".")) {
            return std::nullopt;
        }
        version.*part = takeNumber(text);
        if ((version.*part).empty()) {
            return std::nullopt;
        }
        all_plain = all_plain && plain(version.*part);
    }
    std::string count;
    if (all_plain) {
        if (text.empty()) {
            version.channel = Channel::Release;
        } else if (isMainSuffix(text, count)) {
            version.channel = Channel::Main;
            version.main_count = count;
        }
    }
    return version;
}

bool sameNumbers(std::string_view a, std::string_view b)
{
    const auto left = parseVersion(a);
    const auto right = parseVersion(b);
    return left && right && left->sameNumbers(*right);
}

bool isOlder(std::string_view version, std::string_view than)
{
    const auto a = parseVersion(version);
    const auto b = parseVersion(than);
    return a && b && compareVersions(*a, *b) < 0;
}

Channel channelOf(std::string_view version)
{
    const auto parsed = parseVersion(version);
    return parsed ? parsed->channel : Channel::Dev;
}

std::strong_ordering compareVersions(const Version &a, const Version &b)
{
    for (const auto part : {&Version::major, &Version::minor, &Version::patch}) {
        if (const auto order = compareNumbers(a.*part, b.*part); order != 0) {
            return order;
        }
    }
    const bool main_a = a.channel == Channel::Main;
    const bool main_b = b.channel == Channel::Main;
    if (main_a != main_b) {
        return main_a ? std::strong_ordering::less : std::strong_ordering::greater;
    }
    return main_a ? compareNumbers(a.main_count, b.main_count) : std::strong_ordering::equal;
}
} // namespace drivelink::update
