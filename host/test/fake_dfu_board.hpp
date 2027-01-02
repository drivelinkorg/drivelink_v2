#pragma once
#include "drivelink/update/method.hpp"
#include <chrono>
#include <filesystem>

// The method `dfu` of drivelink-cli-test: one fake STM32, whose flash and state lie in a folder and last from one run of the program
// to the next. Without the folder no board is there. dfu_cli_integration.py writes `board.json`.
namespace fake_dfu {
std::unique_ptr<const drivelink::update::UpdateMethod> methodFor(const std::filesystem::path &folder, std::chrono::seconds patience);
} // namespace fake_dfu
