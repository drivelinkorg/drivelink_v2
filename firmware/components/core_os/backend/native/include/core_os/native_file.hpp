#pragma once
#include "core_os/kv_store.hpp"
#include "core_os/native_clock.hpp" // resetBootClock()
#include <filesystem>
#include <span>
namespace core_os::native
{
// Attach before boot. Directory is exclusively owned by the vdev OS lock.
// Default KvStore remains in-memory; each durable blob commits separately.
[[nodiscard]] Err openFileStore(KvStore &store, const std::filesystem::path &directory);
// Durable by default: flush each file to disk and replace it write-through.
// Covers every writeFile caller (KV blobs, boot state, OTA metadata).
// false keeps the atomic replace but leaves flushing to the OS, which still
// survives a killed process (not an OS crash or power loss). For test runs,
// where a flush can take tens of milliseconds on a CI disk.
void setDurableWrites(bool durable);
[[nodiscard]] Err writeFile(const std::filesystem::path &path, std::span<const uint8_t> bytes);
[[nodiscard]] Err eraseFile(const std::filesystem::path &path);
// An unclean process exit is a crash. Configure before starting the core.
[[nodiscard]] Err openBootFile(const std::filesystem::path &path);
[[nodiscard]] Err cleanBootFile();
bool bootFileHealthy();
} // namespace core_os::native
