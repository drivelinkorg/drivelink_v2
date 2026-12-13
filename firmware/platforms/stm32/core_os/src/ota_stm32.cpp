// The H723 has no update slot until M9 (D-121): info() reports capacity 0 and
// nothing pending, so OtaService answers STATUS Idle and refuses BEGIN with
// InvalidArgument/Unsupported. The operations an Idle service could still reach succeed
// without effect; the rest refuse.

#include "core_os/ota.hpp"
#include "stm32_core_os/core_os_stm32.hpp"

#include <cstring>

namespace core_os {

struct Ota::Impl {};

namespace {
constexpr Err kUnsupported = -1;
OtaBootInfo s_boot{}; // running 0, selected 0, nothing pending, capacity 0
} // namespace

drivelink::protocol::defs::ErrorCategory otaErrorCategory(Err error)
{
    using Category = drivelink::protocol::defs::ErrorCategory;
    return error == kOk ? Category::Ok : Category::NotSupported;
}

bool otaImageUnconfirmed() { return false; }

Ota::Ota() : m_impl(std::make_unique<Impl>()) {}
Ota::~Ota() = default;

Err Ota::info(OtaBootInfo &out)
{
    out = s_boot; // running 0, selected 0, not pending, capacity 0
    return kOk;
}
Err Ota::begin(uint32_t) { return kUnsupported; }
Err Ota::write(std::span<const uint8_t>) { return kUnsupported; }
Err Ota::read(uint32_t, std::span<uint8_t>) { return kUnsupported; }
Err Ota::finish() { return kUnsupported; }
Err Ota::select() { return kUnsupported; }
Err Ota::abort() { return kOk; }
Err Ota::confirm() { return kOk; }

} // namespace core_os

namespace stm32_core_os {

void setRunningImage(const drivelink::protocol::Sha256Digest &elf, const char *version)
{
    core_os::s_boot.elf = elf;
    core_os::s_boot.version = {};
    std::strncpy(core_os::s_boot.version.data(), version, core_os::s_boot.version.size() - 1);
}

} // namespace stm32_core_os
