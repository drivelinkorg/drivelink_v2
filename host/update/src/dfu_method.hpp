#pragma once
#include "dfu_client.hpp"
#include "dfu_driver.hpp"
#include "drivelink/update/method.hpp"
#include <chrono>
#include <optional>

// The install method `dfu`: an STM32 through the USB loader of its ROM (distribution/design.md, §10).
namespace drivelink::update {
// The endpoint of a board in its loader is this and its serial.
inline constexpr std::string_view kDfuScheme = "dfu://";
inline constexpr char kEnterLoader[] = "To get it there, hold BOOT0 while you press and release NRST. On an H723 that has DriveLink, "
                                       "holding K1 for two seconds does it too.";

// A board outside its loader: real ones, or a test's. It is known by the serial that its ROM loader shows.
class RunningBoards
{
  public:
    RunningBoards() = default;
    RunningBoards(const RunningBoards &) = delete;
    RunningBoards &operator=(const RunningBoards &) = delete;
    virtual ~RunningBoards() = default;
    // The build it runs, as GET_INFO reports it; nothing while it doesn't answer.
    virtual std::optional<std::string> build(const DfuChip &chip, const std::string &serial, const Link &link) const = 0;
    // Sends an H723 into its loader and returns its serial. With a serial, only that board. Throws Error.
    virtual std::string enterLoader(const std::string &serial, const Link &link) const = 0;
    // Keeps the build that an H723 runs on trial. Nothing for one that isn't. Throws Error.
    virtual void confirm(const std::string &serial, const Link &link) const = 0;
};
const RunningBoards &connectedBoards();
// The build in the F411's identity line, if `text` has all of it and it is that board's.
std::optional<std::string> consoleLineBuild(std::string_view text, std::string_view serial);

struct DfuSettings
{
    std::chrono::milliseconds loader{15'000}; // until a board is in its loader
    std::chrono::milliseconds settle{5'000};  // until a board that has just appeared can be opened: its driver or its rights come later
    std::chrono::milliseconds answer{20'000}; // until the new firmware answers
    std::chrono::milliseconds journal{60'000}; // for an H723 more: its loader may end an update that was cut (otaInstallAllowance())
    std::chrono::milliseconds pause{300};
    std::chrono::seconds patience{60}; // for the user's hand at a button
    bool tcp = false; // also an H723 that answers at tcp://, for a test
};
std::unique_ptr<const UpdateMethod> dfuMethod(const DfuBus &bus, const RunningBoards &boards, const DfuDriver &driver, DfuSettings settings = {});
// Whether it is that chip for sure, from the loader's text and from the chip's ROM. Empty, or why not.
std::string chipProblem(const DfuBoard &board, const DfuChip &chip, DfuClient &client);
} // namespace drivelink::update
