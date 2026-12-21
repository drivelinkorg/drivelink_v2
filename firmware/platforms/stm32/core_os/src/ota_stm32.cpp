// The H723 OTA backend (M9a): uploads go to the NOR staging slot and the
// boot-state journal requests the install; the sector-0 loader installs,
// trials and rolls back (fw_update, multi_controller/D-139 to multi_controller/D-146). Logical slots are the
// journal's generation bit (multi_controller/D-140).

#include "core_os/ota.hpp"
#include "fw_update/app_update.hpp"
#include "stm32_core_os/core_os_stm32.hpp"
#include "stm32_core_os/storage.hpp"
#include "target/memory_map.hpp"

#include <cstring>
#include <optional>

namespace core_os {

namespace {
using fw_update::AppUpdate;
using fw_update::UpdateStatus;

// Backend error codes (Err); otaErrorCategory() names their category.
constexpr Err kErrNorUnavailable = -2001;
constexpr Err kErrIo = -2002;
constexpr Err kErrState = -2003;
constexpr Err kErrSize = -2004;
constexpr Err kErrImage = -2005;

OtaBootInfo s_boot{};  // The running image's ELF SHA and version (setRunningImage).

Err toErr(UpdateStatus status)
{
    switch (status) {
        case UpdateStatus::Ok:
            return kOk;
        case UpdateStatus::Io:
            return kErrIo;
        case UpdateStatus::InvalidState:
            return kErrState;
        case UpdateStatus::InvalidSize:
            return kErrSize;
        case UpdateStatus::BadImage:
            return kErrImage;
    }
    return kErrIo;
}

} // namespace

struct Ota::Impl {
    std::optional<AppUpdate> update;
    bool nor_seen = false;  // The NOR has answered a probe since boot.

    // Runs `op` on the AppUpdate under the NOR lock.
    template <typename Op>
    Err run(Op op)
    {
        struct Context {
            Impl* impl;
            Op* op;
            UpdateStatus status;
        } context{this, &op, UpdateStatus::Io};
        const bool answered = stm32_core_os::withUpdateStore(
            [](fw_update::Store& store, void* raw) {
                auto& c = *static_cast<Context*>(raw);
                if (!c.impl->update) {
                    c.impl->update.emplace(store, stm32_core_os::updateLayout(),
                                           target_stm32h723::mem::kAppFlashSize);
                }
                c.status = (*c.op)(*c.impl->update);
                return true;
            },
            &context);
        nor_seen = nor_seen || answered;
        return answered ? toErr(context.status) : kErrNorUnavailable;
    }
};

drivelink::protocol::defs::ErrorCategory otaErrorCategory(Err error)
{
    using Category = drivelink::protocol::defs::ErrorCategory;
    switch (error) {
        case kOk:
            return Category::Ok;
        case kErrNorUnavailable:
        case kErrIo:
            return Category::Io;
        case kErrState:
            return Category::InvalidState;
        case kErrSize:
        case kErrImage:
            return Category::InvalidArg;
        default:
            return Category::Fail;
    }
}

bool otaImageUnconfirmed()
{
    bool unconfirmed = true;  // A journal that cannot be read counts as unconfirmed.
    (void)stm32_core_os::withUpdateStore(
        [](fw_update::Store& store, void* raw) {
            auto& out = *static_cast<bool*>(raw);
            bool trial = false;
            if (AppUpdate::unconfirmed(store, stm32_core_os::updateLayout(), trial) == UpdateStatus::Ok) {
                out = trial;
            }
            return true;
        },
        &unconfirmed);
    return unconfirmed;
}

Ota::Ota() : m_impl(std::make_unique<Impl>()) {}
Ota::~Ota() = default;

Err Ota::info(OtaBootInfo &out)
{
    fw_update::SlotInfo slots;
    const Err err = m_impl->run([&](AppUpdate& up) { return up.info(slots); });
    out = s_boot;
    if (err == kErrNorUnavailable && !m_impl->nor_seen) {
        // A NOR that has never answered a probe since boot: report no update slot
        // (capacity 0), as before M9a (multi_controller/D-121), so OtaService refuses BEGIN
        // without entering Error and ARM stays available. Once the NOR has
        // answered, a failure reports the error, because the update state is
        // then unknown.
        out.running = out.selected = 0;
        out.pending = false;
        out.capacity = 0;
        return kOk;
    }
    if (err != kOk) {
        return err;
    }
    out.running = slots.running;
    out.selected = slots.selected;
    out.pending = slots.pending;
    out.capacity = slots.capacity;
    return kOk;
}

Err Ota::begin(uint32_t size) { return m_impl->run([&](AppUpdate& up) { return up.begin(size); }); }
Err Ota::write(std::span<const uint8_t> bytes) { return m_impl->run([&](AppUpdate& up) { return up.write(bytes); }); }
Err Ota::read(uint32_t offset, std::span<uint8_t> bytes)
{
    return m_impl->run([&](AppUpdate& up) { return up.read(offset, bytes); });
}
Err Ota::finish() { return m_impl->run([](AppUpdate& up) { return up.finish(); }); }
Err Ota::select() { return m_impl->run([](AppUpdate& up) { return up.select(); }); }
Err Ota::abort() { return m_impl->run([](AppUpdate& up) { return up.abort(); }); }
Err Ota::confirm() { return m_impl->run([](AppUpdate& up) { return up.confirm(); }); }

} // namespace core_os

namespace stm32_core_os {

void setRunningImage(const drivelink::protocol::Sha256Digest &elf, const char *version)
{
    core_os::s_boot.elf = elf;
    core_os::s_boot.version = {};
    std::strncpy(core_os::s_boot.version.data(), version, core_os::s_boot.version.size() - 1);
}

} // namespace stm32_core_os
