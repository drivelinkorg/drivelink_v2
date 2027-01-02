#pragma once
#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace drivelink::update {
enum class Channel
{
    Release,
    Main,
    Dev // any other build; never in an index
};
const char *channelName(Channel channel) noexcept;
std::optional<Channel> channelFromName(std::string_view name) noexcept;

// A full version, as tools/version.py makes them: `0.3.3`, `0.3.3-main.2982+g1234567` or
// `0.3.2+g1234567[.dirty]`. The numbers stay text, so that no length can overflow them.
struct Version
{
    std::string major, minor, patch;
    std::string main_count; // empty unless it is of the Main channel
    Channel channel = Channel::Dev;

    // The same MAJOR.MINOR.PATCH, which is all that the aux link compares.
    bool sameNumbers(const Version &other) const;
};
// Nothing for a text that doesn't begin with MAJOR.MINOR.PATCH.
std::optional<Version> parseVersion(std::string_view text);
// Version::sameNumbers() for two texts. False when one is no version.
bool sameNumbers(std::string_view a, std::string_view b);
// By compareVersions(). False when one is no version.
bool isOlder(std::string_view version, std::string_view than);
// The channel of a full version; Dev for anything that is neither a release nor a Main build.
Channel channelOf(std::string_view version);
// 0.3.2 < 0.3.3-main.2975 < 0.3.3-main.2982 < 0.3.3. A dev build counts as the release it names.
std::strong_ordering compareVersions(const Version &a, const Version &b);
} // namespace drivelink::update
