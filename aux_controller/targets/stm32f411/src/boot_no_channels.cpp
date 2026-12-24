// The bootloader images link aux_common's LinkSlave without its channels
// (aux_controller/D-29): in a bootloader LinkSlave refuses CONFIGURE, START and the
// closed-loop requests before they reach the channel code
// (aux_common/program_handler.hpp), and no configuration ever starts, so the
// channel bank and the configuration checks only need to exist. These
// definitions stand in for channel_bank.cpp and configure_check.cpp, whose
// archive members are then never linked: with them (and the hwcaps layout
// checker, the cascade and the closed loop they pull in) the bootloader
// would not fit its 32 KB (aux_controller/D-25). Every one does nothing or refuses.

#include "drivelink/aux_common/channel_bank.hpp"
#include "drivelink/aux_common/configure_check.hpp"

namespace drivelink::aux_common {

void ChannelBank::start(const Plan &, TimeUs, std::span<const link::ClosedLoopParams>) {}
void ChannelBank::stop() {}
void ChannelBank::apply(const link::CyclicCommand &, TimeUs) {}
void ChannelBank::poll(TimeUs) {}
bool ChannelBank::serviceControl(TimeUs, const ControlUpdate *) { return false; }
void ChannelBank::readState(link::CyclicState &) {}
bool ChannelBank::anyMotorReleased() const { return false; }

link::Layout Plan::layout() const { return {}; }

link::ConfigureResponse checkConfigure(const Board &, const link::ConfigureRequest &request, Plan &,
                                       hwcaps::LayoutChecker &)
{
    link::ConfigureResponse refused;
    refused.epoch = request.epoch;
    refused.count = 0;
    return refused;
}

void resolveDrives(const Board &, const link::PinDriveRequest &, Plan &) {}

void checkFrameLimits(const link::ConfigureRequest &, const FrameLimits &, link::ConfigureResponse &) {}

} // namespace drivelink::aux_common
