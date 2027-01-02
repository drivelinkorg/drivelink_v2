#pragma once
#include "output.hpp"
namespace cli
{
// `versions` and the `firmware` commands. They work on the published versions and on whole devices, over host/update
// (distribution/design.md, §12). They open their own sessions and print everything themselves; returns the exit code.
// `endpoint` may be empty where no device is needed.
int runFirmware(const std::vector<std::string> &args, const std::string &endpoint, const SessionOptions &session, bool lease,
                bool json);
} // namespace cli
