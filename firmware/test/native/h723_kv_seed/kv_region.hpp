#pragma once

// The H723's `kv` region of the NOR in memory, with the store the firmware uses on it (lfs_kv). Linked into a
// program, it is that program's core_os::KvStore.

#include <cstdint>
#include <span>

namespace h723_kv_seed {

/// Empty the region and write the board's factory rate and pins into it as a confirmed UART link (simulation/D-103).
/// @return false when the store refused a write.
[[nodiscard]] bool seed();

/// The region as it stands in the NOR.
std::span<uint8_t> region();

/// Mount the region as it is now, as a boot does. @return false when it holds no store.
[[nodiscard]] bool mount();

} // namespace h723_kv_seed
