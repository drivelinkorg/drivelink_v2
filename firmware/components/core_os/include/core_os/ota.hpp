#pragma once
#include "core_os/types.hpp"
#include "drivelink/protocol/sha256.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include <memory>
#include <span>

namespace core_os {
class Ota;
namespace native { void failOtaOperation(Ota &, const char *); void rebootOta(Ota &); }
struct OtaBootInfo {
    uint8_t running = 0, selected = 0;
    bool pending = false;
    uint32_t capacity = 0;
    drivelink::protocol::Sha256Digest elf{};
    std::array<char,33> version{};
};
// The running image waits for its confirmation (or that cannot be told). At
// boot, before an Ota exists.
bool otaImageUnconfirmed();
drivelink::protocol::defs::ErrorCategory otaErrorCategory(Err error);
// One config caller. The platform owns image validation and boot selection.
// Setup/BEGIN may allocate; all chunk scratch belongs to the caller.
class Ota {
public:
    Ota();
    ~Ota();
    Ota(const Ota &) = delete;
    Ota &operator=(const Ota &) = delete;
    [[nodiscard]] Err info(OtaBootInfo &out);
    [[nodiscard]] Err begin(uint32_t size);
    [[nodiscard]] Err write(std::span<const uint8_t> bytes);
    [[nodiscard]] Err read(uint32_t offset, std::span<uint8_t> bytes);
    [[nodiscard]] Err finish(); // validates image, frees upload handle, does not select it
    [[nodiscard]] Err select(); // selects validated candidate
    [[nodiscard]] Err abort();  // closes prepared upload; refuses a committed boot selection
    [[nodiscard]] Err confirm();
    struct Impl;
private:
    friend void native::failOtaOperation(Ota &, const char *);
    friend void native::rebootOta(Ota &);
    std::unique_ptr<Impl> m_impl;
};
}
