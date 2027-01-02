#pragma once
#include "drivelink/client.hpp"
#include "drivelink/update/compatibility.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What is installed, read from this computer and from a device.
namespace drivelink::update {
// An aux controller, as its link.aux instance on the main shows it.
struct AuxNode
{
    InstalledAux installed; // no version, `mcu` and `board` for an aux that doesn't answer now
    std::string label;
    bool bootloader = false; // its app doesn't run
};
struct Device
{
    DeviceInfo info;
    std::vector<AuxNode> auxes;          // none for an older device (DeviceInfo::update_only), which can't list them
    std::optional<InstalledAgent> agent; // when it is behind one
    bool armed = false;
    bool fault = false;   // latched; the firmware takes updates then (distribution/D-DU9c-1)
    bool unsaved = false; // changes that a restart drops
    // The aux with this label or TYPE:INSTANCE, or nullptr.
    const AuxNode *aux(std::string_view name) const;
    const AuxNode *aux(uint8_t instance) const;
};
// Changes nothing that lasts: for each aux it borrows a free subscription group for a moment, because an aux's version
// is a signal. Without a free one it throws UpdateError(NoGroup). An aux that doesn't answer takes a second. Open the session with SessionOptions::update_mode, so that it
// takes an older device too.
Device readDevice(Client &client);

// The agent that refused a connection because it has another version than this program, from that error.
std::optional<InstalledAgent> refusingAgent(const Error &error);

// This program on this computer. `version` is its full version.
InstalledApp ownApp(std::string version);
Installed installedOn(const InstalledApp &app, const Device &device);
} // namespace drivelink::update
