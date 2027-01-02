#include "drivelink/update/app_update.hpp"

#include <algorithm>

#include "app_setup.hpp"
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
} // namespace

std::optional<AppOffer> newestApp(const Index &index, const Installed &installed)
{
    const auto own = parseVersion(installed.app.version);
    for (const auto &version : index.versions) {
        const auto *const package = version.package(installed.app.system.name());
        auto candidate = candidateOf(version, installed.app.system.name());
        if (!candidate || candidate->withdrawn || package->downloads.size() != 1) {
            continue;
        }
        if (version.version == installed.app.version) {
            return std::nullopt;
        }
        const auto offered = parseVersion(version.version);
        const bool older = own && offered && compareVersions(*offered, *own) < 0;
        if (older && own->channel == index.channel) {
            return std::nullopt;
        }
        auto assessment = assessApp(installed, *candidate);
        if (assessment.verdict == Verdict::Refused) {
            continue;
        }
        return AppOffer{version.version, version.published, version.changelog, package->downloads.front(), std::move(assessment), older};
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

std::optional<AppCopy> ownAppCopy()
{
    const auto program = ownProgram();
    return program.empty() ? std::nullopt : readAppCopy(program.parent_path());
}

fs::path AppInstaller::log() const { return m_state / "app-setup.log"; }

void AppInstaller::install(const AppOffer &offer, const fs::path &setup, bool start_app, const CancelCheck &cancelled) const
{
    start(setup, &offer.setup, offer.version, false, start_app, cancelled);
}

void AppInstaller::goBack(bool start_app, const CancelCheck &cancelled) const
{
    if (m_copy.previous.empty()) {
        throw UpdateError(Code::Setup, "There is no version before this one to go back to.");
    }
    start(m_copy.setupOf(m_copy.previous), nullptr, m_copy.previous, true, start_app, cancelled);
}

void AppInstaller::start(const fs::path &setup, const Download *expected, const std::string &to, bool back, bool start_app,
                         const CancelCheck &cancelled) const
{
    makeFolder(m_state);
    const auto started = m_state / kStarted;
    writeText(started, Json{{"from", m_copy.version}, {"to", to}}.dump());
    try {
        runSetup({setup, expected, log(), m_copy.all_users, back, start_app}, cancelled);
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
    return result;
}
} // namespace drivelink::update
