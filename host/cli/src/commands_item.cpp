// What the device describes: types and items, instances, parameters and actions.
#include "commands.hpp"
#include <array>
namespace cli
{
namespace
{
Json types(const Invocation &in)
{
    in.count(0);
    return toJson(in.client.types());
}
Json items(const Invocation &in)
{
    in.count(1);
    return toJson(in.client.items(static_cast<uint8_t>(in.id(1, 255))));
}
Json enums(const Invocation &in)
{
    in.count(2);
    return toJson(in.client.enums(static_cast<uint8_t>(in.id(1, 255)), static_cast<uint16_t>(in.id(2, 65535))));
}
Json codes(const Invocation &in)
{
    in.count(0);
    return toJson(in.client.codes());
}
Json instances(const Invocation &in)
{
    if (in.args.size() > 2 || (in.args.size() == 2 && in.args[1] != "pending"))
    {
        usage("instances [pending]");
    }
    return toJson(in.client.instances(in.args.size() == 2));
}
Json add(const Invocation &in)
{
    if (in.args.size() != 3 && in.args.size() != 4)
    {
        usage("add TYPE LABEL [LOOP]");
    }
    return toJson(in.client.add(static_cast<uint8_t>(in.id(1, 255)), in.args[2],
                      static_cast<uint8_t>(in.args.size() == 4 ? in.id(3, 255) : 255)));
}
Json remove(const Invocation &in)
{
    in.count(2);
    return toJson(in.client.remove(static_cast<uint8_t>(in.id(1, 255)), static_cast<uint8_t>(in.id(2, 254))));
}
Json label(const Invocation &in)
{
    in.count(3);
    return toJson(in.client.label(static_cast<uint8_t>(in.id(1, 255)), static_cast<uint8_t>(in.id(2, 254)), in.args[3]));
}
Json discard(const Invocation &in)
{
    in.count(0);
    return toJson(in.client.discard());
}

// --- Parameters -----------------------------------------------------------------

// What `get`, `get-pending` and `set` share: `set` takes REF=VALUE, the others REF.
struct Batch
{
    std::vector<Ref> refs;
    std::vector<uint32_t> values; // of `set`
    std::vector<ItemDescriptor> descriptors;
};
Batch parseBatch(const Invocation &in, bool set)
{
    if (in.args.size() < 2 || in.args.size() > 65)
    {
        usage("batch requires 1..64 refs");
    }
    Batch batch;
    for (size_t i = 1; i < in.args.size(); ++i)
    {
        const auto &arg = in.args[i];
        const auto equal = arg.find('=');
        if (set != (equal != std::string::npos))
        {
            usage("set requires REF=VALUE; get requires REF");
        }
        const auto ref = parseRef(arg.substr(0, equal));
        const auto d = in.client.item(ref);
        if (d.kind != ItemKind::Param)
        {
            usage("get/set accepts parameter items");
        }
        batch.refs.push_back(ref);
        batch.descriptors.push_back(d);
        if (set) { batch.values.push_back(parseItemValue(in.client, ref, d, arg.substr(equal + 1))); }
    }
    return batch;
}
Json batchJson(const Batch &batch, const ParamResult &result)
{
    Json output=toJson(result);
    output["typed_values"] = Json::array();
    for (size_t i = 0; i < batch.refs.size(); ++i)
    {
        output["typed_values"].push_back(valueJson(batch.descriptors[i].value_type, result.values[i]));
    }
    return output;
}
Json get(const Invocation &in)
{
    const auto batch = parseBatch(in, false);
    return batchJson(batch, in.client.get(batch.refs, false));
}
Json getPending(const Invocation &in)
{
    const auto batch = parseBatch(in, false);
    return batchJson(batch, in.client.get(batch.refs, true));
}
Json set(const Invocation &in)
{
    const auto batch = parseBatch(in, true);
    return batchJson(batch, in.client.set(batch.refs, batch.values));
}

// --- Actions --------------------------------------------------------------------

Json action(const Invocation &in)
{
    const auto &args = in.args;
    if (args.size() < 2)
    {
        usage("action REF [ARG...] [--blob HEX]");
    }
    auto ref = parseRef(args[1]);
    auto d = in.client.item(ref);
    if (d.kind != ItemKind::Action)
    {
        usage("target must be an action");
    }
    std::array<uint32_t, 4> values{};
    size_t index = 0;
    Bytes blob;
    for (size_t i = 2; i < args.size(); ++i)
    {
        if (args[i] == "--blob")
        {
            if (++i >= args.size() || !blob.empty())
            {
                usage("--blob requires hex bytes once");
            }
            blob = parseHex(args[i]);
        }
        else
        {
            if (index >= d.args.size() || index >= 4)
            {
                usage("too many action arguments");
            }
            values[index] = parseValue(d.args[index], args[i]);
            ++index;
        }
    }
    if (index != d.args.size())
    {
        usage("wrong action argument count");
    }
    auto result = in.client.action(ref, values, blob);
    Json output=toJson(result);
    output["typed_values"] = Json::array();
    for (size_t i = 0; i < d.results.size(); ++i)
    {
        output["typed_values"].push_back(valueJson(d.results[i].value_type, result.values[i]));
    }
    return output;
}

constexpr Command kCommands[] = {
    {"types", types},
    {"items", items},
    {"enums", enums},
    {"codes", codes},
    {"instances", instances},
    {"add", add},
    {"remove", remove},
    {"label", label},
    {"discard", discard},
    {"get", get},
    {"get-pending", getPending},
    {"set", set},
    {"action", action},
};
} // namespace
std::span<const Command> itemCommands() { return kCommands; }
} // namespace cli
