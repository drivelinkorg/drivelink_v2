#pragma once

#include <cstdint>

namespace core_os {

/// An error code. 0 is success. The IDF backend returns `esp_err_t` values, so
/// a failure can be passed straight to diag; the native backend returns -1.
using Err = int32_t;

inline constexpr Err kOk = 0;

/// The body of a `PeriodicTask`: called once per wake-up with the number of
/// periods that elapsed since the previous call (1 when on time; more after
/// a late wake-up). A plain function pointer, so nothing is allocated.
using TickFn = void (*)(void *ctx, uint32_t elapsed_periods);

/// The callback of a `OneShotTimer`: `fn(ctx)`. It runs on the esp_timer task
/// on the device (a thread natively), so it must be short and must not block.
using OneShotFn = void (*)(void *ctx);

/// "No core affinity" for `PeriodicTask::start`.
inline constexpr int8_t kNoAffinity = -1;

/// A base for the task and timer owners, which hold a backend handle and are
/// never copied or moved. Empty, so it adds nothing to their size.
class NonCopyable {
protected:
    NonCopyable() = default;
    ~NonCopyable() = default;

public:
    NonCopyable(const NonCopyable &) = delete;
    NonCopyable &operator=(const NonCopyable &) = delete;
};

} // namespace core_os
