#pragma once
#include "drivelink/update/cache.hpp"
#include "drivelink/update/compatibility.hpp"
#include <filesystem>
#include <optional>
#include <string>

// Updates of DriveLink itself (distribution/design.md, §14). On Windows the setup does the work: see
// host/gui/installer/README.md. Nothing installs on Ubuntu before DU10b.
namespace drivelink::update {

// What updates of DriveLink itself install here. Nothing where the system's own package manager does it.
std::optional<System> appSystem();

// A version that can be installed instead of the running one.
struct AppOffer
{
    std::string version, published, changelog;
    Download setup;
    Assessment assessment; // never Refused
    bool older = false;    // going to another channel can mean an older version
};
// The newest version of an index for this system, unless it is installed. An older one only from another channel than
// the installed version's. Nothing when there is none.
std::optional<AppOffer> newestApp(const Index &index, const Installed &installed);

// A copy of DriveLink that its setup installed, as {app}\setup\kept.ini describes it.
struct AppCopy
{
    std::filesystem::path folder;
    std::string version;
    std::string previous; // what goBack() installs; empty when nothing is kept
    std::string left;     // the version that the user went back from: don't offer it unasked
    bool all_users = false;

    std::filesystem::path setupOf(const std::string &kept_version) const;
};
// Nothing for a copy that no setup of this kind installed, such as a build folder.
std::optional<AppCopy> readAppCopy(const std::filesystem::path &folder);
// The one this program belongs to. Nothing on a system where the app can't update itself.
std::optional<AppCopy> ownAppCopy();

// What the last update that this library started did.
struct AppUpdateResult
{
    std::string from, to;
    bool done = false; // `to` is the running version
};

class AppInstaller
{
  public:
    // `state` is userFolders().state.
    AppInstaller(AppCopy copy, std::filesystem::path state) : m_copy(std::move(copy)), m_state(std::move(state)) {}
    const AppCopy &copy() const { return m_copy; }

    // Starts a setup from the cache, after checking its bytes again. Nobody can change the file from then on. Returns
    // when the setup runs, after the administrator prompt of an all-users copy. Then the caller ends within a
    // minute: the setup waits for that, and opens the app afterwards if `start_app`. Throws UpdateError: WrongFile,
    // InUse, Setup or Cancelled; then nothing has changed and the caller goes on. It can't be cancelled while the
    // prompt is open, but when the program ends then, the setup ends too.
    void install(const AppOffer &offer, const std::filesystem::path &setup, bool start_app,
                 const CancelCheck &cancelled = {}) const;
    // The same with the kept setup of the version before.
    void goBack(bool start_app, const CancelCheck &cancelled = {}) const;

    std::filesystem::path log() const; // of the last setup
    // Once, at the start of the app or the next command: what the last update did.
    static std::optional<AppUpdateResult> takeResult(const std::filesystem::path &state, const std::string &running);

  private:
    void start(const std::filesystem::path &setup, const Download *expected, const std::string &to, bool back,
               bool start_app, const CancelCheck &cancelled) const;

    AppCopy m_copy;
    std::filesystem::path m_state;
};

// Held by every window of the app, so that no setup replaces its files. Without a window of its own, a program
// asks with `anyOpen()`.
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
