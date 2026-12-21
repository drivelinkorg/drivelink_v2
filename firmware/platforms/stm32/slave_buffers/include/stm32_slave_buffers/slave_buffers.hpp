#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

/// Who owns each buffer of a double-buffered STM32 slave: the SPI v1 slave's
/// DMA (Phase 9c, aux_controller/D-17) and the I2C v1 slave's interrupts (Phase 9d, aux_controller/D-18).
/// Pure: no registers, tested natively. A driver calls it from its
/// interrupts and, with interrupts masked, from the task; it never blocks or
/// allocates. An "exchange's end" is where the driver hands the request
/// over: the rising NSS edge on SPI, the read-address match on I2C.
///
/// - TX: two buffers. One is in flight (the driver's), never written. The task
///   writes the other (`beginWrite()`), then marks it ready
///   (`commitWrite()`); the next arm sends the ready one and frees the old,
///   whether that arm is an exchange's end or a re-arm between exchanges
///   (`swapTx()`). With nothing new ready, the in-flight reply goes out
///   again. A ready buffer the next arm hasn't taken yet may be written
///   again (the newest reply wins).
/// - RX: two buffers. One is in flight; at the end of an exchange it is
///   handed to the task, which takes it, reads it and releases it. A frame
///   the task hasn't taken by the next exchange's end is replaced (an
///   overrun); if the task still holds the other buffer, the newest frame is
///   dropped instead (also an overrun).
namespace stm32_slave_buffers {

inline constexpr uint8_t kNoBuffer = 0xFF;

/// Copy `reply` into a TX `buffer` for an exchange that may clock up to
/// `rx_capacity` bytes: the length both DMA streams run is the larger of
/// the two, rounded up to 4 and at most the buffer, and every byte past the
/// reply is zero (aux_controller implementation notes: a master that clocks
/// more reads bytes that fail every frame check). Returns that length.
size_t fillTx(std::span<uint8_t> buffer, std::span<const uint8_t> reply, size_t rx_capacity) noexcept;

class SlaveBuffers {
public:
    enum class Tx : uint8_t { Free, Writing, Ready, InFlight };
    enum class Rx : uint8_t { Free, InFlight, Handed, Taken };

    /// What to arm: the TX and RX buffers and the length both DMA streams
    /// run for (the TX buffer's). `tx == kNoBuffer`: nothing to arm.
    struct Armed {
        uint8_t tx = kNoBuffer;
        uint8_t rx = kNoBuffer;
        uint16_t length = 0;
        bool repeat = false; ///< the TX buffer goes out again (no newer reply)
    };

    /// The end of an exchange.
    struct Finish {
        Armed next;
        bool handed = false;  ///< a frame waits for the task
        bool overrun = false; ///< a frame was dropped
    };

    /// A handed frame.
    struct Frame {
        uint8_t rx = kNoBuffer;
        uint16_t length = 0;
        int64_t end_us = 0;
    };

    // --- Task side (interrupts masked) ---

    /// A TX buffer the task may write (not in flight), now `Writing`;
    /// kNoBuffer if the task already writes one.
    uint8_t beginWrite();
    /// The buffer `beginWrite()` gave holds a reply of `length` bytes.
    void commitWrite(uint8_t tx, uint16_t length);
    /// The handed frame, now `Taken`; false if none waits.
    bool take(Frame &out);
    /// The task is done with a taken frame.
    void release(uint8_t rx);

    // --- Interrupt side ---

    /// Arm with nothing in flight (the first reply, or after a rise found
    /// nothing to send). `next.tx == kNoBuffer` when no reply is ready yet.
    Armed arm();
    /// The exchange in flight ended with `received` bytes at `end_us`.
    /// `valid` false (it started before the arm finished, or a DMA or SPI
    /// error hit it): the frame is dropped and its buffer re-armed.
    Finish finish(uint16_t received, int64_t end_us, bool valid);
    /// Armed between exchanges with nothing clocked: re-arm with the ready
    /// reply (the old in-flight one freed) and the same RX buffer.
    /// `tx == kNoBuffer` when nothing is armed or no reply is ready.
    Armed swapTx();

    Tx tx(uint8_t i) const { return m_tx[i]; }
    Rx rx(uint8_t i) const { return m_rx[i]; }
    uint16_t txLength(uint8_t i) const { return m_tx_len[i]; }
    uint8_t txInFlight() const { return find(m_tx, Tx::InFlight); }
    uint8_t rxInFlight() const { return find(m_rx, Rx::InFlight); }

private:
    template <typename T> static uint8_t find(const std::array<T, 2> &states, T state)
    {
        return states[0] == state ? 0U : states[1] == state ? 1U : kNoBuffer;
    }
    /// The TX to arm: the ready one (the old in-flight one freed), else the
    /// in-flight one again.
    Armed pickTx();

    std::array<Tx, 2> m_tx{Tx::Free, Tx::Free};
    std::array<uint16_t, 2> m_tx_len{};
    std::array<Rx, 2> m_rx{Rx::Free, Rx::Free};
    std::array<uint16_t, 2> m_rx_len{};
    std::array<int64_t, 2> m_rx_end{};
};

} // namespace stm32_slave_buffers
