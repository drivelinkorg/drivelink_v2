#pragma once
#include "drivelink/update/http.hpp"
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace drivelink::update {
// What the ROM loader of a chip says about it. Only the name and `secured` are known of another chip and of a secured one.
struct RomChip
{
    std::string name; // `ESP32-S3`
    bool secured = false;
    std::string id; // the MAC in hex, as in DeviceInfo::device_id
    std::optional<uint8_t> flash_mb;
    std::optional<std::string> psram; // `octal`, `quad`, or empty for none
    bool isS3() const { return name == "ESP32-S3"; }
};

// The ROM loader of an ESP32 over its serial port, through esp-serial-flasher and without its stub (distribution/D-DU6-1).
// Everything throws UpdateError: Port, NoBoard, Flash or Cancelled.
class RomLoader
{
  public:
    static constexpr uint8_t kReachMb = 16; // the ROM loader erases and writes no flash beyond that

    RomLoader(std::string endpoint, CancelCheck cancelled);
    ~RomLoader();
    RomLoader(const RomLoader &) = delete;
    RomLoader &operator=(const RomLoader &) = delete;

    // Gets the board into its loader. With `reset`, by the reset circuit if the board has one. Else it calls `ask_user` and waits
    // up to `patience` for the buttons. The port may go away and come back meanwhile, as an S3's own USB port does. A failure
    // starts the firmware again, if the reset circuit can.
    void connect(bool reset, const std::function<void()> &ask_user, std::chrono::milliseconds patience);
    bool automatic() const; // the reset circuit brought it here, and can start the firmware too

    RomChip chip();
    std::vector<uint8_t> read(uint32_t address, uint32_t size);
    void fast(); // a higher rate, for writing
    bool holds(uint32_t address, std::span<const uint8_t> content);
    using Progress = std::function<void(uint64_t done)>;
    // Erases what it covers, writes it and compares the MD5. Throws Flash when that isn't right.
    void write(uint32_t address, std::span<const uint8_t> content, const Progress &progress);
    void erase(uint32_t address, uint32_t size);
    void restart() noexcept; // into the firmware, if the reset circuit was used

  private:
    struct State;
    std::unique_ptr<State> m;
};
} // namespace drivelink::update
