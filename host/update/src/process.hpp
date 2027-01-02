#pragma once
#include <filesystem>
#include <string>
#include <vector>

// Programs of the system, on Linux. No shell is involved.
namespace drivelink::update {
struct ProgramResult
{
    int exit = 127; // as a shell tells it: 127 when it didn't start, 128 + N when signal N ended it
    std::string output;
};
// Runs it to its end, with nothing on its standard input, in a session of its own: Ctrl+C in the terminal doesn't reach it. Its
// output and its errors come back, or go to the end of `log` when there is one.
ProgramResult runProgram(const std::vector<std::string> &arguments, const std::filesystem::path &log = {});
// Starts a program. `in` and `out` are its standard input, and its output with its errors. Returns its process ID, or -1.
int startProgram(const std::vector<std::string> &arguments, int in, int out, bool own_session);
int exitOf(int process); // waits for it
} // namespace drivelink::update
