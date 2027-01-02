#include "system_update.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <unistd.h>

#include "drivelink/update/error.hpp"
#include "drivelink/update/version.hpp"
#include "files.hpp"

namespace drivelink::update {
namespace fs = std::filesystem;
namespace {
constexpr size_t kMaxTextBytes = size_t{1024} * 1024;
constexpr const char *kAptGet = "/usr/bin/apt-get";
constexpr const char *kSourceFile = "drivelink.sources";
constexpr const char *kBlockFile = "drivelink-version-left";

std::string firstLine(const fs::path &path)
{
    const auto text = readText(path, 256).value_or("");
    return text.substr(0, text.find('\n'));
}

void removeFile(const fs::path &path)
{
    std::error_code error;
    fs::remove(path, error);
    if (error) {
        throw UpdateError(Code::Storage, "can't remove " + shown(path) + ": " + error.message());
    }
}

[[noreturn]] void cutOff() { throw UpdateError(Code::Cancelled, "the app stopped sending"); }

std::string readLine(const SystemUpdate::Read &read)
{
    std::string line;
    for (char c = 0; line.size() <= debian::kMaxFrameLine; line += c) {
        if (read({&c, 1}) == 0) {
            cutOff();
        }
        if (c == '\n') {
            return line;
        }
    }
    throw UpdateError(Code::WrongFile, "the app sent something else than an update");
}

debian::Frame readFrame(const SystemUpdate::Read &read)
{
    const auto frame = debian::parseFrame(readLine(read));
    if (!frame) {
        throw UpdateError(Code::WrongFile, "the app sent something else than an update");
    }
    return *frame;
}

// What apt reads there, also for the app, which isn't root: the helper sees a file that the app may not read.
std::optional<std::string> readAptFile(const fs::path &path)
{
    std::error_code error;
    return fs::is_regular_file(path, error) && ::access(path.c_str(), R_OK) == 0 ? readText(path, kMaxTextBytes) : std::nullopt;
}

// Held by the one run of the helper that changes something.
FileLock onlyRun(const fs::path &state)
{
    makeFolder(state);
    try {
        return FileLock(state / "helper.lock", [] { return true; });
    } catch (const UpdateError &error) {
        throw error.code == Code::Cancelled ? UpdateError(Code::InUse, "another update of DriveLink runs") : error;
    }
}

// Calls `take` with every part of the next `size` bytes.
template <typename Take> void readBytes(const SystemUpdate::Read &read, uint64_t size, const Take &take)
{
    std::array<char, 65536> buffer{};
    while (size > 0) {
        const auto count = read(std::span(buffer).first(static_cast<size_t>(std::min<uint64_t>(size, buffer.size()))));
        if (count == 0) {
            cutOff();
        }
        take(std::string_view(buffer.data(), count));
        size -= count;
    }
}

// A folder of its own for the files, which is gone afterwards.
class Incoming
{
  public:
    explicit Incoming(fs::path path) : m_path(std::move(path))
    {
        clear();
        makeFolder(m_path);
    }
    ~Incoming() { clear(); }
    Incoming(const Incoming &) = delete;
    Incoming &operator=(const Incoming &) = delete;
    const fs::path &path() const { return m_path; }

  private:
    void clear() const
    {
        std::error_code ignored;
        fs::remove_all(m_path, ignored);
    }
    fs::path m_path;
};
} // namespace

// The changes of apt's settings, which are taken back when the installation fails.
struct SystemUpdate::Changes
{
    std::vector<std::pair<fs::path, std::optional<std::string>>> before;

    void keep(const fs::path &path)
    {
        std::error_code error;
        auto text = readText(path, kMaxTextBytes);
        if (!text && fs::exists(path, error)) {
            throw UpdateError(Code::AptSource, shown(path) + " is too big to be DriveLink's");
        }
        before.emplace_back(path, std::move(text));
    }
    void write(const fs::path &path, std::string_view text)
    {
        keep(path);
        makeFolder(path.parent_path());
        writeText(path, text);
    }
    void remove(const fs::path &path)
    {
        keep(path);
        removeFile(path);
    }
    void takeBack() const
    {
        for (auto change = before.rbegin(); change != before.rend(); ++change) {
            if (change->second) {
                writeText(change->first, *change->second);
            } else {
                removeFile(change->first);
            }
        }
    }
};

fs::path sourceInTheWay(const fs::path &apt)
{
    const auto folder = apt / "sources.list.d";
    std::vector<fs::path> files{apt / "sources.list"};
    std::error_code error;
    for (const auto &entry : fs::directory_iterator(folder, error)) {
        if (entry.path().extension() == ".list" || entry.path().extension() == ".sources") {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    for (const auto &path : files) {
        if (const auto text = readAptFile(path)) {
            const bool own = path == folder / kSourceFile;
            if (own ? !debian::readSource(*text).ours : debian::namesUs(shown(path.filename()), *text)) {
                return path;
            }
        }
    }
    return {};
}

debian::SourceFile currentSource(const fs::path &apt)
{
    const auto text = readAptFile(apt / "sources.list.d" / kSourceFile);
    return text ? debian::readSource(*text) : debian::SourceFile{};
}

const debian::Release &SystemUpdate::release() const
{
    const auto *const release = debian::releaseOf(readText(m_places.os_release, kMaxTextBytes).value_or(""));
    if (!release) {
        throw UpdateError(Code::Setup, "DriveLink has no packages for this system");
    }
    return *release;
}

std::vector<debian::Package> SystemUpdate::installed() const
{
    auto packages = debian::parsePackages(m_run(debian::queryCommand(), {}).output);
    if (packages.empty()) {
        throw UpdateError(Code::Setup, "no package of DriveLink is installed");
    }
    const auto arch = debian::systemOf(release()).arch;
    for (const auto &package : packages) {
        if (package.arch != arch) {
            throw UpdateError(Code::Setup, package.name + " is installed for " + package.arch + " and not for " + arch);
        }
    }
    return packages;
}

fs::path SystemUpdate::receiveFile(const Read &read, const debian::File &file, const fs::path &folder) const
{
    auto path = folder / file.download.name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    protocol::Sha256 hash;
    readBytes(read, file.download.size, [&](std::string_view part) {
        hash.update({reinterpret_cast<const uint8_t *>(part.data()), part.size()});
        out.write(part.data(), static_cast<std::streamsize>(part.size()));
    });
    out.close();
    if (!out) {
        throw UpdateError(Code::Storage, "can't write " + shown(path));
    }
    if (hash.final() != file.download.sha256) {
        throw UpdateError(Code::WrongFile, file.download.name + " isn't the file of the list");
    }
    return path;
}

// Every installed package gets the other version, and only what one of them needs comes in addition.
void SystemUpdate::needAll(const Received &received, const std::vector<debian::Package> &installed) const
{
    std::vector<std::string> needed;
    std::ranges::transform(installed, std::back_inserter(needed), &debian::Package::name);
    for (size_t i = 0; i < needed.size(); ++i) {
        const auto file = std::ranges::find(received.files, needed[i], &std::pair<std::string, fs::path>::first);
        if (file == received.files.end()) {
            throw UpdateError(Code::WrongFile, "the package " + needed[i] + " is missing");
        }
        const auto depends = m_run({"/usr/bin/dpkg-deb", "-f", file->second.string(), "Depends"}, {});
        if (depends.exit != 0) {
            throw UpdateError(Code::WrongFile, file->second.filename().string() + " isn't a Debian package");
        }
        for (const auto &name : debian::ownDepends(depends.output)) {
            if (std::ranges::find(needed, name) == needed.end()) {
                needed.push_back(name);
            }
        }
    }
    if (received.files.size() != needed.size()) {
        throw UpdateError(Code::WrongFile, "the app sent a package that isn't needed");
    }
}

SystemUpdate::Received SystemUpdate::receive(const std::string &version, const std::vector<debian::Package> &installed,
                                             const Read &read, const fs::path &folder) const
{
    auto frame = readFrame(read);
    if (frame.kind != debian::Frame::Kind::Index || frame.size > kMaxIndexBytes) {
        throw UpdateError(Code::WrongFile, "the app sent no list of versions");
    }
    std::string text;
    readBytes(read, frame.size, [&text](std::string_view part) { text += part; });
    const auto channel = channelOf(version);
    const auto index = ChannelStore(m_places.state, m_source.keys).accept(channel, text, [] { return true; }); // nobody else holds its lock
    const auto *const entry = index.version(version);
    if (!entry) {
        throw UpdateError(Code::NoVersion, "DriveLink " + version + " isn't in the list of the channel " + channelName(channel));
    }
    if (entry->withdrawn) {
        throw UpdateError(Code::Refused, "DriveLink " + version + " was withdrawn: " + *entry->withdrawn);
    }
    const auto files = debian::filesOf(*entry, release());
    for (const auto &package : installed) {
        if (!debian::findFile(files, package.name)) {
            throw UpdateError(Code::NoVersion, "the list has no package " + package.name + " of DriveLink " + version + " for this system");
        }
    }
    Received received{*entry, {}};
    for (frame = readFrame(read); frame.kind == debian::Frame::Kind::File; frame = readFrame(read)) {
        const auto file = std::ranges::find_if(files, [&frame](const debian::File &item) {
            return item.download.sha256 == frame.sha256 && item.download.size == frame.size;
        });
        const auto there = [&file](const auto &item) { return item.first == file->package; };
        if (file == files.end() || std::ranges::any_of(received.files, there)) {
            throw UpdateError(Code::WrongFile, "the app sent a file that isn't of DriveLink " + version);
        }
        received.files.emplace_back(file->package, receiveFile(read, *file, folder));
    }
    if (frame.kind != debian::Frame::Kind::End) {
        throw UpdateError(Code::WrongFile, "the app sent something else than an update");
    }
    return received;
}

void SystemUpdate::writeSource(Channel channel, Changes &changes) const
{
    if (const auto other = sourceInTheWay(m_places.apt); !other.empty()) {
        throw UpdateError(Code::AptSource, shown(other) + " has DriveLink's apt source in a form that DriveLink doesn't change");
    }
    const auto keyring = m_places.apt / "keyrings" / debian::keyringName(channel);
    changes.write(keyring, channel == Channel::Main ? m_source.main_key : m_source.release_key);
    changes.write(m_places.apt / "sources.list.d" / kSourceFile,
                  debian::sourceText(channel, release(), shown(keyring)));
}

// Only for what comes later, and for the packages of Ubuntu that a version needs: without a network it goes on.
void SystemUpdate::refreshLists() const { (void)m_run({kAptGet, "update"}, m_places.log); }

std::string SystemUpdate::logEnd() const
{
    constexpr size_t kShown = 1500;
    std::ifstream file(m_places.log, std::ios::binary | std::ios::ate);
    const auto size = file ? static_cast<std::streamoff>(file.tellg()) : 0;
    const auto count = std::min<std::streamoff>(size, kShown);
    std::string text(static_cast<size_t>(count), '\0');
    file.seekg(size - count);
    file.read(text.data(), count);
    return size > count ? text.substr(text.find('\n') + 1) : text;
}

void SystemUpdate::runApt(const Received &received) const
{
    std::vector<std::string> arguments{kAptGet, "install", "-y", "--no-remove", "--allow-downgrades",
                                       "-o", "Dpkg::Options::=--force-confdef", "-o", "Dpkg::Options::=--force-confold",
                                       "-o", "DPkg::Lock::Timeout=120"};
    for (const auto &[package, path] : received.files) {
        arguments.push_back(path.string());
    }
    const auto result = m_run(arguments, m_places.log);
    const auto wanted = debian::packageVersion(received.version.version, release());
    const auto now = installed();
    const auto isNew = [&wanted](const debian::Package &package) { return package.version == wanted; };
    if (result.exit == 0 && std::ranges::all_of(now, isNew)) {
        return;
    }
    throw UpdateError(Code::Apt, (std::ranges::any_of(now, isNew)
                                      ? "apt stopped halfway. Run: sudo apt --fix-broken install\n"
                                      : "apt installed nothing (exit code " + std::to_string(result.exit) + "):\n") + logEnd());
}

bool SystemUpdate::install(const std::string &version, const Read &read, const Steps &steps)
{
    const auto channel = channelOf(version);
    if (channel == Channel::Dev) {
        throw UpdateError(Code::NoVersion, "no channel has a version of this form");
    }
    const auto lock = onlyRun(m_places.state);
    const auto before = installed();
    const Incoming incoming(m_places.state / "incoming");
    if (steps.ready) {
        steps.ready();
    }
    const auto received = receive(version, before, read, incoming.path());
    needAll(received, before);
    if (steps.install) {
        steps.install();
    }

    std::error_code ignored;
    fs::remove(m_places.log, ignored);
    const auto own = std::ranges::find(before, "drivelink-cli", &debian::Package::name);
    const auto replaced = own == before.end() ? before.front().version : own->version;
    const bool back = debian::appVersion(firstLine(m_places.state / kPreviousFile)) == version;
    const auto block = m_places.apt / "preferences.d" / kBlockFile;
    Changes changes;
    try {
        writeSource(channel, changes);
        if (back) {
            changes.write(block, debian::blockText(replaced));
        } else {
            changes.remove(block);
        }
        refreshLists();
        runApt(received);
    } catch (const UpdateError &) {
        const auto now = installed();
        const auto wanted = debian::packageVersion(version, release());
        if (std::ranges::none_of(now, [&wanted](const auto &package) { return package.version == wanted; })) {
            changes.takeBack();
        }
        throw;
    }
    // The package's postinst has noted the version before already, also for going back, which has no second step. The packages
    // are installed, so a full disk is no failure any more: the next way back is then another one, or none.
    try {
        if (back) {
            removeFile(m_places.state / kPreviousFile);
            writeText(m_places.state / kLeftFile, debian::appVersion(replaced) + "\n");
        } else if (replaced != debian::packageVersion(version, release())) {
            writeText(m_places.state / kPreviousFile, replaced + "\n");
            removeFile(m_places.state / kLeftFile);
        }
    } catch (const UpdateError &) { // NOLINT(bugprone-empty-catch): see above
    }
    return std::ranges::any_of(before, [](const auto &package) { return package.name == "drivelink-agent"; }) &&
           m_run({"/usr/bin/systemctl", "is-active", "--quiet", "drivelink-agent.service"}, {}).exit == 0;
}

void SystemUpdate::setSource(Channel channel)
{
    const auto lock = onlyRun(m_places.state);
    Changes changes;
    try {
        writeSource(channel, changes);
    } catch (const UpdateError &) {
        changes.takeBack();
        throw;
    }
    std::error_code ignored;
    fs::remove(m_places.log, ignored);
    refreshLists();
}
} // namespace drivelink::update
