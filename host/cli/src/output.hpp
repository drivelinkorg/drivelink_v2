#pragma once
#include "format.hpp"
#include <filesystem>
namespace cli
{
[[noreturn]] void usage(const std::string &message);
// Indented key/value text on stdout.
void readable(const Json &j, const std::string &prefix = "");
// A result on stdout: its JSON envelope (with the diag records, if any), or readable text.
void emit(const Json &j, bool json, const Json &diag = Json::array());
// Paths on the command line and in output are UTF-8.
std::filesystem::path localPath(const std::string &utf8);
std::string shownPath(const std::filesystem::path &path);
int exitCode(const Error &error);
// The JSON error envelope: what failed, the exit code, the device's result and
// detail, and whether a write that was sent may have taken effect.
Json errorJson(const Error &error, int code);
} // namespace cli
