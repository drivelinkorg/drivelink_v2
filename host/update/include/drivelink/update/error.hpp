#pragma once
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace drivelink::update {
// Why an operation of this library failed. The first ten are the refusals of a channel index
// (packaging/channels/README.md, "What a reader does"), in the order of the checks.
enum class Code
{
    Envelope,
    Newer, // also a package record: update DriveLink first
    NoKey,
    UnknownKey,
    OldKey,
    Signature,
    Schema,
    Channel,
    Sequence,
    Content,
    Record,    // a package record that is wrong
    Package,   // a package's zip that is damaged or doesn't fit its record
    Image,     // not a firmware image of DriveLink
    Address,   // not an address this library downloads from
    Network,   // no connection, a cut or stalled one, or one that isn't trusted
    Server,    // the server answered with an error
    TooLarge,  // more bytes than expected
    WrongFile, // the download isn't the file that the index names
    Storage,   // the disk is full, or a file can't be written
    Cancelled,
    InUse, // DriveLink is open, or an update of it runs already
    Setup, // the app's setup didn't start, or can't work for this copy
    Denied,    // nobody gave the administrator's password
    Apt,       // apt didn't install the packages
    AptSource, // DriveLink's apt source is in a file that isn't DriveLink's alone
    // Of a plan and its run
    NoVersion,   // the index has no version, or no firmware, for what was asked
    Refused,     // the firmware doesn't fit; see the plan's assessment
    NeedsFirst,  // the user has to do something before it
    Armed,       // the device is armed
    OtherDevice, // the plan was made for another device
    NoGroup,     // every subscription group of the device is in use, and the auxes' versions need one
    Backup,      // the configuration couldn't be saved, so nothing was installed
    HeldBack,    // the new firmware runs unconfirmed, because something was lost in the update (distribution/D-42)
    Unverified,  // the firmware was written over a cable, but the board doesn't show that it runs
    // Of a board on a cable
    Port,      // its port can't be opened, or went away
    Driver,    // Windows has no driver for it that DriveLink can use
    NoBoard,   // no board in its loader answers
    OtherChip, // another chip than the firmware's
    Secured,   // secure boot, flash encryption or secure download mode is on (distribution/D-DU6-5)
    Flash,     // a part couldn't be written, or isn't right afterwards
};
// The fixed name of a code: `envelope`, `newer`, `no_key`, ... as in the README and in JSON output.
const char *codeName(Code code) noexcept;
std::optional<Code> codeFromName(std::string_view name) noexcept;
// What the user can do about it, in a sentence; empty when the message says it all.
std::string nextStep(Code code);

class UpdateError : public std::runtime_error
{
  public:
    UpdateError(Code error_code, const std::string &message) : std::runtime_error(message), code(error_code) {}
    Code code;
    int http_status = 0; // of Server
};
} // namespace drivelink::update
