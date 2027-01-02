#include "drivelink/update/app_update.hpp"

#include <algorithm>
#include <numeric>

#include "app_setup.hpp"
#include "debian.hpp"
#include "drivelink/update/error.hpp"
#include "files.hpp"
#include "json.hpp"

namespace drivelink::update {
namespace fs = std::filesystem;
namespace {
constexpr size_t kMaxStateBytes = 4096;
constexpr const char *kStarted = "app-update.json";

// `text` becomes part of a path, so it is a version and nothing else.
bool isVersion(std::string_view text)
{
    return text.size() <= 64 && parseVersion(text) && text.find("..") == text.npos &&
           std::ranges::all_of(text, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '+' || c == '-';
           });
}

// The value of `key=` in the ini file that the setup writes; it has one section.
std::string valueOf(std::string_view ini, std::string_view key)
{
    while (!ini.empty()) {
        const auto end = ini.find('\n');
        auto line = ini.substr(0, end);
        ini.remove_prefix(end == ini.npos ? ini.size() : end + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line.size() > key.size() && line.starts_with(key) && line[key.size()] == '=') {
            return std::string(line.substr(key.size() + 1));
        }
    }
    return {};
}

// What to download of a version; nothing when it has no files for this system or lacks a package that is installed.
std::optional<AppOffer> offerOf(const IndexVersion &version, const System &system, const std::vector<std::string> &packages)
{
    AppOffer offer{version.version, version.published, version.changelog, {}, {}, {}};
    const auto *const release = system.os == "ubuntu" ? debian::releaseNamed(system.release) : nullptr;
    if (!release) {
        const auto *const package = version.package(system.name());
        if (!package || package->downloads.size() != 1) {
            return std::nullopt;
        }
        offer.files = package->downloads;
        return offer;
    }
    const auto files = debian::filesOf(version, *release);
    for (const auto &name : packages) {
        const auto *const file = debian::findFile(files, name);
        if (!file) {
            return std::nullopt;
        }
        offer.files.push_back(file->download);
    }
    for (const auto &file : files) {
        if (std::ranges::find(packages, file.package) == packages.end()) {
            (packages.empty() && !debian::isRosPackage(file.package) ? offer.files : offer.more).push_back(file.download);
        }
    }
    return offer;
}
} // namespace

uint64_t AppOffer::size() const
{
    return std::accumulate(files.begin(), files.end(), uint64_t{0}, [](uint64_t sum, const Download &file) { return sum + file.size; });
}

std::optional<AppOffer> newestApp(const Index &index, const Installed &installed, const std::vector<std::string> &packages)
{
    const auto own = parseVersion(installed.app.version);
    for (const auto &version : index.versions) {
        auto candidate = candidateOf(version, installed.app.system.name());
        auto offer = offerOf(version, installed.app.system, packages);
        if (!candidate || candidate->withdrawn || !offer) {
            continue;
        }
        if (version.version == installed.app.version) {
            return std::nullopt;
        }
        const auto offered = parseVersion(version.version);
        offer->older = own && offered && compareVersions(*offered, *own) < 0;
        if (offer->older && own->channel == index.channel) {
            return std::nullopt;
        }
        offer->assessment = assessApp(installed, *candidate);
        if (offer->assessment.verdict == Verdict::Refused) {
            continue;
        }
        return offer;
    }
    return std::nullopt;
}

fs::path AppCopy::setupOf(const std::string &kept_version) const
{
    return folder / "setup" / ("DriveLink-" + kept_version + "-setup.exe");
}

std::optional<AppCopy> readAppCopy(const fs::path &folder)
{
    const auto text = readText(folder / "setup" / "kept.ini", kMaxStateBytes);
    if (!text) {
        return std::nullopt;
    }
    AppCopy copy{folder, valueOf(*text, "current"), valueOf(*text, "previous"), valueOf(*text, "left"),
                 valueOf(*text, "scope") == "all"};
    if (!isVersion(copy.version)) {
        return std::nullopt;
    }
    std::error_code error;
    if (!isVersion(copy.previous) || !fs::is_regular_file(copy.setupOf(copy.previous), error)) {
        copy.previous.clear();
    }
    return copy;
}

AppInstaller::AppInstaller(AppCopy copy, Folders folders, Source source)
    : m_copy(std::move(copy)), m_folders(std::move(folders)), m_source(std::move(source)),
      m_cache(m_folders.cache, CacheOptions{.http = m_source.http, .free_space = {}})
{
}

fs::path AppInstaller::log() const { return m_copy.packages.empty() ? m_folders.state / "app-setup.log" : fs::path(kAptLog); }

// `find` gives the place of a file, or nothing to stop. What a package needs is known only when it is here.
std::optional<std::vector<AppFile>> AppInstaller::collect(
    const AppOffer &offer, const std::function<std::optional<fs::path>(const Download &, uint64_t before, uint64_t size)> &find) const
{
    auto wanted = offer.files;
    auto size = offer.size();
    uint64_t before = 0;
    std::vector<AppFile> files;
    for (size_t i = 0; i < wanted.size(); ++i) {
        const auto download = wanted[i];
        const auto path = find(download, before, size);
        if (!path) {
            return std::nullopt;
        }
        before += download.size;
        files.push_back({download, *path});
        for (const auto &name : offer.more.empty() ? std::vector<std::string>() : neededBy(*path)) {
            const auto isNamed = [&name](const Download &file) { return file.name.starts_with(name + "_"); };
            const auto more = std::ranges::find_if(offer.more, isNamed);
            if (more != offer.more.end() && std::ranges::none_of(wanted, isNamed)) {
                size += more->size;
                wanted.push_back(*more);
            }
        }
    }
    return files;
}

std::vector<AppFile> AppInstaller::fetch(const AppOffer &offer, const DownloadProgress &progress, const CancelCheck &cancelled) const
{
    return collect(offer, [&](const Download &download, uint64_t before, uint64_t size) {
               return std::optional(m_cache.fetch(m_source.at(download), [&](uint64_t done, uint64_t /*of_this*/) {
                   if (progress) {
                       progress(before + done, size);
                   }
               }, cancelled));
           }).value_or(std::vector<AppFile>());
}

bool AppInstaller::fetched(const AppOffer &offer, const CancelCheck &cancelled) const
{
    return collect(offer, [&](const Download &download, uint64_t /*before*/, uint64_t /*size*/) {
               return m_cache.find(download, cancelled);
           }).has_value();
}

AppRun AppInstaller::install(const AppOffer &offer, const std::vector<AppFile> &files, bool start_app, const CancelCheck &cancelled) const
{
    return start(files, offer.version, false, start_app, cancelled);
}

AppRun AppInstaller::goBack(bool start_app, const CancelCheck &cancelled) const
{
    if (m_copy.previous.empty()) {
        throw UpdateError(Code::Setup, "There is no version before this one to go back to.");
    }
    if (m_copy.packages.empty()) {
        return start({{{}, m_copy.setupOf(m_copy.previous)}}, m_copy.previous, true, start_app, cancelled);
    }
    const auto channel = channelOf(m_copy.previous);
    const auto index = ChannelStore(m_folders.state, m_source.keys, m_source.http).refresh(channel, m_source.address(channel), cancelled);
    const auto *const version = index.version(m_copy.previous);
    const auto system = appSystem();
    const auto offer = version && system ? offerOf(*version, *system, m_copy.packages) : std::nullopt;
    if (!offer) {
        throw UpdateError(Code::NoVersion, "DriveLink " + m_copy.previous + " isn't published any more");
    }
    if (version->withdrawn) {
        throw UpdateError(Code::Refused, "DriveLink " + m_copy.previous + " was withdrawn: " + *version->withdrawn);
    }
    return start(fetch(*offer, {}, cancelled), m_copy.previous, true, start_app, cancelled);
}

AppRun AppInstaller::start(const std::vector<AppFile> &files, const std::string &to, bool back, bool start_app, const CancelCheck &cancelled) const
{
    makeFolder(m_folders.state);
    const auto started = m_folders.state / kStarted;
    const auto index = m_copy.packages.empty() ? std::string() : ChannelStore(m_folders.state, m_source.keys).file(channelOf(to));
    writeText(started, Json{{"from", m_copy.version}, {"to", to}}.dump());
    try {
        const auto run = runSetup({files, !back, to, index, m_source.helper, m_source.terminal, log(), m_copy.all_users, back, start_app}, cancelled);
        if (run.restart_agent) {
            writeText(started, Json{{"from", m_copy.version}, {"to", to}, {"restart_agent", true}}.dump());
        }
        return run;
    } catch (...) {
        std::error_code ignored;
        fs::remove(started, ignored);
        throw;
    }
}

std::optional<AppUpdateResult> AppInstaller::takeResult(const fs::path &state, const std::string &running)
{
    const auto started = state / kStarted;
    const auto text = readText(started, kMaxStateBytes);
    if (!text) {
        return std::nullopt;
    }
    std::error_code ignored;
    fs::remove(started, ignored);
    const auto json = parseJson(*text);
    if (!json || !json->is_object() || !json->contains("from") || !json->contains("to") || !(*json)["from"].is_string() ||
        !(*json)["to"].is_string()) {
        return std::nullopt;
    }
    AppUpdateResult result{(*json)["from"], (*json)["to"]};
    result.done = result.to == running;
    result.restart_agent = result.done && json->contains("restart_agent");
    return result;
}
} // namespace drivelink::update
