#pragma once
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/identity_codec.hpp"
#include "drivelink/types.hpp"
#include <span>
#include <string>

// The core versions that the library can update a device from (distribution/D-1).
// A PR that raises core_wire::kVersion adds the version before it here, with
// frames recorded from its firmware in host/test/older_core_frames.hpp.
namespace drivelink::detail
{
// What the update messages of one core version look like.
struct CoreVersion
{
    uint8_t core = 0, diag = 0;
    bool reboot_to_loader = false;    // it has SYSTEM REBOOT_TO_LOADER
    bool info_has_platform = false;   // GET_INFO: a length before the device ID, and the identity after link_trial_ms
    bool status_has_category = false; // OTA STATUS: error_category before backend_error
    bool backend_has_body = false;    // an OtaBackend refusal says what failed
    protocol::PlatformIdentity platform; // of every device with it, when GET_INFO doesn't say
};
const CoreVersion &currentCore();
// An older version that can be updated, or nullptr.
const CoreVersion *findOlderCore(uint8_t version);
// Whether this is the diag version of any of them.
bool knownDiag(uint8_t version);

// The bodies of accepted replies. They throw Error{Protocol} for anything but a whole valid one.
DeviceInfo decodeInfo(std::span<const uint8_t> body, const CoreVersion &version);
OtaStatus decodeOtaStatus(std::span<const uint8_t> body, const CoreVersion &version, uint16_t max_payload);

// Whether update mode may send a request to a device of an older version.
bool updateModeAllows(const CoreVersion &version, uint8_t family, uint8_t op);

// Whether a core_response payload refuses a request because the device has
// another core version than `asked`. Such a device reads nothing after the version, so it
// can't echo the sequence ID, family or op (docs/protocol/core.md, Messages).
// The version byte is always the device's own, so a late refusal is still true.
inline bool refusesCoreVersion(const uint8_t *payload, size_t len, uint8_t asked)
{
    return len >= protocol::core_wire::kResponseHeader && payload[0] != asked && payload[2] == 0xFF &&
           payload[3] == 0xFF;
}
std::string incompatibleCore(uint8_t peer);
std::string notInUpdateMode(const CoreVersion &version);
} // namespace drivelink::detail
