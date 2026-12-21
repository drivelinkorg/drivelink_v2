#pragma once

#include "fw_update/flash.hpp"
#include "stm32_nor/w25q64.hpp"

namespace stm32_core_os {

/// The NOR regions the loader's update engine shares with the app (multi_controller/D-108):
/// the staging slot and the boot-state journal. `previous` and the KV store
/// are outside it.
fw_update::StoreLayout updateLayout();

/// Runs `fn` with a Store limited to the staging slot and the boot-state
/// journal, under the same lock as the KV store. Probes the NOR first when
/// it is not ready. False when the NOR does not answer (`fn` not called).
bool withUpdateStore(bool (*fn)(fw_update::Store&, void*), void* context);

/// Bench-only scratch access after kvInit(). The callback holds the storage
/// lock and must neither retain the partition reference nor call KvStore.
bool withBenchScratch(bool (*fn)(stm32_nor::NorFlash&, void*), void* context);
int benchRemountKv();
std::array<uint8_t, 3> benchJedecId();

}  // namespace stm32_core_os
