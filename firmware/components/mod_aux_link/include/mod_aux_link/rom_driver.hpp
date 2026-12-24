#pragma once

/// Recovers an aux's bootloader through the STM32 ROM bootloader (aux
/// controller design §8, docs/protocol/aux-update.md "Recovery"). Pure C++
/// over `mod_bus::RomAccess` and `core::AuxUpdateJob`; `AuxLinkEngine` runs it
/// in place of the link while it is active.
///
/// The course of a recovery:
///   1. Claim the bus and wait until every other aux is held in reset.
///   2. NRST low, BOOT0 high, NRST released: the ROM bootloader starts. On
///      SPI the synchronization byte selects it, on I2C its address does.
///   3. Get ID must name the chip the image is for.
///   4. Erase the bootloader's sectors one by one, and read each back blank.
///   5. Write the job's image block by block and read each block back. The
///      first block, which holds the reset vectors, is kept back.
///   6. Compare the SHA-256 of what was read back, then write the first block.
///   7. NRST low, BOOT0 low, NRST released, and give the bus back.
///
/// - **A lost or refused frame** leaves the two sides out of step, so the
///   driver enters the ROM again and repeats what it was doing, up to
///   `kMaxAttempts` times without progress. Erased and written blocks stay.
/// - **The ACK is not proof.** Over SPI an older ROM repeats its last ACK while
///   it erases or programs (AN4286 §2.7, §2.8), and no ROM reports a
///   write-protected sector: the driver waits the flash's time out first, and
///   only the read-back counts, after an erase too.
/// - **An interrupted recovery** leaves the first block erased, so nothing
///   starts from a half-written bootloader. Cut off during the last write, that
///   of the first block, the aux may start and fault: a new recovery is needed.
/// - **However it ends**, BOOT0 is low, the target restarted and the bus free.
/// - It sends Get ID, Read, Write and Erase Memory only, never an option-byte
///   or protection command.
///
/// Threads: the node's loop only. One bus transfer per tick; no allocation,
/// blocking or unbounded work.

#include <array>
#include <cstdint>
#include <optional>
#include <span>

#include "core/aux_update.hpp"
#include "drivelink/protocol/sha256.hpp"
#include "mod_aux_link/reset_line.hpp"
#include "mod_bus/bus.hpp"
#include "mod_bus/rom_access.hpp"

namespace mod_aux_link {

/// The chip an image for `mcu_kind` (hwcaps::McuKind) runs on, if a recovery
/// knows it: the STM32F411, its aux bootloader in sectors 0-1 (aux_controller/D-25).
std::optional<mod_bus::RomChip> romChip(uint8_t mcu_kind);

class RomDriver {
public:
    /// The least time the others get to hold their auxes in reset, and an
    /// answer of the ROM gets.
    static constexpr int64_t kAnswerUs = 1'000'000;
    /// Slow loops get at least this many ticks instead.
    static constexpr int64_t kAnswerTicks = 16;
    /// How long NRST is held low (at least one tick).
    static constexpr int64_t kPulseUs = 10'000;
    /// From NRST released to the first byte: the F411's ROM needs up to 85 ms
    /// (AN2606, the HSE timeout).
    static constexpr int64_t kBootUs = 150'000;
    /// Before the first poll after a write and an erase over SPI: 256 bytes
    /// programmed one by one take up to 26 ms, a 16 KB sector 800 ms (DS10314).
    static constexpr int64_t kSpiWriteUs = 30'000;
    static constexpr int64_t kSpiEraseUs = 1'000'000;
    static constexpr int64_t kEraseUs = 5'000'000;
    static constexpr unsigned kMaxAttempts = 3;
    static constexpr size_t kMaxBlockBytes = 256;

    enum class Outcome : uint8_t {
        Running,
        Restarted, ///< the bootloader is written and the aux restarts: wait for its HELLO
        Ended,     ///< the job ended: an error, or an abort
    };

    /// Recover `node`'s aux with `job`, which is active.
    void start(core::AuxUpdateJob &job, mod_bus::RomAccess &rom, bool spi, const mod_bus::RomChip &chip,
               hw::ResetLine &reset, uint8_t node, int64_t now_us);
    bool active() const { return m_job != nullptr; }
    core::AuxUpdateJob &job() const { return *m_job; } ///< while active()
    /// NRST is held low.
    bool holdingReset() const { return m_step == Step::Pulse || m_step == Step::Leave; }

    /// Once a tick, with no aux link exchange under way.
    Outcome service(int64_t now_us, uint32_t period_us);

private:
    using State = core::AuxUpdateJob::State;
    using Error = core::AuxUpdateJob::Error;
    using RomStep = drivelink::protocol::defs::AuxRomStep;

    enum class Step : uint8_t {
        Claim, ///< wait for the bus and the other auxes
        Pulse, ///< NRST low, BOOT0 high
        Boot,  ///< the ROM starts
        Run,   ///< its commands
        Leave, ///< NRST and BOOT0 low
    };
    enum class Command : uint8_t { None, Sync, GetId, Erase, Write, Read };
    /// What the command under way does next.
    enum class Act : uint8_t {
        Send,        ///< m_frame
        AwaitAck,    ///< poll one byte until ACK or NACK
        Acknowledge, ///< SPI: answer the ACK
        Receive,     ///< m_receive bytes of data
    };

    void enter(int64_t now_us);
    /// The next command, or none while the host has to send more.
    void nextCommand();
    void begin(Command command);
    /// Set up the next act of the command, after the one that just ended.
    void nextAct(int64_t now_us);
    void send(std::span<const uint8_t> frame);
    void sendCode(uint8_t code);
    void sendAddress();
    void awaitAck(int64_t delay_us, int64_t limit_us, int64_t now_us);
    bool startTransfer();
    void transferred(const mod_bus::Exchange &result, int64_t now_us);
    void finished(int64_t now_us);
    void onId(int64_t now_us);
    void onRead(int64_t now_us);
    /// Enter the ROM again, or give up with `error`.
    void retry(Error error, uint32_t detail, int64_t now_us);
    void lost(int64_t now_us) { retry(Error::Rom, static_cast<uint32_t>(romStep()), now_us); }
    RomStep romStep() const;
    void leave(State state, Error error, uint32_t detail, int64_t now_us);
    Outcome end();
    uint32_t sectorStart(uint32_t sector) const { return sector * (m_chip.bytes / m_chip.sectors); }
    /// What the flash at m_at must read: a blank block of a sector just erased,
    /// else image bytes from the ring or the first-block buffer.
    std::span<const uint8_t> block();
    std::span<uint8_t> frameBuffer() { return m_job->scratch().first(kFrameBytes); }
    std::span<uint8_t> firstBlock() { return m_job->scratch().subspan(kFrameBytes, kMaxBlockBytes); }
    std::span<uint8_t> blockBuffer() { return m_job->scratch().subspan(kFrameBytes + kMaxBlockBytes, kMaxBlockBytes); }

    /// N, a block and the checksum; also a dummy byte and a block.
    static constexpr size_t kFrameBytes = kMaxBlockBytes + 4U;
    static_assert(kFrameBytes + 2U * kMaxBlockBytes <= core::AuxUpdateJob::kScratchBytes);
    static_assert(kFrameBytes <= mod_bus::kMaxExchangeBytes);

    core::AuxUpdateJob *m_job = nullptr;
    mod_bus::RomAccess *m_rom = nullptr;
    hw::ResetLine *m_reset = nullptr;
    mod_bus::RomChip m_chip;
    uint8_t m_node = 0;
    bool m_spi = false;
    bool m_claimed = false;
    bool m_entered = false; ///< NRST was pulsed: the aux needs a restart
    bool m_answered = false; ///< the ROM has answered since the last entry
    int64_t m_answer_us = kAnswerUs;

    Step m_step = Step::Claim;
    int64_t m_until_us = 0;
    unsigned m_attempts = 0; ///< entries since the last progress

    Command m_command = Command::None;
    uint8_t m_stage = 0;    ///< the acts done of m_command
    Act m_act = Act::Send;
    size_t m_frame_len = 0;
    size_t m_receive = 0;
    bool m_in_flight = false;
    int64_t m_not_before_us = 0;
    int64_t m_deadline_us = 0;
    std::array<uint8_t, 3> m_id{};

    uint8_t m_erased = 0;     ///< sectors
    bool m_received = false;  ///< the job reached Receiving
    uint32_t m_at = 0;        ///< the block under way
    bool m_written = false;   ///< it, or the sector's erase, only needs its read-back
    bool m_first = false;     ///< it is the first block, at the end
    uint32_t m_first_len = 0; ///< bytes of the first block, once kept
    bool m_verified = false;
    drivelink::protocol::Sha256 m_sha;

    State m_end = State::Idle; ///< Starting for a success
    Error m_error = Error::None;
    uint32_t m_detail = 0;
};

} // namespace mod_aux_link
