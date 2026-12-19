#pragma once

// Checks of where mod_motor::bindCascadePid binds a cascade PID's items, for
// the local and the aux controller: each gain and telemetry signal must reach
// its own field, so a swapped pair fails.

#include "doctest.h"

#include <cstdint>
#include <initializer_list>

#include "core/core.hpp"

namespace pid_binding {

/// The storage the core copies item `id` of instance 0 to, or reads it from.
inline const void *storage(const core::Core &c, uint8_t type, uint16_t id)
{
    const auto *r = c.findRecord(type, 0);
    REQUIRE(r != nullptr);
    const auto i = r->itemIndex(id);
    REQUIRE(i != core::detail::kNoItem);
    return r->bindings[i].ptr;
}

/// The consecutive items from `id` on are bound to `fields`, in order.
inline void check(const core::Core &c, uint8_t type, uint16_t id, std::initializer_list<const float *> fields)
{
    for (const float *field : fields) {
        CAPTURE(id);
        CHECK(storage(c, type, id) == field);
        ++id;
    }
}

} // namespace pid_binding
