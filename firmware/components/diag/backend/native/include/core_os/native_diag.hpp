#pragma once

// The recording sink only (drivelink_diag_recording): what it recorded, for the tests.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core_os/diag_sink.hpp"
namespace diag::detail { class SlotTable; }

namespace core_os::native {

struct RecordedReport {
    DiagCode code;
    Err err;
    uint32_t arg0;
    uint32_t arg1;
    uint8_t instance = 255;
};

/// Every `reportDiag` call since the last reset, in order.
std::vector<RecordedReport> recordedReports();

/// How many times `code` was reported.
size_t reportCount(DiagCode code);

/// The total `countDiag` adds to `code`.
uint64_t counterTotal(DiagCode code, uint8_t instance = 255);

/// Forget everything recorded.
void resetRecordedDiag();
// Same atomic state used by the native safety interlock.
diag::detail::SlotTable &diagTable();
/// The last `setDiagTiming` value (0 before the first).
uint32_t diagTiming(DiagTiming which);

} // namespace core_os::native
