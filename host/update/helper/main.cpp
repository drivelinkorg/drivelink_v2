// drivelink-update-helper: installs a version of DriveLink, or sets its apt source, as administrator. The app and
// drivelink-cli start it through pkexec. See host/update/README.md, "On Ubuntu".
#include "source.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "drivelink/update/error.hpp"
#include "json.hpp"

namespace {
using namespace drivelink::update;

// Nobody may read it any more: the update goes on all the same.
void tell(const Json &line)
{
    const auto text = line.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
    for (size_t done = 0; done < text.size();) {
        const auto count = ::write(STDOUT_FILENO, text.data() + done, text.size() - done);
        if (count < 0 && errno != EINTR) {
            return;
        }
        done += count > 0 ? static_cast<size_t>(count) : 0;
    }
}

size_t readInput(std::span<char> buffer)
{
    for (;;) {
        const auto count = ::read(STDIN_FILENO, buffer.data(), buffer.size());
        if (count >= 0 || errno != EINTR) {
            return count > 0 ? static_cast<size_t>(count) : 0;
        }
    }
}

void ignoreSignals()
{
    for (const int signal : {SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGTERM}) {
        (void)std::signal(signal, SIG_IGN);
    }
}

// Nothing of the caller reaches apt and the packages' scripts: not its environment, folder, umask or closed files.
bool ownSurroundings()
{
    int file = ::open("/dev/null", O_RDWR);
    while (file >= 0 && file <= STDERR_FILENO) {
        file = ::open("/dev/null", O_RDWR);
    }
    (void)::close(file);
    ::umask(022);
    bool good = ::chdir("/") == 0 && ::clearenv() == 0;
    constexpr std::array<std::pair<const char *, const char *>, 6> values{{{"PATH", "/usr/sbin:/usr/bin:/sbin:/bin"},
                                                                           {"HOME", "/root"},
                                                                           {"LC_ALL", "C.UTF-8"},
                                                                           {"DEBIAN_FRONTEND", "noninteractive"},
                                                                           {"APT_LISTCHANGES_FRONTEND", "none"},
                                                                           // It could restart the agent, which disarms every device.
                                                                           {"NEEDRESTART_SUSPEND", "1"}}};
    for (const auto &[name, value] : values) {
        good = good && ::setenv(name, value, 1) == 0;
    }
    return good;
}

int fail(const char *code, const std::string &text)
{
    tell({{"ok", false}, {"code", code}, {"error", text}});
    return 1;
}

int run(const std::string &command, const std::string &value)
{
    SystemUpdate update({}, helperSource());
    if (command == "source") {
        const auto channel = channelFromName(value);
        if (!channel || *channel == Channel::Dev) {
            return fail("channel", "the channel is release or main");
        }
        ignoreSignals();
        update.setSource(*channel);
        tell({{"ok", true}});
        return 0;
    }
    const bool agent = update.install(value, readInput, {.ready = [] { tell({{"phase", "ready"}}); },
                                                         .install = [] {
                                                             ignoreSignals();
                                                             tell({{"phase", "install"}});
                                                         }});
    tell({{"ok", true}, {"agent", agent}});
    return 0;
}
} // namespace

int main(int argc, char **argv)
{
    if (!ownSurroundings()) {
        return 1;
    }
    (void)std::signal(SIGPIPE, SIG_IGN);
    const std::string command = argc == 3 ? argv[1] : "";
    if (command != "install" && command != "source") {
        return fail("setup", "drivelink-update-helper install VERSION, or source release|main");
    }
    if (::geteuid() != 0) {
        return fail("denied", "drivelink-update-helper needs the administrator: the app starts it through pkexec");
    }
    try {
        return run(command, argv[2]);
    } catch (const UpdateError &error) {
        return fail(codeName(error.code), error.what());
    } catch (const std::exception &error) {
        return fail("setup", error.what());
    }
}
