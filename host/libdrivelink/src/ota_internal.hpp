#pragma once

#include "drivelink/error.hpp"

namespace drivelink {

/// The request may have been applied although no usable reply came, and this
/// connection can still ask STATUS: a lost reply or a malformed one. Not a
/// closed connection or a device that rebooted, where STATUS answers for
/// something else.
inline bool settledByStatus(const Error &error)
{
    return error.kind == ErrorKind::Timeout ||
           (error.kind == ErrorKind::Protocol && error.outcome_unknown && !error.boot_changed);
}

} // namespace drivelink
