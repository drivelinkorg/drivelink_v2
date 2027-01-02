#pragma once
#include "drivelink/update/cache.hpp"
#include "drivelink/update/channel.hpp"
#include "drivelink/update/compatibility.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// Updates of DriveLink itself (distribution/design.md, §14). On Windows the setup does the work (host/gui/installer/README.md),
// on Ubuntu a helper that runs apt as administrator (README.md, "On Ubuntu").
namespace drivelink::update {

// What updates of DriveLink itself install here. Nothing on a system that has none.
std::optional<System> appSystem();

// A version that can be installed instead of the running one.
struct AppOffer
{
    std::string version, published, changelog;
    std::vector<Download> files; // Windows: the setup. Ubuntu: one package for each that is installed
    std::vector<Download> more;  // Ubuntu: the version's other packages, because one of `files` may need one
    Assessment assessment;       // never Refused
    bool older = false;          // going to another channel can mean an older version
    uint64_t size() const;       // of `files`
};
// The newest version of an index for this system, unless it is installed. An older one only from another channel than
// the installed version's. Nothing when there is none. `packages` is AppCopy::packages; without any, all are offered.
std::optional<AppOffer> newestApp(const Index &index, const Installed &installed, const std::vector<std::string> &packages = {});

// A copy of DriveLink that can update itself. On Windows its setup installed it, as {app}\setup\kept.ini describes it; on
// Ubuntu dpkg and the helper's folder do.
struct AppCopy
{
    std::filesystem::path folder;
    std::string version;
    std::string previous; // what goBack() installs; empty when there is none
    std::string left;     // the version that the user went back from: don't offer it unasked
    bool all_users = false;
    std::vector<std::string> packages{}; // Ubuntu: the installed packages of DriveLink

    std::filesystem::path setupOf(const std::string &kept_version) const;
};
// Nothing for a copy that no setup of this kind installed, such as a build folder.
std::optional<AppCopy> readAppCopy(const std::filesystem::path &folder);
// The one this program belongs to. Nothing for a copy that can't update itself.
std::optional<AppCopy> ownAppCopy();

// What the last update that this library started did.
struct AppUpdateResult
{
    std::string from, to;
    bool done = false; // `to` is the running version
    bool restart_agent = false; // as in AppRun
};

struct AppFile
{
    Download download;
    std::filesystem::path path;
};
struct AppRun
{
    bool done = false; // it is installed, and this program only has to start again. Otherwise a setup waits for its end
    bool restart_agent = false; // the agent runs on with the version before, because a restart disarms every device
};

class AppInstaller
{
  public:
    explicit AppInstaller(AppCopy copy, Folders folders = userFolders(), Source source = {});
    const AppCopy &copy() const { return m_copy; }

    // The files of an offer, downloaded where needed and checked. Throws as Cache::fetch().
    std::vector<AppFile> fetch(const AppOffer &offer, const DownloadProgress &progress = {}, const CancelCheck &cancelled = {}) const;
    bool fetched(const AppOffer &offer, const CancelCheck &cancelled = {}) const; // whether all of them are here

    // Installs files from the cache, after checking their bytes again. Throws UpdateError: WrongFile, InUse, Setup, Denied,
    // Apt, AptSource or Cancelled; then the caller goes on with the version it is.
    // Windows: nobody can change the setup from then on. Returns when it runs, after the administrator prompt of an all-users
    // copy. Then the caller ends within a minute: the setup waits for that, and opens the app afterwards if `start_app`.
    // It can't be cancelled while the prompt is open, but when the program ends then, the setup ends too.
    // Ubuntu: returns when the packages are installed. It can be cancelled until the helper has all files.
    AppRun install(const AppOffer &offer, const std::vector<AppFile> &files, bool start_app, const CancelCheck &cancelled = {}) const;
    // The same with the version before: on Windows its kept setup, on Ubuntu its packages, downloaded again.
    AppRun goBack(bool start_app, const CancelCheck &cancelled = {}) const;

    std::filesystem::path log() const; // of the last setup, or of the helper's apt
    // Once, at the next start of the app: what the last update did.
    static std::optional<AppUpdateResult> takeResult(const std::filesystem::path &state, const std::string &running);

  private:
    std::optional<std::vector<AppFile>> collect(const AppOffer &offer,
                                                const std::function<std::optional<std::filesystem::path>(const Download &, uint64_t before, uint64_t size)> &find) const;
    AppRun start(const std::vector<AppFile> &files, const std::string &to, bool back, bool start_app, const CancelCheck &cancelled) const;

    AppCopy m_copy;
    Folders m_folders;
    Source m_source;
    Cache m_cache;
};

// DriveLink's own source for apt, on Ubuntu. Every installation sets it to the channel of its version
// (distribution/D-DU10b-4).
struct AptSource
{
    std::optional<Channel> channel; // the one that apt uses
    std::string in_the_way;         // the file why it can't be set; empty when it can
};
std::optional<AptSource> aptSource(); // nothing where apt doesn't update this copy
void setAptSource(Channel channel, const Source &source = {}, const CancelCheck &cancelled = {});

// Held by every window of the app, so that no setup replaces its files. Without a window of its own, a program
// asks with `anyOpen()`. On Ubuntu a running program keeps its files, and no window is in the way.
class AppWindowMark
{
  public:
    AppWindowMark();
    ~AppWindowMark();
    AppWindowMark(const AppWindowMark &) = delete;
    AppWindowMark &operator=(const AppWindowMark &) = delete;
    bool othersOpen(); // besides this one
    static bool anyOpen();

  private:
    void *m_mutex = nullptr;
};
} // namespace drivelink::update
