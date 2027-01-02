#pragma once
#include "drivelink/update/http.hpp"
#include <string>
#include <vector>

// The USB driver of a board in its ROM loader. Only Windows needs one: it has none of its own for these boards, but one for any
// device that asks for it, "WinUsb Device" (distribution/trials.md, T-6).
namespace drivelink::update {
struct DfuDevice
{
    std::string serial; // empty for one that Windows doesn't know by its serial
    bool has_driver = false; // one that libusb works with
};
// The boards in their loader as Windows lists them, also those without a driver. None on another system.
std::vector<DfuDevice> windowsDfuDevices();
bool windowsHasWinUsb(); // the driver is among those that Windows came with

class DfuDriver
{
  public:
    DfuDriver() = default;
    DfuDriver(const DfuDriver &) = delete;
    DfuDriver &operator=(const DfuDriver &) = delete;
    virtual ~DfuDriver() = default;
    virtual bool mayBeNeeded() const = 0; // on this system
    // Returns when the driver is there. Windows asks the user for administrator rights. Throws UpdateError: Driver or Cancelled.
    virtual void give(const std::string &serial, const CancelCheck &cancelled) const = 0;
};
const DfuDriver &systemDfuDriver();
} // namespace drivelink::update
