#pragma once
#include "debian.hpp"
#include "drivelink/update/channel.hpp"
#include "process.hpp"
#include <filesystem>
#include <functional>
#include <map>
#include <span>

// What the helper does as administrator on Ubuntu (README.md, "On Ubuntu"). The app that calls it isn't trusted: the
// signature and every hash are checked here.
namespace drivelink::update {
struct SystemPlaces
{
    std::filesystem::path apt = "/etc/apt";
    std::filesystem::path state = "/var/lib/drivelink/update"; // also of drivelink-cli's postinst and postrm
    std::filesystem::path os_release = "/etc/os-release";
    std::filesystem::path log = "/var/log/drivelink-update.log"; // what apt said, of the last run
};
// The version before, as its package version, and the version that the user went back from.
inline constexpr const char *kPreviousFile = "previous", *kLeftFile = "left";

struct SystemSource
{
    Keys keys = builtInKeys();
    std::string address = debian::kAptAddress; // of the apt repository
    std::string release_key, main_key;         // its public keys
};

// A file that would be read by apt besides ours and has DriveLink's source too, or one of ours with something else in it.
// Empty when the source can be set.
std::filesystem::path sourceInTheWay(const std::filesystem::path &apt);
debian::SourceFile currentSource(const std::filesystem::path &apt);

class SystemUpdate
{
  public:
    using Run = std::function<ProgramResult(const std::vector<std::string> &arguments, const std::filesystem::path &log)>;
    // Fills the buffer as far as it can and returns the count; 0 at the end.
    using Read = std::function<size_t(std::span<char>)>;
    struct Steps
    {
        std::function<void()> ready{};   // it may be sent now
        std::function<void()> install{}; // everything is there and right; from here on it goes to its end
    };
    SystemUpdate(SystemPlaces places, SystemSource source, Run run = runProgram)
        : m_places(std::move(places)), m_source(std::move(source)), m_run(std::move(run)) {}

    // Returns whether the agent still runs the version before. Throws UpdateError; then everything is as before, unless the
    // message says otherwise.
    bool install(const std::string &version, const Read &read, const Steps &steps);
    // Sets DriveLink's apt source alone.
    void setSource(Channel channel);

  private:
    struct Changes;
    struct Received
    {
        IndexVersion version;
        std::vector<std::pair<std::string, std::filesystem::path>> files; // by package
    };
    const debian::Release &release() const;
    std::vector<debian::Package> installed() const;
    Received receive(const std::string &version, const std::vector<debian::Package> &installed, const Read &read,
                     const std::filesystem::path &folder) const;
    std::filesystem::path receiveFile(const Read &read, const debian::File &file, const std::filesystem::path &folder) const;
    void needAll(const Received &received, const std::vector<debian::Package> &installed) const;
    void writeSource(Channel channel, Changes &changes) const;
    void refreshLists() const;
    void runApt(const Received &received) const;
    std::string logEnd() const;

    SystemPlaces m_places;
    SystemSource m_source;
    Run m_run;
};
} // namespace drivelink::update
