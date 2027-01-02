#include "debian.hpp"

#include <algorithm>
#include <array>
#include <charconv>

#include "drivelink/update/version.hpp"

namespace drivelink::update::debian {
namespace {
constexpr std::array kReleases{Release{"24.04", "noble"}, Release{"26.04", "resolute"}};
#if defined(__aarch64__)
constexpr const char *kArch = "arm64";
#else
constexpr const char *kArch = "amd64";
#endif
constexpr std::string_view kSuffix = "~ubuntu";
// Where the source is, and where it was before the repository moved.
constexpr std::array<std::string_view, 2> kAddresses{"drivelinkorg.github.io/drivelink_v2", "taruntom1.github.io/drivelink_v2"};

std::string_view trimmed(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t\r");
    if (first == text.npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

// Calls `take` with each part between separators.
template <typename Take> void split(std::string_view text, char separator, const Take &take)
{
    while (!text.empty()) {
        const auto end = text.find(separator);
        take(text.substr(0, end));
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
    }
}

bool isWord(std::string_view text)
{
    return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= 'a' && c <= 'z'; });
}
// Words with a hyphen between them, and at least one.
bool areWords(std::string_view text)
{
    bool good = !text.empty() && text.back() != '-';
    split(text, '-', [&good](std::string_view word) { good = good && isWord(word); });
    return good;
}
bool isOwn(std::string_view text)
{
    constexpr std::string_view own = "drivelink";
    return text == own || (text.starts_with(own) && text.size() > own.size() && text[own.size()] == '-' &&
                           areWords(text.substr(own.size() + 1)));
}

std::string lower(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return out;
}

using Fields = std::vector<std::pair<std::string, std::string>>;
// The stanzas of a deb822 file; nothing for a text that isn't one.
std::optional<std::vector<Fields>> stanzasOf(std::string_view text)
{
    std::vector<Fields> stanzas;
    bool good = true, open = false;
    split(text, '\n', [&](std::string_view line) {
        if (trimmed(line).empty()) {
            open = false;
        } else if (line.front() == '#') {
            return;
        } else if (line.front() == ' ' || line.front() == '\t') {
            good = good && open;
            if (open) {
                stanzas.back().back().second += " " + std::string(trimmed(line));
            }
        } else if (const auto colon = line.find(':'); colon == line.npos) {
            good = false;
        } else {
            if (!open) {
                stanzas.emplace_back();
                open = true;
            }
            stanzas.back().emplace_back(lower(line.substr(0, colon)), trimmed(line.substr(colon + 1)));
        }
    });
    return good ? std::optional(std::move(stanzas)) : std::nullopt;
}
std::string field(const Fields &stanza, std::string_view name)
{
    const auto found = std::ranges::find(stanza, name, &Fields::value_type::first);
    return found == stanza.end() ? std::string() : found->second;
}
bool isOff(const Fields &stanza)
{
    const auto value = lower(field(stanza, "enabled"));
    return value == "no" || value == "false" || value == "0" || value == "off" || value == "without" || value == "disable";
}
bool hasAddress(std::string_view text)
{
    return std::ranges::any_of(kAddresses, [&](std::string_view address) { return text.find(address) != text.npos; });
}
bool isAddress(std::string_view text)
{
    if (!text.starts_with("https://")) {
        return false;
    }
    text.remove_prefix(8);
    while (text.ends_with('/')) {
        text.remove_suffix(1);
    }
    return std::ranges::find(kAddresses, text) != kAddresses.end();
}
std::optional<Channel> channelOfSuite(std::string_view suite)
{
    for (const auto &release : kReleases) {
        if (suite == release.codename) {
            return Channel::Release;
        }
        if (suite == std::string(release.codename) + "-main") {
            return Channel::Main;
        }
    }
    return std::nullopt;
}

int hexDigit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
} // namespace

const Release *releaseNamed(std::string_view version)
{
    const auto *const found = std::ranges::find(kReleases, version, &Release::version);
    return found == kReleases.end() ? nullptr : found;
}

const Release *releaseOf(std::string_view os_release)
{
    std::string_view id, version;
    split(os_release, '\n', [&](std::string_view line) {
        const auto equals = line.find('=');
        if (equals == line.npos) {
            return;
        }
        auto value = trimmed(line.substr(equals + 1));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front()) {
            value = value.substr(1, value.size() - 2);
        }
        const auto key = line.substr(0, equals);
        id = key == "ID" ? value : id;
        version = key == "VERSION_ID" ? value : version;
    });
    return id == "ubuntu" ? releaseNamed(version) : nullptr;
}

System systemOf(const Release &release) { return {"ubuntu", release.version, kArch}; }

std::string packageVersion(std::string_view version, const Release &release)
{
    std::string text(version);
    std::ranges::replace(text, '-', '~');
    return text.append(kSuffix).append(release.version);
}

std::string appVersion(std::string_view package_version)
{
    std::string text(package_version.substr(0, package_version.rfind(kSuffix)));
    if (const auto main = text.find("~main."); main != text.npos) {
        text[main] = '-';
    }
    return channelOf(text) == Channel::Dev ? std::string() : text;
}

bool isRosPackage(std::string_view name)
{
    if (!name.starts_with("ros-")) {
        return false;
    }
    name.remove_prefix(4);
    const auto hyphen = name.find('-');
    return hyphen != name.npos && isWord(name.substr(0, hyphen)) && isOwn(name.substr(hyphen + 1));
}

bool isPackage(std::string_view name) { return isOwn(name) || isRosPackage(name); }

std::vector<std::string> queryCommand()
{
    return {"/usr/bin/dpkg-query", "-W", "-f", "${Package}\\t${Version}\\t${Architecture}\\t${db:Status-Abbrev}\\n", "drivelink*", "ros-*-drivelink*"};
}

std::vector<Package> parsePackages(std::string_view output)
{
    std::vector<Package> packages;
    split(output, '\n', [&packages](std::string_view line) {
        std::vector<std::string> parts;
        split(line, '\t', [&parts](std::string_view part) { parts.emplace_back(part); });
        // The second letter of the state: n is not installed, c is removed with its configuration left.
        if (parts.size() == 4 && isPackage(parts[0]) && parts[3].size() >= 2 && parts[3][1] != 'n' && parts[3][1] != 'c') {
            packages.push_back({parts[0], parts[1], parts[2]});
        }
    });
    return packages;
}

std::vector<std::string> ownDepends(std::string_view depends)
{
    std::vector<std::string> names;
    split(depends, ',', [&names](std::string_view item) {
        item = trimmed(item);
        const auto name = item.substr(0, item.find_first_of(" (:|"));
        if (isPackage(name) && std::ranges::find(names, name) == names.end()) {
            names.emplace_back(name);
        }
    });
    return names;
}

std::vector<File> filesOf(const IndexVersion &version, const Release &release)
{
    const auto system = systemOf(release);
    const auto end = "_" + packageVersion(version.version, release) + "_" + system.arch + ".deb";
    std::vector<File> files;
    const auto add = [&](const Download &download) {
        if (download.name.ends_with(end)) {
            auto name = download.name.substr(0, download.name.size() - end.size());
            if (isPackage(name) && !findFile(files, name)) {
                files.push_back({std::move(name), download});
            }
        }
    };
    if (const auto *const package = version.package(system.name()); package && package->record) {
        std::ranges::for_each(package->downloads, add);
    }
    std::ranges::for_each(version.ros, add);
    return files;
}

const File *findFile(const std::vector<File> &files, std::string_view package)
{
    const auto found = std::ranges::find(files, package, &File::package);
    return found == files.end() ? nullptr : &*found;
}

const char *keyringName(Channel channel)
{
    return channel == Channel::Main ? "drivelink-main-archive-keyring.asc" : "drivelink-archive-keyring.asc";
}

SourceFile readSource(std::string_view text)
{
    const auto stanzas = stanzasOf(text);
    if (!stanzas) {
        return {};
    }
    SourceFile file{true, std::nullopt};
    int used = 0;
    for (const auto &stanza : *stanzas) {
        const auto known = [](const auto &entry) {
            constexpr std::array<std::string_view, 7> names{"types", "uris", "suites", "components", "signed-by", "enabled", "architectures"};
            return std::ranges::find(names, entry.first) != names.end();
        };
        if (!std::ranges::all_of(stanza, known) || !isAddress(field(stanza, "uris"))) {
            return {};
        }
        if (!isOff(stanza)) {
            file.channel = ++used == 1 ? channelOfSuite(field(stanza, "suites")) : std::nullopt;
        }
    }
    return file;
}

bool namesUs(std::string_view file_name, std::string_view text)
{
    if (file_name.ends_with(".sources")) {
        if (const auto stanzas = stanzasOf(text)) {
            return std::ranges::any_of(*stanzas, [](const Fields &stanza) { return !isOff(stanza) && hasAddress(field(stanza, "uris")); });
        }
        return hasAddress(text);
    }
    bool found = false;
    if (file_name.ends_with(".list")) {
        split(text, '\n', [&found](std::string_view line) { found = found || (trimmed(line).starts_with("deb") && hasAddress(line.substr(0, line.find('#')))); });
    }
    return found;
}

std::string sourceText(Channel channel, const Release &release, std::string_view address, std::string_view keyring)
{
    std::string text = "Types: deb\nURIs: ";
    text.append(address).append("\nSuites: ").append(release.codename).append(channel == Channel::Main ? "-main" : "");
    return text.append("\nComponents: main\nSigned-By: ").append(keyring).append("\n");
}

std::string blockText(std::string_view package_version)
{
    std::string text = "# Written by DriveLink when it went back from this version. Its next update removes this file.\n"
                       "Package: drivelink* ros-*-drivelink*\nPin: version ";
    return text.append(package_version).append("\nPin-Priority: -1\n");
}

std::string frameLine(const Frame &frame)
{
    if (frame.kind == Frame::Kind::End) {
        return "end\n";
    }
    std::string text = "index ";
    if (frame.kind == Frame::Kind::File) {
        text = "file ";
        for (const auto byte : frame.sha256) {
            constexpr std::string_view digits = "0123456789abcdef";
            text += digits[byte >> 4U];
            text += digits[byte & 15U];
        }
        text += ' ';
    }
    return text + std::to_string(frame.size) + "\n";
}

std::optional<Frame> parseFrame(std::string_view line)
{
    Frame frame;
    if (line == "end") {
        return frame;
    }
    if (line.starts_with("index ")) {
        frame.kind = Frame::Kind::Index;
        line.remove_prefix(6);
    } else if (line.starts_with("file ") && line.size() > 5 + 2 * frame.sha256.size() && line[5 + 2 * frame.sha256.size()] == ' ') {
        frame.kind = Frame::Kind::File;
        for (size_t i = 0; i < frame.sha256.size(); ++i) {
            const int high = hexDigit(line[5 + 2 * i]), low = hexDigit(line[6 + 2 * i]);
            if (high < 0 || low < 0) {
                return std::nullopt;
            }
            frame.sha256[i] = static_cast<uint8_t>(high * 16 + low);
        }
        line.remove_prefix(6 + 2 * frame.sha256.size());
    } else {
        return std::nullopt;
    }
    const auto *const end = line.data() + line.size();
    const auto [stop, error] = std::from_chars(line.data(), end, frame.size);
    return error == std::errc() && stop == end ? std::optional(frame) : std::nullopt;
}
} // namespace drivelink::update::debian
