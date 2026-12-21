#pragma once

#include "drivelink/protocol/system_diagnostics.hpp"

namespace core_os {

// Config owner only. These reads never suspend the scheduler to scan stacks.
size_t fixedTaskStats(std::span<drivelink::protocol::TaskStats> rows);
drivelink::protocol::CrashRecord lastCrashRecord();
/// The task heap's free, minimum-ever free and largest free block (multi_controller/D-123);
/// all zero where the platform does not report them.
drivelink::protocol::HeapStats heapStats();

} // namespace core_os
