#include "dfu_driver.hpp"
#include "drivelink/update/dfu.hpp"
#include "drivelink/update/error.hpp"

// Linux needs no driver for a board in its loader, only the right to open it (71-drivelink-usb.rules).
namespace drivelink::update {
namespace {
class NoDriver final : public DfuDriver
{
  public:
    bool mayBeNeeded() const override { return false; }
    void give(const std::string &serial, const CancelCheck & /*cancelled*/) const override { assignDfuDriver(serial); }
};
} // namespace

std::vector<DfuDevice> windowsDfuDevices() { return {}; }
bool windowsHasWinUsb() { return false; }
void assignDfuDriver(const std::string & /*serial*/) { throw UpdateError(Code::Driver, "only Windows needs a driver for a board in its USB loader"); }

const DfuDriver &systemDfuDriver()
{
    static const NoDriver none;
    return none;
}
} // namespace drivelink::update
