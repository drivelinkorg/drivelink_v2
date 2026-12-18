#pragma once

/// Pure helpers behind an aux's HELLO identity: the firmware version from
/// its version string, and the per-boot session id.

#include <cstdint>

namespace drivelink::aux_common {

struct Version {
    uint16_t major = 0;
    uint16_t minor = 0;
    uint16_t patch = 0;
};

/// Parse "MAJOR.MINOR.PATCH" with an optional suffix starting at '+' or '-'
/// ("0.2.1+gabc1234.dirty"). False (and `out` untouched) for anything else
/// or a part above 65535.
constexpr bool parseVersion(const char *text, Version &out)
{
    if (text == nullptr) {
        return false;
    }
    uint32_t parts[3] = {0, 0, 0};
    const char *p = text;
    for (int i = 0; i < 3; ++i) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        uint32_t value = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10U + static_cast<uint32_t>(*p - '0');
            if (value > 0xFFFFU) {
                return false;
            }
            ++p;
        }
        parts[i] = value;
        if (i < 2) {
            if (*p != '.') {
                return false;
            }
            ++p;
        }
    }
    if (*p != '\0' && *p != '+' && *p != '-') {
        return false;
    }
    out = {static_cast<uint16_t>(parts[0]), static_cast<uint16_t>(parts[1]), static_cast<uint16_t>(parts[2])};
    return true;
}

/// The session id for this boot: from `random`, never 0 and never
/// `previous` (the last boot's id, when the target kept it across the
/// reset, 0 otherwise), so a
/// DriveLink that saw the last boot always sees a new session.
constexpr uint16_t nextSessionId(uint16_t previous, uint32_t random)
{
    uint16_t id = static_cast<uint16_t>(random & 0xFFFFU);
    if (id == 0 || id == previous) {
        id = static_cast<uint16_t>(random >> 16U);
    }
    while (id == 0 || id == previous) {
        id = static_cast<uint16_t>(id + 1U);
    }
    return id;
}

} // namespace drivelink::aux_common
