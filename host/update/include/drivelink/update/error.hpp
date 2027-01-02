#pragma once
#include <stdexcept>
#include <string>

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
};
// The fixed name of a code: `envelope`, `newer`, `no_key`, ... as in the README and in JSON output.
const char *codeName(Code code) noexcept;

class UpdateError : public std::runtime_error
{
  public:
    UpdateError(Code error_code, const std::string &message) : std::runtime_error(message), code(error_code) {}
    Code code;
    int http_status = 0; // of Server
};
} // namespace drivelink::update
