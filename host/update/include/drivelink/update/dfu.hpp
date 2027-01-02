#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

// STM32 boards in the USB loader of their ROM (distribution/design.md, §10). Everything here is what ST calls DfuSe: AN3156.
namespace drivelink::update {
// A board in its ROM loader, as USB lists it.
struct DfuBoard
{
    std::string serial;  // from the chip's unique ID, so it stays the same
    std::string memory;  // the loader's text about the internal flash: "@Internal Flash  /0x08000000/8*128Kg"
    uint16_t block = 0;  // the largest transfer, in bytes
    std::string problem; // why this PC can't open it; then the rest may be empty
    bool no_driver = false; // that is the problem: Windows has to be given one
};
struct DfuStatus
{
    uint8_t status = 0;
    uint32_t wait_ms = 0; // before the next request
    uint8_t state = 0;
};
// The requests of one opened board. All throw Error: Connection for a board that is gone, Timeout for one that doesn't answer.
class DfuPort
{
  public:
    DfuPort() = default;
    DfuPort(const DfuPort &) = delete;
    DfuPort &operator=(const DfuPort &) = delete;
    virtual ~DfuPort() = default;
    virtual void download(uint16_t block, std::span<const uint8_t> data) = 0;
    virtual void upload(uint16_t block, std::span<uint8_t> into) = 0; // all of it, or it throws
    virtual DfuStatus status() = 0;
    virtual void clearStatus() = 0;
    virtual void abort() = 0;
};
// Where the boards are: USB, or a test's fake.
class DfuBus
{
  public:
    DfuBus() = default;
    DfuBus(const DfuBus &) = delete;
    DfuBus &operator=(const DfuBus &) = delete;
    virtual ~DfuBus() = default;
    virtual std::vector<DfuBoard> list() const = 0;
    // Throws Error(Connection) for a board that isn't there or can't be opened.
    virtual std::unique_ptr<DfuPort> open(const std::string &serial) const = 0;
};
const DfuBus &usbDfuBus();
// Gives the board with this serial the driver "WinUsb Device" that Windows has (distribution/D-18). Only for an administrator: this
// is what the program does that was started as one. Nothing for a board that can be used. Throws UpdateError(Driver).
void assignDfuDriver(const std::string &serial);
// The serial that the ROM loader of a chip with this unique ID shows, or nothing for an ID of another length.
std::string dfuSerial(std::span<const uint8_t> unique_id);
} // namespace drivelink::update
