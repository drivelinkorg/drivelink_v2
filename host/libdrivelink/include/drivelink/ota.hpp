#pragma once
#include "drivelink/client.hpp"
#include <chrono>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// The OTA update workflow after the upload: reboot, reconnect, identity check
// and CONFIRM ([ota.md](../../../../docs/protocol/ota.md)). The CLI runs it
// synchronously through otaUpdate(); the GUI runs the same steps on its own
// connection, which owns the reboot expectation and the reconnect window.
namespace drivelink {
// A validated application image and its embedded DriveLink descriptor.
struct OtaImage
{
    Bytes bytes;
    protocol::Sha256Digest elf_sha256{}; // the build identity
    protocol::Sha256Digest sha256{};     // the whole file, as BEGIN declares it
    protocol::PlatformIdentity platform;
    std::string version, project, date, time, idf_version;
    std::string image; // the image name from its app descriptor (`esp32s3-r8-xip`)
    std::string buildId() const; // first eight ELF bytes in hex, as GET_INFO reports
};
// Throws Usage for a file that is not a complete application .bin.
OtaImage describeOtaImage(Bytes bytes);
OtaImage loadOtaImage(const std::string &utf8_path);
// A warning when the file is a different image (`esp32s3-r2-xip`) from the one
// the device runs (`esp32s3-r8-xip`); empty when they match or the device
// reports none. The upload is still allowed: a wrong XiP image fails at boot
// and the bootloader rolls back.
std::string otaImageWarning(const OtaImage &image, const DeviceInfo &info);

// What the device runs after the candidate's reboot, compared with the
// candidate. Only Confirmable and Confirmed match the uploaded build cleanly;
// HeldBack matches the build too, but something was lost in the update
// (OtaHold), and only the user may confirm it.
enum class OtaBoot
{
    Confirmable,   // the candidate runs, pending confirmation
    Confirmed,     // the candidate runs and is already confirmed
    HeldBack,      // the candidate runs pending confirmation, and OtaConfirmation::holds says what was lost
    NotCommitted,  // the old slot still runs with the image in Ready/Error
    RolledBack,    // the old slot runs again, idle: the candidate never stayed
    Mismatch       // anything else; never confirm
};
// What an update can lose (distribution/D-42). The old image still has it, so a reset brings it back.
enum class OtaHold : uint8_t
{
    LayoutInvalid, // the saved layout has an entry that the new image refuses
    ConfigLost,    // the saved configuration wasn't loaded: the factory layout runs
    ModuleFailed   // a module fails that ran before
};
// For people and, as in the CLI's JSON, for programs.
std::string otaHoldReason(OtaHold hold);
std::string otaHoldName(OtaHold hold);
// What the device showed before the upload or after the reboot.
struct OtaHealth
{
    bool layout_invalid = false;
    bool config_loaded = false; // at its last boot
    bool config_failed = false; // it reported ConfigLoadFailed since then; read after the reboot only
    uint8_t running_instances = 0;
    // (type, instance) by state; `listed` is false for an update-only device
    // (DeviceInfo::update_only), which tells only how many run.
    using Ids = std::vector<std::pair<uint8_t, uint8_t>>;
    bool listed = false;
    Ids running{}, failed{};
};
// The device before an upload: GET_INFO and the list of instances.
OtaHealth readOtaHealth(Client &client, const DeviceInfo &info);
std::vector<OtaHold> otaHolds(const OtaHealth &before, const OtaHealth &after);
// What the user should know before an update of an update-only device; empty for any other.
std::string otaOlderWarning(const DeviceInfo &info);

struct OtaCandidate
{
    protocol::Sha256Digest elf_sha256{};
    uint8_t previous_slot = 0; // running slot before the upload
    protocol::PlatformIdentity platform;
    OtaHealth before{};        // the device before the upload
};
OtaBoot classifyOtaBoot(const OtaCandidate &candidate, const DeviceInfo &info, const OtaStatus &status);
// The CLI's message for a verdict that must not be confirmed (empty otherwise).
std::string otaBootProblem(OtaBoot verdict, const std::vector<OtaHold> &holds = {});

// REBOOT after FINISH. A reply is acceptance only; a timeout, a lost link or a
// Boot that interrupted the request leaves the outcome uncertain. Refusals and
// other errors throw. Never call this twice for one update.
enum class OtaReboot { Accepted, Uncertain };
OtaReboot requestOtaReboot(Client &client);

// How much longer than an ordinary reboot the REBOOT of an update may take on
// `platform`. An H723's loader first copies the old app to the external flash, then
// programs the new one. With a small old app and a new one near the slot capacity,
// 35 s from the reboot to the CONFIRM were measured; two apps near the capacity are
// estimated at 50 s. A roll back only programs the old app and needs less. An
// ESP32-S3 starts the other slot at once.
std::chrono::milliseconds otaInstallAllowance(const protocol::PlatformIdentity &platform);

// Reads GET_INFO (core version check) and STATUS, classifies them, compares the
// device's health with the one before and, only for Confirmable (or HeldBack
// when `allow_held` is true) with `confirm`, sends CONFIRM once and rechecks the identity.
// A timed-out CONFIRM is reconciled through STATUS: still pending throws
// Timeout ("confirmation uncertain", with outcome_unknown and family/op of
// CONFIRM); a changed identity throws Protocol.
// `cancelled` is asked just before CONFIRM and throws Usage when true.
struct OtaConfirmation
{
    OtaBoot verdict = OtaBoot::Mismatch;
    DeviceInfo info;
    OtaStatus status;
    bool confirmed = false; // the running candidate is confirmed now
    std::vector<OtaHold> holds; // for HeldBack
};
OtaConfirmation confirmOtaCandidate(Client &client, const OtaCandidate &candidate, bool confirm,
                                    const std::function<bool()> &cancelled = {},
                                    bool allow_held = false);

// Whether the library can update a main of this core version over its link: its own version, or an older
// one that update mode knows (SessionOptions::update_mode).
bool updatesCore(uint8_t core);

// The whole synchronous workflow on its own sessions (the CLI's ota-upload):
// upload and FINISH, REBOOT once, reconnect for `reconnect_window` plus the image's
// otaInstallAllowance(), identity check, CONFIRM. Throws with the CLI's recovery messages. As the CLI always
// did, an uncertain CONFIRM is reconciled within the window by reconnecting
// and checking again; CONFIRM is idempotent. REBOOT is never repeated.
// It sets SessionOptions::update_mode, so it also updates devices of older core versions.
struct OtaUpdateOptions
{
    bool upload_only = false;
    bool confirm = true;
    uint8_t window = 4;
    std::chrono::milliseconds reconnect_window{30000};
    // A candidate that lost something (OtaHold) is returned unconfirmed, with its `holds`. Otherwise that throws.
    bool return_held = false;
    // Called before the upload with otaImageWarning() and with otaOlderWarning(), when they are set.
    std::function<void(const std::string &)> warning{};
};
struct [[nodiscard]] OtaUpdateResult
{
    OtaStatus status;
    bool rebooted = false;
    bool confirmed = false;
    std::vector<OtaHold> holds; // what the unconfirmed candidate lost
    std::string image_warning; // otaImageWarning() before the upload
    std::string older_warning; // otaOlderWarning() before the upload
};
OtaUpdateResult otaUpdate(const std::string &endpoint, const SessionOptions &options, const OtaImage &image,
                          const OtaUpdateOptions &update, const std::function<bool(const OtaProgress &)> &progress = {},
                          const std::function<bool()> &cancelled = {});
} // namespace drivelink
