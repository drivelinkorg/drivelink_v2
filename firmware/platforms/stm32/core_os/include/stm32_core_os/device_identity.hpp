#pragma once

// The parts of core_os::deviceIdentity() every STM32 target shares: the
// 96-bit UID and the build ID in hex. Each target supplies the version and
// where its build ID comes from (the H723's stamped app descriptor, the F411's
// GNU build ID note). No CMSIS header: the caller passes UID_BASE.

#include <cstddef>
#include <cstdint>
#include <span>

#include "core_os/device_identity.hpp"

namespace stm32_core_os {

inline constexpr std::size_t kUidBytes = 12;

/// Copies the 96-bit unique ID at `uid_base` into `out.id`.
inline void readUid(core_os::DeviceIdentity& out, std::uintptr_t uid_base) noexcept
{
    out.id_size = kUidBytes;
    const auto* uid = reinterpret_cast<const volatile uint8_t*>(uid_base);
    for (std::size_t i = 0; i < kUidBytes; ++i) {
        out.id[i] = uid[i];
    }
}

/// Writes up to 8 bytes as 16 lower-case hex digits into `out.build_id`.
inline void writeBuildIdHex(core_os::DeviceIdentity& out, std::span<const uint8_t> bytes) noexcept
{
    constexpr char hex[] = "0123456789abcdef";
    const std::size_t count = bytes.size() < (out.build_id.size() - 1) / 2 ? bytes.size()
                                                                          : (out.build_id.size() - 1) / 2;
    for (std::size_t i = 0; i < count; ++i) {
        out.build_id[2 * i] = hex[bytes[i] >> 4];
        out.build_id[2 * i + 1] = hex[bytes[i] & 15];
    }
}

} // namespace stm32_core_os
