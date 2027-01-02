#include "app_setup.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#include "debian.hpp"
#include "drivelink/update/error.hpp"
#include "files.hpp"
#include "json.hpp"
#include "process.hpp"
#include "system_update.hpp"

namespace drivelink::update {
namespace fs = std::filesystem;
namespace {
constexpr const char *kHelper = "/usr/libexec/drivelink-update-helper";
constexpr const char *kPkexec = "/usr/bin/pkexec";
constexpr const char *kPrompt = "/usr/bin/pkttyagent"; // of polkitd, which pkexec needs
constexpr int kPollMs = 50;
constexpr int kPromptMs = 5000; // how long its start may take
constexpr int kEndPolls = 40; // how long a cancelled helper may take to end

const debian::Release *release() { return debian::releaseOf(readText(SystemPlaces().os_release, 65536).value_or("")); }

class File
{
  public:
    explicit File(int file = -1) : m_file(file) {}
    ~File() { close(); }
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    int get() const { return m_file; }
    void set(int file)
    {
        close();
        m_file = file;
    }
    void close()
    {
        if (m_file >= 0) {
            ::close(m_file);
            m_file = -1;
        }
    }

  private:
    int m_file;
};

// The password prompt of a command in its terminal. The one that pkexec has built in refuses every password where there is
// no desktop, such as SSH ("No session for cookie", on 24.04 and 26.04), so polkit's own program asks.
class TerminalPrompt
{
  public:
    explicit TerminalPrompt(bool wanted)
    {
        if (!wanted) {
            return;
        }
        m_terminal.set(::open("/dev/tty", O_RDWR | O_CLOEXEC));
        std::array<int, 2> ends{};
        if (m_terminal.get() < 0 || ::tcgetattr(m_terminal.get(), &m_settings) != 0 || ::pipe2(ends.data(), O_CLOEXEC) != 0) {
            return;
        }
        const File started(ends[0]);
        File notify(ends[1]);
        // It closes the file, here its standard input, as soon as polkit knows it.
        m_process = startProgram({kPrompt, "--process", std::to_string(::getpid()), "--notify-fd", "0"}, notify.get(), m_terminal.get(), false);
        notify.close();
        pollfd poll{started.get(), POLLIN, 0};
        (void)::poll(&poll, 1, kPromptMs);
    }
    ~TerminalPrompt()
    {
        if (m_process > 0) {
            (void)::kill(m_process, SIGTERM);
            (void)exitOf(m_process);
            (void)::tcsetattr(m_terminal.get(), TCSANOW, &m_settings); // stopped at the prompt, it leaves the echo off
        }
    }
    TerminalPrompt(const TerminalPrompt &) = delete;
    TerminalPrompt &operator=(const TerminalPrompt &) = delete;

  private:
    File m_terminal;
    termios m_settings{};
    int m_process = -1;
};

// A run of the helper: what it says, and what it is sent.
class Helper
{
  public:
    Helper(const std::vector<std::string> &command, bool terminal, const CancelCheck &cancelled)
        : m_cancelled(cancelled), m_prompt(terminal && command.front() == kPkexec)
    {
        std::array<int, 2> in{}, out{};
        if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, in.data()) != 0) {
            throw UpdateError(Code::Setup, "can't start a program");
        }
        m_in.set(in[0]);
        const File its_in(in[1]);
        if (::pipe2(out.data(), O_CLOEXEC) != 0) {
            throw UpdateError(Code::Setup, "can't start a program");
        }
        m_out.set(out[0]);
        const File its_out(out[1]);
        // In the same session, so that pkexec finds the prompt of this desktop or process.
        m_process = startProgram(command, its_in.get(), its_out.get(), false);
        if (m_process < 0) {
            throw UpdateError(Code::Setup, command.front() == kPkexec ? "pkexec is missing. Install it with: sudo apt install pkexec"
                                                                      : command.front() + " is missing");
        }
    }
    ~Helper()
    {
        m_in.close(); // otherwise it could wait for more
        if (m_process > 0) {
            (void)exitOf(m_process);
        }
    }
    Helper(const Helper &) = delete;
    Helper &operator=(const Helper &) = delete;

    // Calls `send` when the helper is ready for it. Returns the helper's last line.
    Json finish(const std::function<void(Helper &)> &send)
    {
        while (const auto line = readLine()) {
            if (understand(*line) && send) {
                send(*this);
                (void)::shutdown(m_in.get(), SHUT_WR); // it waits for nothing more
            }
        }
        const int exit = exitOf(std::exchange(m_process, -1));
        if (m_last.value("ok", false)) {
            return m_last;
        }
        if (m_last.contains("code")) {
            throw UpdateError(codeFromName(m_last.value("code", "")).value_or(Code::Setup), m_last.value("error", "the helper failed"));
        }
        if (!m_committed && (exit == 126 || exit == 127)) { // pkexec's own
            throw UpdateError(Code::Denied, exit == 126 ? "the password prompt was closed"
                                                        : "no administrator allowed it" + (m_said.empty() ? "" : ": " + m_said));
        }
        throw UpdateError(m_committed ? Code::Apt : Code::Setup, "the helper ended without a result (exit code " + std::to_string(exit) + ")" +
                                           (m_said.empty() ? "" : ": " + m_said));
    }

    void send(std::string_view bytes)
    {
        while (!bytes.empty() && !m_gone) {
            const auto count = ::send(m_in.get(), bytes.data(), bytes.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
            const int error = count < 0 ? errno : 0;
            if (count > 0) {
                bytes.remove_prefix(static_cast<size_t>(count));
            } else if (error == EAGAIN || error == EWOULDBLOCK) {
                wait(m_in.get(), POLLOUT);
            } else if (error != EINTR) {
                m_gone = true; // it refused; its last line says why
            }
        }
    }

  private:
    // Whether the helper wants the files now.
    bool understand(const std::string &line)
    {
        const auto json = parseJson(line);
        if (!json || !json->is_object()) {
            m_said += (m_said.empty() ? "" : "\n") + line;
            return false;
        }
        const auto phase = json->value("phase", "");
        m_committed = m_committed || phase == "install";
        if (json->contains("ok")) {
            m_last = *json;
        }
        return phase == "ready";
    }
    void wait(int file, short event)
    {
        pollfd poll{file, event, 0};
        while (::poll(&poll, 1, kPollMs) <= 0) {
            if (!m_committed && m_cancelled && m_cancelled()) {
                stop();
            }
        }
    }
    // Closing its input ends the helper. Before the password it is still pkexec, which a signal ends. It returns when the
    // helper was faster and goes on to its end.
    void stop()
    {
        m_in.close();
        (void)::kill(m_process, SIGTERM);
        pollfd poll{m_out.get(), POLLIN, 0};
        for (int i = 0; i < kEndPolls; ++i) {
            if (::poll(&poll, 1, kPollMs) > 0 && !readMore()) {
                throw UpdateError(Code::Cancelled, "cancelled");
            }
            while (const auto line = nextLine()) {
                (void)understand(*line);
            }
            if (m_committed) {
                return;
            }
        }
        m_process = -1; // it ends by itself: it can't get what is missing any more
        throw UpdateError(Code::Cancelled, "cancelled");
    }
    std::optional<std::string> nextLine()
    {
        const auto end = m_text.find('\n');
        if (end == std::string::npos) {
            return std::nullopt;
        }
        auto line = m_text.substr(0, end);
        m_text.erase(0, end + 1);
        return line;
    }
    bool readMore() // false at the end
    {
        std::array<char, 4096> buffer{};
        const auto count = ::read(m_out.get(), buffer.data(), buffer.size());
        if (count > 0) {
            m_text.append(buffer.data(), static_cast<size_t>(count));
        }
        return count > 0 || (count < 0 && errno == EINTR);
    }
    std::optional<std::string> readLine()
    {
        for (;;) {
            if (auto line = nextLine()) {
                return line;
            }
            wait(m_out.get(), POLLIN);
            if (!readMore()) {
                return m_text.empty() ? std::nullopt : std::optional(std::exchange(m_text, {}));
            }
        }
    }

    const CancelCheck &m_cancelled;
    TerminalPrompt m_prompt;
    File m_in, m_out;
    int m_process = -1;
    bool m_committed = false, m_gone = false;
    std::string m_text, m_said;
    Json m_last = Json::object();
};

std::vector<std::string> commandOf(const std::vector<std::string> &stand_in, const std::string &command, const std::string &value)
{
    std::vector<std::string> words = stand_in;
    if (words.empty()) {
        if (::geteuid() != 0) { // with sudo, nobody has to ask again
            words.emplace_back(kPkexec);
        }
        words.emplace_back(kHelper);
    }
    words.push_back(command);
    words.push_back(value);
    return words;
}

void needFreeSource()
{
    if (const auto other = sourceInTheWay(SystemPlaces().apt); !other.empty()) {
        throw UpdateError(Code::AptSource, shown(other) + " has DriveLink's apt source in a form that DriveLink doesn't change");
    }
}

std::string kept(const char *name)
{
    const auto text = readText(SystemPlaces().state / name, 256).value_or("");
    return text.substr(0, text.find('\n'));
}
} // namespace

AppRun runSetup(const SetupCall &call, const CancelCheck &cancelled)
{
    needFreeSource(); // before anyone types a password
    Helper helper(commandOf(call.helper, "install", call.version), call.terminal, cancelled);
    const auto result = helper.finish([&call](Helper &to) {
        to.send(debian::frameLine({debian::Frame::Kind::Index, {}, call.index.size()}));
        to.send(call.index);
        for (const auto &file : call.files) {
            to.send(debian::frameLine({debian::Frame::Kind::File, file.download.sha256, file.download.size}));
            std::ifstream in(file.path, std::ios::binary);
            std::array<char, 65536> buffer{};
            uint64_t size = 0;
            while (in.read(buffer.data(), buffer.size()), in.gcount() > 0) {
                size += static_cast<uint64_t>(in.gcount());
                to.send({buffer.data(), static_cast<size_t>(in.gcount())});
            }
            if (size != file.download.size) { // somebody emptied the cache during the password prompt
                throw UpdateError(Code::WrongFile, file.download.name + " isn't in the cache any more: download it again");
            }
        }
        to.send(debian::frameLine({}));
    });
    return {true, result.value("agent", false)};
}

std::vector<std::string> neededBy(const fs::path &package)
{
    return debian::ownDepends(runProgram({"/usr/bin/dpkg-deb", "-f", package.string(), "Depends"}).output);
}

std::optional<System> appSystem()
{
    const auto *const here = release();
    return here ? std::optional(debian::systemOf(*here)) : std::nullopt;
}

std::optional<AppCopy> ownAppCopy()
{
    std::error_code error;
    const auto program = fs::read_symlink("/proc/self/exe", error);
    if (error || program.parent_path() != "/usr/bin" || !release() || !fs::exists(kHelper, error)) {
        return std::nullopt;
    }
    AppCopy copy{program.parent_path(), {}, debian::appVersion(kept(kPreviousFile)), kept(kLeftFile), true};
    for (const auto &package : debian::parsePackages(runProgram(debian::queryCommand()).output)) {
        copy.packages.push_back(package.name);
        if (package.name == "drivelink-cli") {
            copy.version = package.version.substr(0, package.version.rfind("~ubuntu"));
            if (const auto known = debian::appVersion(package.version); !known.empty()) {
                copy.version = known;
            }
        }
    }
    return copy.version.empty() ? std::nullopt : std::optional(std::move(copy));
}

std::optional<AptSource> aptSource()
{
    if (!ownAppCopy()) {
        return std::nullopt;
    }
    const auto apt = SystemPlaces().apt;
    return AptSource{currentSource(apt).channel, shown(sourceInTheWay(apt))};
}

void setAptSource(Channel channel, const Source &source, const CancelCheck &cancelled)
{
    needFreeSource();
    (void)Helper(commandOf(source.helper, "source", channelName(channel)), source.terminal, cancelled).finish({});
}

AppWindowMark::AppWindowMark() = default;
AppWindowMark::~AppWindowMark() = default;
bool AppWindowMark::othersOpen() { return false; }
bool AppWindowMark::anyOpen() { return false; }
} // namespace drivelink::update
