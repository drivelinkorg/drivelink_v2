#pragma once
#include "drivelink/model.hpp"
#include "drivelink/protocol/gen/registry.hpp"

#include <map>

// Model types and values a test builds without a device.
namespace drivelink_test
{
// A registry type, as the SDK would read it from a device.
inline drivelink::ModelType modelType(const drivelink::protocol::defs::TypeDesc &desc)
{
    drivelink::ModelType type{{desc.type_id, desc.loops, desc.name}, {}};
    for (const auto &item : desc.items)
    {
        drivelink::ItemDescriptor host;
        host.id = item.id;
        host.name = item.name;
        host.kind = item.kind;
        host.value_type = item.type;
        host.flags = item.flags;
        host.default_bits = item.default_bits;
        host.min_bits = item.min_bits;
        host.max_bits = item.max_bits;
        host.has_min = item.has_min;
        host.has_max = item.has_max;
        drivelink::ModelItem entry{std::move(host), {}};
        for (const auto &choice : item.enum_values) { entry.enums.push_back({choice.value, choice.name}); }
        type.items.emplace(item.id, std::move(entry));
    }
    return type;
}

// The default value of every param of a type.
inline std::map<uint16_t, drivelink::Value> paramDefaults(const drivelink::ModelType &type)
{
    std::map<uint16_t, drivelink::Value> values;
    for (const auto &[id, item] : type.items)
    {
        const auto &desc = item.descriptor;
        if (desc.kind == drivelink::ItemKind::Param)
        {
            values.emplace(id, drivelink::decodeValue(desc.value_type, desc.default_bits));
        }
    }
    return values;
}
} // namespace drivelink_test
