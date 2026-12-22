#pragma once

/// Aux firmware updates (core family AuxUpdate, docs/protocol/aux-update.md):
/// what the core's service and the instance that runs the update share. A
/// recovery of the aux's bootloader is a job of another kind.
///
/// The service (`aux_update_service.hpp`) runs on the config caller. The
/// instance whose aux is updated (`link.aux`) runs the update in its own
/// loop. They meet only in one `AuxUpdateJob`: the config caller fills it,
/// hands it over with `AuxUpdateNode::startAuxUpdate()`, writes image bytes
/// and sets the requests; the loop reads the bytes, and publishes progress
/// and the end. Nothing here blocks or allocates.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "core_os/atomics.hpp"
#include "drivelink/protocol/aux_update_codec.hpp"

namespace core {

/// `Instance::queryInterface` id of `AuxUpdateNode`. A local API contract, not a wire value.
inline constexpr uint32_t kAuxUpdateInterface = 0x41555001;

/// One aux update. A single producer (the config caller) and a single
/// consumer (the node's loop); the image passes through a ring in which the
/// byte at image offset `o` sits at `o % kRingBytes`, and stays there until
/// the aux has acknowledged it, so a lost request is sent again from it.
class AuxUpdateJob {
public:
    using State = drivelink::protocol::defs::AuxUpdateState;
    using Error = drivelink::protocol::defs::AuxUpdateError;
    using Kind = drivelink::protocol::defs::AuxUpdateKind;
    using Begin = drivelink::protocol::aux_update::Begin;
    using Status = drivelink::protocol::aux_update::Status;

    /// Two of the aux link's largest writes, a power of two.
    static constexpr uint32_t kRingBytes = 2048;
    static_assert((kRingBytes & (kRingBytes - 1U)) == 0U);
    /// The largest aux link message, for the loop's requests.
    static constexpr size_t kScratchBytes = 1024;

    // ---- The config caller -------------------------------------------------

    /// A new job. Only while not active().
    void reset(const Begin &begin, Kind kind = Kind::Update) { assign(kind, begin, State::Entering); }
    /// Forget a job that ended. Only while not active().
    void clear() { assign(Kind::Update, {}, State::Idle); }

    bool active() const { return drivelink::protocol::aux_update::isActive(state()); }
    /// Image bytes taken from the host; where the next WRITE starts.
    uint32_t accepted() const { return m_accepted.load(std::memory_order_acquire); }
    uint32_t freeBytes() const
    {
        return kRingBytes - (m_accepted.load(std::memory_order_relaxed) - m_consumed.load(std::memory_order_acquire));
    }
    /// Append bytes at accepted(). Only in Receiving, and at most freeBytes().
    void append(std::span<const uint8_t> bytes)
    {
        const uint32_t at = m_accepted.load(std::memory_order_relaxed);
        copyIn(at, bytes);
        m_accepted.store(at + static_cast<uint32_t>(bytes.size()), std::memory_order_release);
    }
    void requestFinish() { m_finish.store(true, std::memory_order_release); }
    void requestAbort() { m_abort.store(true, std::memory_order_release); }

    // ---- Either side ---------------------------------------------------------

    const Begin &begin() const { return m_begin; }
    Kind kind() const { return m_kind; }
    State state() const { return static_cast<State>(m_state.load(std::memory_order_acquire)); }
    bool finishRequested() const { return m_finish.load(std::memory_order_acquire); }
    bool abortRequested() const { return m_abort.load(std::memory_order_acquire); }

    Status status() const
    {
        Status s;
        s.kind = m_kind;
        s.state = state();
        if (s.state == State::Error) { // read after it: fail() may be running
            s.error = static_cast<Error>(m_error.load(std::memory_order_relaxed));
            s.error_detail = m_error_detail.load(std::memory_order_relaxed);
        }
        s.node = m_begin.node;
        s.size = m_begin.size;
        s.sha256 = m_begin.sha256;
        s.programmed = m_consumed.load(std::memory_order_acquire); // before accepted: never past it
        s.next_offset = m_accepted.load(std::memory_order_acquire);
        s.programmed = std::min(s.programmed, s.next_offset);
        s.free = s.state == State::Receiving ? static_cast<uint16_t>(kRingBytes - (s.next_offset - s.programmed)) : 0U;
        s.chunk = drivelink::protocol::aux_update::kChunkBytes;
        const uint16_t erase = m_erase.load(std::memory_order_relaxed);
        s.erase_done = static_cast<uint8_t>(erase);
        s.erase_total = static_cast<uint8_t>(erase >> 8U);
        s.hold_reason = m_hold.load(std::memory_order_relaxed);
        return s;
    }

    // ---- The node's loop -------------------------------------------------------

    /// Image bytes the aux has acknowledged.
    uint32_t consumed() const { return m_consumed.load(std::memory_order_relaxed); }
    /// The aux is ready for bytes from `offset`: 0, or where an earlier
    /// update of the same image stopped. Once per job.
    void startReceiving(uint32_t offset)
    {
        m_consumed.store(offset, std::memory_order_relaxed);
        m_accepted.store(offset, std::memory_order_relaxed);
        setState(State::Receiving);
    }
    /// Copy ring bytes from image offset `at`; all below accepted().
    void read(uint32_t at, std::span<uint8_t> out) const
    {
        const uint32_t pos = at % kRingBytes;
        const size_t first = std::min<size_t>(out.size(), kRingBytes - pos);
        std::copy_n(m_ring.begin() + pos, first, out.begin());
        std::copy_n(m_ring.begin(), out.size() - first, out.begin() + static_cast<std::ptrdiff_t>(first));
    }
    void consume(uint32_t up_to) { m_consumed.store(up_to, std::memory_order_release); }
    void setErase(uint8_t done, uint8_t total)
    {
        m_erase.store(static_cast<uint16_t>(done | (total << 8U)), std::memory_order_relaxed);
    }
    void setHoldReason(uint8_t reason) { m_hold.store(reason, std::memory_order_relaxed); }
    void setState(State state) { m_state.store(static_cast<uint8_t>(state), std::memory_order_release); }
    void fail(Error error, uint32_t detail)
    {
        m_error.store(static_cast<uint8_t>(error), std::memory_order_relaxed);
        m_error_detail.store(detail, std::memory_order_relaxed);
        setState(State::Error);
    }
    /// The loop's request buffer, kept until the request is answered.
    std::span<uint8_t> scratch() { return m_scratch; }

private:
    void assign(Kind kind, const Begin &begin, State state)
    {
        m_kind = kind;
        m_begin = begin;
        m_accepted.store(0, std::memory_order_relaxed);
        m_consumed.store(0, std::memory_order_relaxed);
        m_erase.store(0, std::memory_order_relaxed);
        m_hold.store(0, std::memory_order_relaxed);
        m_error.store(static_cast<uint8_t>(Error::None), std::memory_order_relaxed);
        m_error_detail.store(0, std::memory_order_relaxed);
        m_finish.store(false, std::memory_order_relaxed);
        m_abort.store(false, std::memory_order_relaxed);
        setState(state);
    }

    void copyIn(uint32_t at, std::span<const uint8_t> bytes)
    {
        const uint32_t pos = at % kRingBytes;
        const size_t first = std::min<size_t>(bytes.size(), kRingBytes - pos);
        std::copy_n(bytes.begin(), first, m_ring.begin() + pos);
        std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(first), bytes.size() - first, m_ring.begin());
    }

    static_assert(core_os::lockFreeAtomic<uint32_t>() && core_os::lockFreeAtomic<uint16_t>() &&
                  core_os::lockFreeAtomic<uint8_t>() && core_os::lockFreeAtomic<bool>());

    Begin m_begin; ///< written by reset(), read-only while active
    Kind m_kind = Kind::Update; ///< the same
    std::atomic<uint8_t> m_state{static_cast<uint8_t>(State::Idle)};
    std::atomic<uint8_t> m_error{0};
    std::atomic<uint8_t> m_hold{0};
    std::atomic<bool> m_finish{false};
    std::atomic<bool> m_abort{false};
    std::atomic<uint16_t> m_erase{0}; ///< done | total << 8
    std::atomic<uint32_t> m_error_detail{0};
    std::atomic<uint32_t> m_accepted{0};
    std::atomic<uint32_t> m_consumed{0};
    std::array<uint8_t, kRingBytes> m_ring{};
    std::array<uint8_t, kScratchBytes> m_scratch{};
};

/// Whether an instance can run a job.
enum class AuxUpdateFit : uint8_t {
    Ok,
    Image,  ///< the image isn't for its aux
    Wiring, ///< a recovery needs BOOT0, and NRST on every aux of the bus (aux_controller/D-47)
};

/// What an instance that can update its aux offers (config caller).
class AuxUpdateNode {
public:
    /// Can a job of this kind run? The image must be built for this
    /// instance's bus: its transport and clock (aux_controller/D-38), and for
    /// a recovery it must be the bootloader of a chip whose ROM bootloader is
    /// known. The aux's MCU and board are checked in the loop, against its HELLO.
    virtual AuxUpdateFit auxUpdateFit(AuxUpdateJob::Kind kind, const AuxUpdateJob::Begin &begin) const = 0;
    /// Run `job` in the instance's loop from its next tick on. The job is
    /// active and outlives the instance's loop. Only while disarmed, and only
    /// after the last job ended.
    virtual void startAuxUpdate(AuxUpdateJob &job) = 0;

protected:
    ~AuxUpdateNode() = default;
};

} // namespace core
