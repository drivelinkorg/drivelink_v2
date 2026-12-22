#include "i2c_sim/bus.hpp"

#include <algorithm>

namespace i2c_sim {

bool Bus::attach(uint8_t address, Device &device)
{
    if (address < 0x08 || address > 0x77 || m_count == m_slots.size() || slot(address) != nullptr) {
        return false;
    }
    m_slots[m_count++] = {&device, address};
    return true;
}

Bus::Slot *Bus::slot(uint8_t address)
{
    for (size_t i = 0; i < m_count; ++i) {
        if (m_slots[i].address == address) {
            return &m_slots[i];
        }
    }
    return nullptr;
}

Device *Bus::find(uint8_t address)
{
    Slot *s = slot(address);
    return s != nullptr ? s->device : nullptr;
}

core_os::Err Bus::transfer(uint8_t address, std::span<const uint8_t> tx, std::span<uint8_t> rx)
{
    if (m_held) {
        return kTimeout;
    }
    Slot *s = slot(address);
    if (s == nullptr || !s->plugged || tx.empty()) {
        return kNack;
    }
    if (s->failures != 0U) {
        --s->failures;
        return s->failure;
    }
    const auto err = rx.empty() ? s->device->write(tx.front(), tx.subspan(1)) : s->device->read(tx.front(), rx);
    if (err == core_os::kOk || err == kTimeout) {
        return err;
    }
    return kNack;
}

void Bus::sleep(uint32_t ms)
{
    for (size_t i = 0; i < m_count; ++i) {
        m_slots[i].device->sleep(ms);
    }
}

bool Bus::failNext(uint8_t address, unsigned count, core_os::Err err)
{
    Slot *s = slot(address);
    if (s == nullptr) {
        return false;
    }
    s->failures = std::min(count, kMaxFailures);
    s->failure = err;
    return true;
}

bool Bus::unplug(uint8_t address)
{
    Slot *s = slot(address);
    if (s == nullptr) {
        return false;
    }
    s->plugged = false;
    return true;
}

bool Bus::replug(uint8_t address)
{
    Slot *s = slot(address);
    if (s == nullptr) {
        return false;
    }
    if (!s->plugged) {
        s->plugged = true;
        s->failures = 0;
        s->device->powerOn();
    }
    return true;
}

bool Bus::reset(uint8_t address)
{
    Device *d = find(address);
    if (d == nullptr) {
        return false;
    }
    d->spontaneousReset();
    return true;
}

} // namespace i2c_sim
