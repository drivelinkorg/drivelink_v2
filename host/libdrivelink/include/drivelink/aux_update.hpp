#pragma once
#include "drivelink/client.hpp"
#include "drivelink/protocol/aux_update_codec.hpp"
#include <chrono>
#include <functional>
#include <string>

// Updating an aux controller's firmware through its main controller
// ([aux-update.md](../../../../docs/protocol/aux-update.md)). The main
// streams the image to the aux's bootloader; nothing on the main reboots.
namespace drivelink {
// A validated aux image and what its app descriptor says.
struct AuxImage
{
    Bytes bytes;
    protocol::Sha256Digest sha256{};     // the whole file, as BEGIN declares it
    protocol::Sha256Digest elf_sha256{}; // the build identity
    protocol::aux_update::Target target; // MCU, board and image name
    std::string version;
};
// Throws Usage for a file without exactly one app descriptor.
AuxImage describeAuxImage(Bytes bytes);
AuxImage loadAuxImage(const std::string &utf8_path);

// The two versions have the same MAJOR.MINOR.PATCH, as the aux link compares
// them: an aux of another version blocks ARM.
bool auxVersionMatches(const AuxImage &image, const DeviceInfo &main);
// The image is an aux's bootloader, which only auxRecover() takes.
bool isAuxBootloader(const AuxImage &image);

// `idle`, `receiving`, ... and `board`, `link_lost`, ... as the CLI prints them.
const char *auxUpdateStateName(protocol::defs::AuxUpdateState state);
const char *auxUpdateErrorName(protocol::defs::AuxUpdateError error);
const char *auxUpdateKindName(protocol::defs::AuxUpdateKind kind); // `update` or `recovery`
// Why an update that ended in Error did; empty for any other state.
std::string auxUpdateProblem(const AuxUpdateStatus &status);

// Called with each status; returns false to cancel.
using AuxUpdateProgress = std::function<bool(const AuxUpdateStatus &)>;

struct AuxUpdateOptions
{
    bool allow_version_mismatch = false;
    // Throws Timeout after this long without any progress.
    std::chrono::milliseconds stall = std::chrono::seconds(30);
};

// The whole update of `node`'s aux, resuming one of the same image: BEGIN,
// the image, FINISH, and the new app's answer. `progress` is called with each
// status and returns false to cancel. Cancelling, or an error, ABORTs: an
// aux that was erased then waits in its bootloader, and the next update of
// the same image goes on where this one stopped. An ABORT that got no answer
// sets the error's outcome_unknown. The device must be disarmed.
AuxUpdateStatus auxUpdate(Client &client, protocol::aux_update::NodeRef node, const AuxImage &image,
                          const AuxUpdateOptions &options = {}, const AuxUpdateProgress &progress = {});

// Write `node`'s aux bootloader back through the STM32 ROM bootloader: for an
// aux whose bootloader is gone. `image` is the bootloader's; its version isn't
// compared. The app is left alone: auxUpdate() installs one if it is gone too.
// Every other aux on the bus is held in reset meanwhile. Cancelling, or an
// error, ABORTs, and leaves the aux without a bootloader: the next recovery
// starts over. Otherwise like auxUpdate().
struct AuxRecoverOptions
{
    std::chrono::milliseconds stall = std::chrono::minutes(2); // a sector's erase and read-back on a slow loop
};
AuxUpdateStatus auxRecover(Client &client, protocol::aux_update::NodeRef node, const AuxImage &image,
                           const AuxRecoverOptions &options = {}, const AuxUpdateProgress &progress = {});
} // namespace drivelink
