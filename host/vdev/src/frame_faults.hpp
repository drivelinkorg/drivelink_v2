#pragma once

// The scenarios that lose or count frames, between vdev's socket or PTY and the device's own Link.
// Pure logic: no clock, no I/O. Every byte passes unchanged, noise and broken frames included,
// except the frames that a scenario loses.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/scanner.hpp"

namespace vdev
{

class FrameFaults
{
public:
    /// Requests seen since vdev started, lost ones included; for the scenario `stats`.
    struct Counts
    {
        uint64_t prefixes = 0, values = 0; ///< command group frames without and with values
        uint64_t disarms = 0;              ///< fast DISARM frames
        uint64_t reboots = 0, actions = 0, confirms = 0, sets = 0;
    };
    /// What one call let through to the device.
    struct Passed
    {
        unsigned commands = 0; ///< core commands that wait in the device's queue: all but DISARM
        unsigned saves = 0;    ///< those of them that are a SAVE
        unsigned pings = 0;    ///< time pings, which the Link answers itself
    };

    /// The largest count that the `drop-*` action takes; nothing for another action.
    static std::optional<unsigned> dropLimit(std::string_view action);
    /// Lose the next `n` requests, or the `n`th reply, of the action's kind. 0 ends it.
    void setDrops(std::string_view action, unsigned n);
    /// Lose everything both ways.
    void setStalled(bool stalled);
    /// Whether to lose the one Boot event of the device's next boot. No scenario, and in no count.
    /// Call it while no Link sends.
    void setBootEventLost(bool lost);
    Counts counts() const;
    /// Change each frame that the device gets, in place, after it was counted. Call it while no client is served.
    void setRewrite(std::function<void(std::span<uint8_t> frame)> rewrite);

    /// Bytes from the client. Appends to `out` what the device gets. An incomplete frame is held.
    Passed receive(std::span<const uint8_t> bytes, std::vector<uint8_t> &out);
    /// The client stopped part-way through a frame: let go of what is held.
    Passed release(std::vector<uint8_t> &out);
    bool holding() const;
    /// Forget what is held: the connection ended or the device rebooted.
    void clear();

    /// Whether this frame from the device gets lost. One call for each frame that is sent; any thread.
    bool loses(std::span<const uint8_t> frame);
    /// Whether this frame from the device answers a time ping. Its stamps are final.
    static bool isTimeReply(std::span<const uint8_t> frame);
    /// How many SAVEs the device has answered.
    uint64_t savesAnswered() const;

private:
    struct Drop
    {
        std::string_view action;
        unsigned max = 32;
        unsigned left = 0;
    };
    // In the order of kDrops in the source file.
    enum Kind : uint8_t { Disarm, Reboot, AuxUpdate, Confirm, ConfigReply, SetReply, ConfirmReply, ActionReply, ArmReply, KindCount };
    static const std::array<Drop, KindCount> kDrops;

    void takeFrames(std::vector<uint8_t> &out, Passed &passed);
    bool losesRequest(const drivelink::protocol::Scanner::Frame &frame, Passed &passed);
    bool nextRequest(Kind kind);
    bool nthReply(Kind kind);

    mutable std::mutex m_mutex;
    std::array<Drop, KindCount> m_drops = kDrops;
    bool m_stalled = false;
    bool m_boot_event_lost = false;
    Counts m_counts;
    std::function<void(std::span<uint8_t>)> m_rewrite;
    uint64_t m_saves_answered = 0;
    drivelink::protocol::Scanner m_scanner{drivelink::protocol::kMaxPayload};
    std::vector<uint8_t> m_held;    ///< the raw bytes that m_scanner hasn't consumed
    uint32_t m_discarded = 0;       ///< of m_scanner's discarded bytes, those already taken off m_held
};

} // namespace vdev
