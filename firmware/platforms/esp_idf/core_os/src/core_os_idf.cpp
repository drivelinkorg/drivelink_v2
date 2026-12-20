// ESP-IDF memory and diagnostic sink.

#include "core_os/capture_memory.hpp"
#include "core_os/diag_sink.hpp"
#include "core_os/memory.hpp"
#include "diag.hpp"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "sdkconfig.h"

namespace core_os {

// -- Capture memory --------------------------------------------------------------
// PSRAM is caps-alloc only (CONFIG_SPIRAM_USE_CAPS_ALLOC): nothing lands there
// unless asked. A board without PSRAM (CONFIG_SPIRAM_IGNORE_NOTFOUND) has no
// SPIRAM heap and falls back to a small internal ring.

namespace {
bool hasPsram()
{
#if CONFIG_SPIRAM
    return esp_psram_is_initialized() && heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
#else
    return false; // esp_psram has no driver without CONFIG_SPIRAM
#endif
}
} // namespace

size_t captureCapacity(size_t limit_bytes)
{
    const size_t available = hasPsram() ? heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
                                        : kCaptureFallbackBytes;
    return available < limit_bytes ? available : limit_bytes;
}

bool captureUsesInternalRam()
{
    return !hasPsram();
}

size_t freeInternalBytes()
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// The mode is a build setting (CONFIG_SPIRAM_MODE_*): PSRAM that came up runs in
// it. A board whose PSRAM didn't come up (none, or the other mode, such as a
// quad chip under the generic image's octal setting) boots only with
// CONFIG_SPIRAM_IGNORE_NOTFOUND, and reports NotFound. Whether its pins are
// driven follows esp_psram_is_initialized(), not whether a heap was added.
PsramMode psramMode()
{
#if CONFIG_SPIRAM
    if (!esp_psram_is_initialized()) {
        return PsramMode::NotFound;
    }
#if CONFIG_SPIRAM_MODE_OCT
    return PsramMode::Octal;
#else
    return PsramMode::Quad;
#endif
#else
    return PsramMode::None; // esp_psram has no driver without CONFIG_SPIRAM
#endif
}

void *captureAlloc(size_t bytes)
{
    const uint32_t caps = hasPsram() ? (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return heap_caps_malloc(bytes, caps);
}

void captureFree(void *ring)
{
    heap_caps_free(ring);
}

} // namespace core_os
