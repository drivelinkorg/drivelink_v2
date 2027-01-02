#pragma once
#include <string>
#include <vector>
namespace cli
{
// `app check`, `app update` and `app rollback`: updates of DriveLink itself, without a device. Prints the result or
// the error; returns the exit code.
int runApp(const std::vector<std::string> &args, bool json);
} // namespace cli
