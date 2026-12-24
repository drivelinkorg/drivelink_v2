#pragma once

// The STM32F411's ROM bootloader as a simulated aux runs it: ST's SPI
// (AN4286, protocol 1.1) and I2C (AN4221, protocol 1.1) framing over a flash
// in RAM. It knows Get ID, Read Memory, Write Memory and Erase Memory, and
// refuses every other command. Used by bus.sim and the ROM driver's tests.

#include <array>
#include <cstdint>
#include <span>

#include "fw_update/flash.hpp"

namespace mod_bus::sim {

class SimStm32Rom {
public:
    static constexpr uint8_t kAck = 0x79;
    static constexpr uint8_t kNack = 0x1F;
    static constexpr uint8_t kI2cBusy = 0x76;
    static constexpr uint8_t kSpiBusy = 0xA5;
    static constexpr uint8_t kSpiStart = 0x5A;

    /// `flash` starts at `base`, with the chip's sector 0.
    SimStm32Rom(fw_update::SectoredFlash &flash, uint32_t base, uint16_t product_id)
        : m_flash(flash), m_base(base), m_product_id(product_id)
    {
    }

    /// The chip came out of a reset with BOOT0 high.
    void reset(bool spi);

    /// SPI: one full-duplex byte.
    uint8_t clock(uint8_t mosi);
    /// I2C: one write or read transaction. False when it isn't acknowledged.
    bool write(std::span<const uint8_t> frame);
    bool read(std::span<uint8_t> out);

    // ---- Faults, for the tests ----

    bool readout_protected = false; ///< refuse all but Get ID
    bool silent = false;            ///< answer nothing
    unsigned skip_bytes = 0;        ///< SPI: lose this many bytes from the host
    unsigned skip_frames = 0;       ///< I2C: don't acknowledge this many transactions
    unsigned nacks = 0;             ///< refuse this many frames
    unsigned corrupt_reads = 0;     ///< flip a bit in this many Read Memory answers
    unsigned busy_polls = 0;        ///< stay busy this long after each write
    /// SPI: repeat the last ACK instead of the busy byte while working, as the
    /// older chips do (AN4286 §2.8).
    bool stale_acks = false;

    unsigned commands = 0;       ///< commands accepted
    unsigned protocol_errors = 0; ///< frames of a wrong length or checksum, or out of place

private:
    enum class Expect : uint8_t { Sync, Command, Address, ReadCount, Data, EraseCount, EraseSectors };

    void consume(std::span<const uint8_t> frame);
    void answer(bool ok, Expect next);
    /// The bytes the next frame has, once its length is known (0 = not yet).
    size_t frameBytes() const;
    /// Advance the flash work; true while it goes on.
    bool working();
    void program();

    fw_update::SectoredFlash &m_flash;
    uint32_t m_base;
    uint16_t m_product_id;
    bool m_spi = false;

    Expect m_expect = Expect::Command;
    uint8_t m_command = 0;
    uint32_t m_address = 0;
    std::array<uint8_t, 260> m_in{};
    size_t m_in_len = 0;

    // The answer under way: an ACK or NACK, then data, then a second ACK.
    bool m_answering = false;
    uint8_t m_reply = kAck;
    bool m_reply_seen = false; ///< SPI: the host has clocked it out
    bool m_first_poll = true;  ///< SPI: the first byte after a frame is a dummy
    std::array<uint8_t, 256> m_out{};
    size_t m_out_len = 0;
    size_t m_out_at = 0;
    bool m_out_started = false;
    bool m_ack_after = false; ///< Get ID ends with a second ACK
    bool m_program = false;   ///< Data arrived: program it, then answer
    unsigned m_wait = 0;
    unsigned m_erases = 0; ///< sectors still to erase
    std::array<uint8_t, 8> m_sectors{};
    bool m_erasing = false;
};

} // namespace mod_bus::sim
