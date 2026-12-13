#pragma once

#include "stm32_nor/w25q64.hpp"

namespace stm32_core_os {

/// Bench-only scratch access after kvInit(). The callback holds the storage
/// lock and must neither retain the partition reference nor call KvStore.
bool withBenchScratch(bool (*fn)(stm32_nor::NorFlash&, void*), void* context);
int benchRemountKv();
std::array<uint8_t, 3> benchJedecId();

}  // namespace stm32_core_os
