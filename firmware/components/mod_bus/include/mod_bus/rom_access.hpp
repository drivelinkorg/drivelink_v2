#pragma once

/// What a bus offers for recovering an aux through its STM32 ROM bootloader
/// (aux controller design §8): the shared BOOT0 output, transfers in the
/// ROM's own framing, and the rule that every other aux on the bus is held in
/// reset meanwhile. A bus hands it out through `Bus::romAccess()`.
///
/// One node claims the bus. The others see `claimedByOther()` at their next
/// tick, hold their aux in reset, stop exchanging and confirm with `held()`;
/// the claimant raises BOOT0 only once `othersHeld()`. All of them share the
/// bus's loop, so this is plain data.
///
/// `join()` runs at a node's start; `ready()` and `boot0Wired()` don't change
/// after that and may be read from any context. The rest belongs to the loop.
/// Nothing here allocates or blocks longer than one bus exchange.

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core_os/types.hpp"

namespace mod_bus {

struct Exchange;

/// A chip's ROM bootloader, and where the aux bootloader lives in its flash.
struct RomChip {
    uint8_t mcu_kind = 0;     ///< hwcaps::McuKind, as an image names it
    uint16_t product_id = 0;  ///< what the ROM's Get ID answers
    uint32_t flash_base = 0;
    uint8_t sectors = 0;      ///< the aux bootloader's, from sector 0, all of one size
    uint32_t bytes = 0;       ///< their size
};

class RomAccess {
public:
    RomAccess() = default;
    RomAccess(const RomAccess &) = delete;
    RomAccess &operator=(const RomAccess &) = delete;

    // ---- Start ----

    /// `node` started on this bus; `resettable` when its NRST is wired.
    void join(uint8_t node, bool resettable)
    {
        m_nodes.set(node);
        m_resettable.set(node, resettable);
    }

    // ---- Any context after the start ----

    /// BOOT0 is wired, and the bus is set to what the ROM can speak.
    virtual bool boot0Wired() const = 0;
    /// Every aux that joined can be held in reset, `node`'s too.
    bool ready(uint8_t node) const { return m_nodes.test(node) && (m_nodes & ~m_resettable).none(); }
    /// The chip a simulated bus's auxes stand for; null on hardware.
    virtual const RomChip *simulatedChip() const { return nullptr; }

    // ---- The claim (the loop) ----

    bool claim(uint8_t node)
    {
        if (m_claimed) {
            return false;
        }
        m_claimed = true;
        m_claimant = node;
        m_held.reset();
        return true;
    }
    /// BOOT0 goes low and the bus is the auxes' again. Only once no transfer
    /// is pending.
    void release()
    {
        (void)setBoot0(false);
        m_claimed = false;
    }
    bool claimed() const { return m_claimed; }
    bool claimedByOther(uint8_t node) const { return m_claimed && m_claimant != node; }
    /// `node`'s aux is held in reset and its last exchange has ended.
    void held(uint8_t node) { m_held.set(node); }
    bool othersHeld() const
    {
        auto waiting = m_nodes & ~m_held;
        waiting.reset(m_claimant);
        return waiting.none();
    }

    // ---- The claimant (the loop) ----

    [[nodiscard]] virtual core_os::Err setBoot0(bool high) = 0;
    /// Start one ROM transfer. SPI: full duplex, `tx.size() == rx_len`, any
    /// length, slow enough for the ROM. I2C: a write (`rx_len` 0) or a read
    /// (`tx` empty) at the ROM's address. False when none can start now.
    virtual bool startRom(std::span<const uint8_t> tx, size_t rx_len) = 0;
    /// The last ROM transfer. `rx` stays valid until the next startRom().
    virtual Exchange pollRom() = 0;
    /// The most data bytes of one ROM read or write (at most 256, a multiple of 4).
    virtual size_t romBlockBytes() const = 0;

protected:
    ~RomAccess() = default;
    uint8_t claimant() const { return m_claimant; }

private:
    static constexpr size_t kNodeIds = 128;
    std::bitset<kNodeIds> m_nodes;
    std::bitset<kNodeIds> m_resettable;
    std::bitset<kNodeIds> m_held;
    uint8_t m_claimant = 0;
    bool m_claimed = false;
};

} // namespace mod_bus
