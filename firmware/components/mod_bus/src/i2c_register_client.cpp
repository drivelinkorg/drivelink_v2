#include "mod_bus/i2c_register_client.hpp"

#include <algorithm>
#include <array>

#include "core/instance.hpp"

namespace mod_bus {

core_os::Err I2cRegisterClient::read(uint8_t reg, std::span<uint8_t> out)
{
    return m_bus->transferRegisters(m_address, {&reg, 1}, out);
}

core_os::Err I2cRegisterClient::write(uint8_t reg, std::span<const uint8_t> bytes)
{
    std::array<uint8_t, 1 + kMaxRegisterWriteBytes> tx{}; // register, then the payload
    if (bytes.empty() || bytes.size() > kMaxRegisterWriteBytes) {
        return -1;
    }
    tx[0] = reg;
    std::ranges::copy(bytes, tx.begin() + 1);
    return m_bus->transferRegisters(m_address, {tx.data(), bytes.size() + 1}, {});
}

I2cRegisters *resolveI2cRegisters(const core::InstanceContext &ctx, uint16_t ref_id)
{
    auto *target = ctx.ref(ref_id);
    return target ? static_cast<I2cRegisters *>(target->queryInterface(kI2cRegistersInterface)) : nullptr;
}

} // namespace mod_bus
