#pragma once

// A detached instance record for InstanceContext bind tests, as the core
// makes one: no bindings yet and the descriptor's param defaults in the shadow.

#include <cstdint>
#include <memory>

#include "core/instance.hpp"
#include "core/loop.hpp"

namespace test_record {

inline std::unique_ptr<core::detail::InstanceRecord> make(const drivelink::protocol::defs::TypeDesc &desc,
                                                          uint8_t instance)
{
    auto r = std::make_unique<core::detail::InstanceRecord>();
    r->desc = &desc;
    r->type_id = desc.type_id;
    r->instance = instance;
    r->loop = core::kFactoryControlLoop;
    const size_t n = desc.items.size();
    r->bindings = std::make_unique<core::detail::Binding[]>(n);
    r->shadow = std::make_unique<uint32_t[]>(n);
    for (size_t i = 0; i < n; ++i) {
        const auto &item = desc.items[i];
        r->shadow[i] = item.kind == drivelink::protocol::defs::ItemKind::Param ? item.default_bits : 0U;
    }
    return r;
}

} // namespace test_record
