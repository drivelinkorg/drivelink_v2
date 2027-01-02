#pragma once
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace drivelink::update {
// A serial port to a board's own loader. This is the only code of DriveLink that moves DTR and RTS, which reset a board:
// opening the port for a link (libdrivelink) never does. Everything throws UpdateError(Port) when the port fails.
class BoardPort
{
  public:
    using Limit = std::chrono::milliseconds;
    static constexpr unsigned kLoaderRate = 115200; // what a ROM loader starts with

    BoardPort() = default;
    BoardPort(const BoardPort &) = delete;
    BoardPort &operator=(const BoardPort &) = delete;
    virtual ~BoardPort() = default;

    // What is there, as soon as there is anything; 0 when nothing came in time.
    virtual size_t read(std::span<uint8_t> into, Limit limit) = 0;
    // False when it couldn't send everything in time.
    virtual bool write(std::span<const uint8_t> bytes, Limit limit) = 0;
    virtual void setRate(unsigned baud) = 0;
    // Has the lines that the reset circuit of most boards is wired to. Whether the board has the circuit shows only by trying.
    virtual bool hasLines() const = 0;
    // Resets the board: into its loader, or into its firmware.
    virtual void reset(bool into_loader) = 0;
};
// `serial://PORT`, or `tcp://IP:PORT` for an emulator or a fake loader in a test. Doesn't move a line that the system
// doesn't move by itself.
std::unique_ptr<BoardPort> openBoardPort(const std::string &endpoint);
} // namespace drivelink::update
