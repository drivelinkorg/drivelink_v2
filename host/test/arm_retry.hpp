#pragma once
#include "drivelink/client.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include <chrono>
#include <thread>

// ARM in tests. While disarmed, the core's monitor closes the gate for the
// length of each 10 ms sweep and refuses an ARM that lands in it with
// Busy/DisarmRaced, before anything took effect. The operator presses ARM
// again; so do the tests, on that refusal only (ci_gate/D-20).
namespace drivelink_test {
inline constexpr unsigned kArmAttempts = 10;

inline bool armRaced(int result, int detail) {
    namespace defs = drivelink::protocol::defs;
    return result == static_cast<int>(defs::Result::Busy) && detail == static_cast<int>(defs::Detail::DisarmRaced);
}

inline void armDevice(drivelink::Client &client) {
    for (unsigned attempt = 1;; ++attempt) {
        try { client.arm(); return; }
        catch (const drivelink::Error &e) {
            if (attempt >= kArmAttempts || e.kind != drivelink::ErrorKind::Rejected || e.outcome_unknown ||
                !armRaced(e.result, e.detail)) { throw; }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}
} // namespace drivelink_test
