#pragma once

/// What the link task publishes for the stats lines, and a driver's named
/// counters. Pure: the stats formatter and its native tests use them.

#include <atomic>
#include <cstdint>

#include "drivelink/aux_common/link_slave.hpp"

namespace drivelink::aux_runtime {

/// The link task's view, copied once a second under its critical section.
struct LinkSnapshot {
    drivelink::protocol::aux_link::Counters counters;
    drivelink::aux_common::SlaveStats stats;
    drivelink::aux_common::ChannelBank::ControlTiming control;
    uint16_t active_epoch = 0;
    uint16_t wire_epoch = 0;
    bool pending_switch = false;
    bool watchdog_tripped = false;
    uint32_t wakes = 0;
    uint32_t max_service_us = 0; ///< longest service + poll since the last snapshot
    uint32_t timer_errors = 0;
    bool transport_started = false;
};

/// A driver counter the stats lines print as `name=value`.
struct NamedCounter {
    const char *name;
    const std::atomic<uint32_t> *value;
};

} // namespace drivelink::aux_runtime
