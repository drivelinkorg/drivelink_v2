#pragma once
// A byte-level I2C bus with one slave for the H723 model: it raises the ISR flags
// that the peripheral would, calls the driver's interrupt entry points and checks
// that the driver serves each flag before the bus moves on. It also is the driver's
// task notification: waiting runs the bus. For one test file of a program.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "stm32_i2c/i2c_regs.hpp"
#include "stm32_i2c/master.hpp"
#include "stm32h7xx.h"

namespace i2c_bus {

using namespace stm32_i2c::regs;

struct StartLog {
    uint8_t address = 0;
    bool read = false;
    uint32_t nbytes = 0;
    bool reload = false;
    bool autoend = false;
    bool tx_preloaded = false; ///< a write phase found its first byte in TXDR (ES0491 §2.18.4)
};

/// The bus, the slave and the peripheral's sequencing for the unit under test.
struct BusModel {
    I2C_TypeDef *i2c = nullptr;
    uint8_t unit = 0;

    // The slave.
    uint8_t slave_address = 0x28;
    std::vector<uint8_t> received;   ///< bytes the slave acknowledged
    std::vector<uint8_t> to_send;    ///< bytes the slave returns on reads
    size_t send_pos = 0;
    int nack_received_at = -1;       ///< NACK the data byte that would be received[this]
    int stall_at = -1;               ///< the bus stops before the byte with this wire index
    int berr_at = -1;                ///< a spurious BERR before the byte with this wire index
    int arlo_at = -1;                ///< arbitration lost at the byte with this wire index

    // The peripheral.
    bool active = false;
    bool address_phase = false;
    bool reading = false;
    uint32_t left = 0;
    bool reload = false;
    bool autoend = false;
    bool stop_pending = false;
    bool txdr_full = false;
    uint8_t txdr = 0;
    int wire_index = 0;

    // What happened.
    std::vector<StartLog> starts;
    unsigned stops_requested = 0;
    unsigned txdr_flushes = 0;
    unsigned stopf_raised = 0;
    unsigned irqs = 0;
    bool notified = false;
    unsigned waits = 0;
    unsigned stray_wakes = 0;        ///< waits that end notified before the bus moves
    bool complete_after_wait = false; ///< the next wait times out, then the transfer completes
    std::string violation;
};

inline BusModel bus;
inline int task_token = 0;

inline bool pe() { return (bus.i2c->CR1.value & kCr1Pe) != 0U; }
inline uint32_t &isr() { return bus.i2c->ISR.value; }

inline void irq(bool error)
{
    ++bus.irqs;
    if (error) {
        stm32_i2c::errorIrq(bus.unit);
    } else {
        stm32_i2c::eventIrq(bus.unit);
    }
}

inline void raise(uint32_t flags, bool error = false)
{
    isr() |= flags;
    if ((flags & kIsrStopf) != 0U) { ++bus.stopf_raised; }
    irq(error);
}

/// NACK: the master sends STOP by itself (RM0468).
inline void nack()
{
    bus.active = false;
    raise(kIsrNackf);
    if ((isr() & kIsrNackf) != 0U) { bus.violation = "NACKF not cleared"; }
    raise(kIsrStopf);
}

/// Move the bus until the master is notified, waits on the driver, or stalls.
inline void run()
{
    for (int guard = 0; guard < 100'000 && !bus.notified && bus.violation.empty(); ++guard) {
        if (!pe()) { return; }
        if (bus.stall_at >= 0 && bus.wire_index >= bus.stall_at) { return; }
        if (bus.stop_pending) {
            bus.stop_pending = false;
            bus.active = false;
            raise(kIsrStopf);
            continue;
        }
        if (!bus.active) { return; }
        if (bus.address_phase) {
            bus.address_phase = false;
            bus.i2c->CR2.value &= ~kCr2Start; // the address is out
            if (bus.starts.back().address != bus.slave_address) { nack(); }
            continue;
        }
        if (bus.left == 0U) {
            if (bus.reload) {
                raise(kIsrTcr);
                if ((isr() & kIsrTcr) != 0U) { bus.violation = "TCR not served"; }
            } else if (bus.autoend) {
                bus.active = false;
                raise(kIsrStopf);
            } else {
                bus.active = false;
                raise(kIsrTc);
                if ((isr() & kIsrTc) != 0U) { bus.violation = "TC not served"; }
            }
            continue;
        }
        if (bus.wire_index == bus.berr_at) { raise(kIsrBerr, true); }
        if (bus.wire_index == bus.arlo_at) {
            bus.active = false; // the other master has the bus; no STOP from us
            raise(kIsrArlo, true);
            return;
        }
        if (!bus.reading) {
            if (!bus.txdr_full) {
                raise(kIsrTxis | kIsrTxe);
                if (!bus.txdr_full) {
                    bus.violation = "TXIS not served";
                    return;
                }
            }
            const uint8_t byte = bus.txdr;
            bus.txdr_full = false;
            isr() |= kIsrTxe;
            ++bus.wire_index;
            --bus.left;
            if (static_cast<int>(bus.received.size()) == bus.nack_received_at) {
                nack();
                continue;
            }
            bus.received.push_back(byte);
        } else {
            if ((isr() & kIsrRxne) != 0U) {
                bus.violation = "RXNE not served";
                return;
            }
            bus.i2c->RXDR.value = bus.send_pos < bus.to_send.size() ? bus.to_send[bus.send_pos++] : 0xFFU;
            ++bus.wire_index;
            --bus.left;
            if (bus.left == 0U && bus.reload) {
                // The last byte of a chunk and TCR in one interrupt.
                raise(kIsrRxne | kIsrTcr);
                if ((isr() & kIsrTcr) != 0U) { bus.violation = "TCR not served"; }
            } else {
                raise(kIsrRxne);
            }
            if ((isr() & kIsrRxne) != 0U) { bus.violation = "RXNE not served"; }
        }
    }
}

/// The bus on the chip's side: what it does on the driver's writes.
struct BusLink : h7_model::Outside {
    void i2cReset(I2C_TypeDef &i2c) override
    {
        if (&i2c != bus.i2c) { return; }
        bus.active = false;
        bus.stop_pending = false;
        bus.txdr_full = false;
    }
    void i2cCr2(I2C_TypeDef &i2c, uint32_t value) override
    {
        if (&i2c != bus.i2c) { return; }
        const uint32_t nbytes = (value & kCr2Nbytes) >> kCr2NbytesPos;
        if ((value & kCr2Start) != 0U) {
            // The model sets BUSY only for a stale one: the START then waits for a bus that never gets free.
            if ((i2c.ISR.value & kIsrBusy) != 0U) { return; }
            StartLog log;
            log.address = static_cast<uint8_t>((value >> 1U) & 0x7FU);
            log.read = (value & kCr2RdWrn) != 0U;
            log.nbytes = nbytes;
            log.reload = (value & kCr2Reload) != 0U;
            log.autoend = (value & kCr2Autoend) != 0U;
            log.tx_preloaded = !log.read && bus.txdr_full;
            bus.starts.push_back(log);
            bus.active = true;
            bus.address_phase = true;
            bus.reading = log.read;
            bus.left = nbytes;
            bus.reload = log.reload;
            bus.autoend = log.autoend;
            i2c.ISR.value &= ~kIsrTc;
        } else if ((value & kCr2Stop) != 0U) {
            ++bus.stops_requested;
            bus.stop_pending = true;
            i2c.ISR.value &= ~kIsrTc;
        } else if ((i2c.ISR.value & kIsrTcr) != 0U) {
            // Writing NBYTES clears TCR and goes on with the next chunk.
            bus.left = nbytes;
            bus.reload = (value & kCr2Reload) != 0U;
            bus.autoend = (value & kCr2Autoend) != 0U;
            i2c.ISR.value &= ~kIsrTcr;
        }
    }
    void i2cFlushed(I2C_TypeDef &i2c) override
    {
        if (&i2c != bus.i2c) { return; }
        bus.txdr_full = false;
        ++bus.txdr_flushes;
    }
    void i2cTxdr(I2C_TypeDef &i2c, uint8_t byte) override
    {
        if (&i2c != bus.i2c) { return; }
        bus.txdr_full = true;
        bus.txdr = byte;
    }
};
inline BusLink bus_link;

/// A bus with nothing on it yet, at `unit`.
inline void connect(I2C_TypeDef &i2c, uint8_t unit)
{
    bus = BusModel{};
    bus.i2c = &i2c;
    bus.unit = unit;
}

} // namespace i2c_bus

// -- the task notification, on the model ------------------------------------

void *stm32_i2c::os::currentTask() noexcept { return &i2c_bus::task_token; }
void stm32_i2c::os::clearNotify() noexcept { i2c_bus::bus.notified = false; }

bool stm32_i2c::os::waitNotify(uint32_t) noexcept
{
    ++i2c_bus::bus.waits;
    if (i2c_bus::bus.stray_wakes != 0U) {
        --i2c_bus::bus.stray_wakes;
        return true;
    }
    i2c_bus::run();
    if (i2c_bus::bus.complete_after_wait) {
        i2c_bus::bus.complete_after_wait = false;
        return false; // the notification stays set, as the interrupt came after the wait
    }
    const bool got = i2c_bus::bus.notified;
    i2c_bus::bus.notified = false;
    return got;
}

void stm32_i2c::os::notifyFromIsr(void *task) noexcept
{
    if (task == &i2c_bus::task_token) { i2c_bus::bus.notified = true; }
}
