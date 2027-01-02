#include "process.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ; // NOLINT(readability-redundant-declaration): POSIX leaves it to the program, and only glibc declares it too

namespace drivelink::update {
int startProgram(const std::vector<std::string> &arguments, int in, int out, bool own_session)
{
    std::vector<std::string> words = arguments;
    std::vector<char *> argv;
    for (auto &word : words) {
        argv.push_back(word.data());
    }
    argv.push_back(nullptr);

    posix_spawn_file_actions_t files{};
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, in, STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&files, out, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&files, out, STDERR_FILENO);
    // What this program ignores, the other one must not.
    posix_spawnattr_t attributes{};
    posix_spawnattr_init(&attributes);
    sigset_t usual{}, none{};
    sigemptyset(&none);
    sigemptyset(&usual);
    for (const int signal : {SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGTERM}) {
        sigaddset(&usual, signal);
    }
    posix_spawnattr_setsigdefault(&attributes, &usual);
    posix_spawnattr_setsigmask(&attributes, &none);
    posix_spawnattr_setflags(&attributes, static_cast<short>(POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK |
                                                              (own_session ? POSIX_SPAWN_SETSID : 0)));
    pid_t process = -1;
    const int error = posix_spawn(&process, argv.front(), &files, &attributes, argv.data(), environ);
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&files);
    return error == 0 ? process : -1;
}

int exitOf(int process)
{
    int status = 0;
    while (waitpid(process, &status, 0) < 0) {
        if (errno != EINTR) {
            return 127;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

ProgramResult runProgram(const std::vector<std::string> &arguments, const std::filesystem::path &log)
{
    ProgramResult result;
    const int nothing = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    std::array<int, 2> ends{-1, -1};
    if (log.empty()) {
        if (::pipe2(ends.data(), O_CLOEXEC) != 0) {
            ends = {-1, -1};
        }
    } else {
        ends[1] = ::open(log.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    }
    const int process = nothing < 0 || ends[1] < 0 ? -1 : startProgram(arguments, nothing, ends[1], true);
    for (const int file : {nothing, ends[1]}) {
        if (file >= 0) {
            ::close(file);
        }
    }
    if (ends[0] >= 0) {
        std::array<char, 4096> buffer{};
        for (ssize_t count = 0; process > 0 && (count = ::read(ends[0], buffer.data(), buffer.size())) != 0;) {
            if (count > 0) {
                result.output.append(buffer.data(), static_cast<size_t>(count));
            } else if (errno != EINTR) {
                break;
            }
        }
        ::close(ends[0]);
    }
    result.exit = process > 0 ? exitOf(process) : 127;
    return result;
}
} // namespace drivelink::update
