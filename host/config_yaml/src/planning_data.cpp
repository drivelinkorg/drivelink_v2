#include "drivelink/planning_data.hpp"
#include "drivelink/protocol/gen/registry.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <set>

namespace drivelink
{
namespace
{
using Json = nlohmann::json;
using Path = std::filesystem::path;
using Issue = ConfigValidationIssue;
namespace hw = hwcaps;
namespace defs = protocol::defs;
constexpr size_t kMaxCatalogueBytes = size_t{8} * 1024 * 1024;

struct Field
{
    const Json &value;
    std::string path;

    [[noreturn]] void fail(std::string message) const { throw Issue{path, std::move(message)}; }

    Field member(std::string_view name) const
    {
        if (!value.is_object()) { fail("expected an object"); }
        auto child = path + "." + std::string(name);
        const auto it = value.find(name);
        if (it == value.end()) { throw Issue{std::move(child), "required field is missing"}; }
        return {*it, std::move(child)};
    }

    size_t size(size_t limit) const
    {
        if (!value.is_array()) { fail("expected an array"); }
        if (value.size() > limit) { fail("too many entries"); }
        return value.size();
    }

    Field at(size_t i) const { return {value[i], path + "[" + std::to_string(i) + "]"}; }

    std::string str(bool allow_empty = false) const
    {
        if (!value.is_string()) { fail("expected a string"); }
        auto result = value.get<std::string>();
        if (result.find('\0') != std::string::npos || (!allow_empty && result.empty()))
        {
            fail("invalid string");
        }
        return result;
    }

    template <typename T>
    T number(T max = std::numeric_limits<T>::max()) const
    {
        if (!value.is_number_unsigned() || value.get<uint64_t>() > max)
        {
            fail("expected an unsigned integer in range");
        }
        return value.get<T>();
    }

    bool boolean() const
    {
        if (!value.is_boolean()) { fail("expected a boolean"); }
        return value.get<bool>();
    }

    uint16_t param() const
    {
        return value.is_null() ? hw::kNoParamId : number<uint16_t>(hw::kNoParamId - 1);
    }
};

template <typename Enum, size_t N>
Enum readName(const Field &field, const std::pair<std::string_view, Enum> (&table)[N])
{
    const auto name = field.str();
    for (const auto &[key, value] : table)
    {
        if (name == key) { return value; }
    }
    field.fail("unknown value '" + name + "'");
}

constexpr std::pair<std::string_view, ValueType> kValueTypes[]{
    {"bool", ValueType::Bool}, {"u8", ValueType::U8}, {"u16", ValueType::U16},
    {"u32", ValueType::U32}, {"i32", ValueType::I32}, {"f32", ValueType::F32}, {"enum", ValueType::Enum},
};
constexpr std::pair<std::string_view, ItemKind> kKinds[]{
    {"param", ItemKind::Param}, {"signal", ItemKind::Signal}, {"input", ItemKind::Input},
};
using Flag = defs::ItemFlag;
constexpr std::pair<std::string_view, Flag> kFlags[]{
    {"reboot_required", Flag::RebootRequired}, {"persist", Flag::Persist}, {"read_only", Flag::ReadOnly},
    {"locked_while_armed", Flag::LockedWhileArmed}, {"testgen", Flag::Testgen}, {"gpio", Flag::Gpio},
    {"ref_ticks_after", Flag::RefTicksAfter}, {"source", Flag::Source}, {"tune", Flag::Tune}, {"hw_unit", Flag::HwUnit},
};
constexpr std::pair<std::string_view, defs::LoopClass> kLoops[]{
    {"realtime", defs::LoopClass::Realtime}, {"non_realtime", defs::LoopClass::NonRealtime},
};
using Fn = hw::PinFunction;
constexpr std::pair<std::string_view, Fn> kFunctions[]{
    {"gpio_in", Fn::GpioIn}, {"gpio_out", Fn::GpioOut}, {"gpio_open_drain", Fn::GpioOpenDrain},
    {"motor_pwm", Fn::MotorPwm}, {"servo_pwm", Fn::ServoPwm}, {"encoder_a", Fn::EncoderA}, {"encoder_b", Fn::EncoderB},
    {"i2c_sda", Fn::I2cSda}, {"i2c_scl", Fn::I2cScl}, {"spi_sclk", Fn::SpiSclk}, {"spi_mosi", Fn::SpiMosi},
    {"spi_miso", Fn::SpiMiso}, {"spi_nss", Fn::SpiNss}, {"spi_cs", Fn::SpiCs}, {"uart_tx", Fn::UartTx}, {"uart_rx", Fn::UartRx},
};

template <typename Int, typename Enum, size_t N>
Int readMask(const Field &field, const std::pair<std::string_view, Enum> (&table)[N])
{
    Int result = 0;
    const auto count = field.size(N);
    for (size_t i = 0; i < count; ++i)
    {
        const auto bit = static_cast<Int>(readName(field.at(i), table));
        if (result & bit) { field.at(i).fail("duplicate flag"); }
        result |= bit;
    }
    return result;
}

bool has(const ItemDescriptor &item, Flag flag)
{
    return (item.flags & static_cast<uint16_t>(flag)) != 0;
}

ModelItem readItem(const Field &field)
{
    ModelItem item;
    auto &desc = item.descriptor;
    desc.id = field.member("id").number<uint16_t>(hw::kNoParamId - 1);
    desc.name = field.member("name").str();
    desc.kind = readName(field.member("kind"), kKinds);
    desc.value_type = readName(field.member("type"), kValueTypes);
    if (desc.kind != ItemKind::Param) { return item; }
    desc.flags = readMask<uint16_t>(field.member("flags"), kFlags);
    desc.unit = field.member("unit").str(true);
    desc.default_bits = field.member("default_bits").number<uint32_t>();
    if (field.value.contains("min_bits"))
    {
        desc.has_min = true;
        desc.min_bits = field.member("min_bits").number<uint32_t>();
    }
    if (field.value.contains("max_bits"))
    {
        desc.has_max = true;
        desc.max_bits = field.member("max_bits").number<uint32_t>();
    }
    const auto ref = field.member("ref");
    if (!ref.value.is_null()) { desc.ref = ref.str(); }
    if ((!desc.ref.empty() || desc.isSource()) && desc.value_type != ValueType::U32)
    {
        field.fail("references require a u32 parameter");
    }
    const auto values = field.member("values");
    const auto count = values.size(256);
    if ((desc.value_type == ValueType::Enum) != (count != 0))
    {
        values.fail("only enum parameters require enum values");
    }
    std::set<std::string> names;
    std::set<uint8_t> codes;
    for (size_t i = 0; i < count; ++i)
    {
        const auto value = values.at(i);
        EnumEntry entry{value.member("value").number<uint8_t>(), value.member("name").str()};
        if (!names.insert(entry.name).second || !codes.insert(entry.value).second)
        {
            value.fail("duplicate enum name or value");
        }
        item.enums.push_back(std::move(entry));
    }
    return item;
}

const ItemDescriptor &param(const Field &field, const ModelType &type, uint16_t id)
{
    const auto it = type.items.find(id);
    if (it == type.items.end() || it->second.descriptor.kind != ItemKind::Param)
    {
        field.fail("expected a reference to a parameter of this type");
    }
    return it->second.descriptor;
}

void checkUnit(const Field &field, const ModelType &type, uint16_t id)
{
    if (id == hw::kNoParamId) { return; }
    const auto &item = param(field, type, id);
    if (item.value_type != ValueType::U8 || !has(item, Flag::HwUnit) || !has(item, Flag::RebootRequired) ||
        has(item, Flag::ReadOnly) || has(item, Flag::Gpio))
    {
        field.fail("expected a writable hardware unit parameter");
    }
}

// A drive setting: one parameter for one pin, whatever the pin is.
uint16_t readDrive(const Field &field, const ModelType &type, std::set<uint16_t> &drives)
{
    const auto id = field.number<uint16_t>(hw::kNoParamId - 1);
    const auto &item = param(field, type, id);
    if (item.value_type != ValueType::Enum || !has(item, Flag::LockedWhileArmed) || has(item, Flag::ReadOnly) ||
        !drives.insert(id).second)
    {
        field.fail("expected a drive setting of one pin");
    }
    return id;
}

// GPIO groups represent one unit of one peripheral family.
Fn groupFamily(Fn fn)
{
    switch (fn)
    {
        case Fn::EncoderB: return Fn::EncoderA;
        case Fn::I2cScl: return Fn::I2cSda;
        case Fn::SpiMosi: case Fn::SpiMiso: case Fn::SpiNss: case Fn::SpiCs: return Fn::SpiSclk;
        case Fn::UartRx: return Fn::UartTx;
        default: return fn;
    }
}

void readPins(const Field &pins, PlanningType &type, bool has_requirements, std::set<uint16_t> &drives)
{
    std::map<uint8_t, std::vector<Fn>> groups;
    std::map<uint16_t, uint8_t> units;
    std::map<uint8_t, uint16_t> group_units;
    std::set<uint16_t> pin_ids, sub_units;
    std::set<uint8_t> spi_slots;
    const auto count = pins.size(hw::kMaxPinsPerInstance);
    for (size_t i = 0; i < count; ++i)
    {
        const auto entry = pins.at(i);
        const auto pin = entry.member("param");
        const bool remote = entry.member("remote").boolean();
        PlanningPinNeed need{
            pin.number<uint16_t>(hw::kNoParamId - 1), readName(entry.member("function"), kFunctions),
            entry.member("group").number<uint8_t>(), entry.member("unit").param(), entry.member("sub_unit").param(),
        };
        if (has_requirements)
        {
            need.required = entry.member("required").boolean();
            const auto slot = entry.member("spi_slot");
            if (!slot.value.is_null())
            {
                need.spi_slot = slot.number<uint8_t>(127);
                if (need.required || remote || need.function != Fn::SpiCs || !spi_slots.insert(*need.spi_slot).second)
                {
                    slot.fail("expected a unique conditional slot on a local SPI chip select");
                }
            }
            if (hw::isOutputFunction(need.function))
            {
                need.drive_param_id = readDrive(entry.member("drive"), type.config, drives);
            }
            else if (entry.value.contains("drive")) { entry.member("drive").fail("an input pin has no drive"); }
        }
        const auto &item = param(pin, type.config, need.param_id);
        if (remote != (type.remote_node_param_id != hw::kNoParamId) || has(item, Flag::Gpio) == remote ||
            item.value_type != ValueType::U8 || !has(item, Flag::RebootRequired) || has(item, Flag::ReadOnly) ||
            !pin_ids.insert(need.param_id).second)
        {
            pin.fail("invalid or duplicate pin parameter");
        }
        checkUnit(entry.member("unit"), type.config, need.unit_param_id);
        checkUnit(entry.member("sub_unit"), type.config, need.sub_unit_param_id);
        const bool peripheral = hw::isPeripheralFunction(need.function);
        const bool has_unit = need.unit_param_id != hw::kNoParamId;
        if (peripheral != has_unit || (!peripheral && need.group))
        {
            entry.fail("a peripheral pin requires a unit and a GPIO has no unit or group");
        }
        if (has_unit)
        {
            const auto [unit, added] = units.try_emplace(need.unit_param_id, need.group);
            if (!added && (!need.group || unit->second != need.group))
            {
                entry.fail("a unit parameter can serve only one pin or group");
            }
        }
        if (need.sub_unit_param_id != hw::kNoParamId &&
            (!hw::usesFrequency(need.function) || need.group || !sub_units.insert(need.sub_unit_param_id).second))
        {
            entry.fail("a sub-unit parameter serves one ungrouped PWM pin");
        }
        if (need.group)
        {
            auto &functions = groups[need.group];
            const auto unit = group_units.try_emplace(need.group, need.unit_param_id).first;
            if (unit->second != need.unit_param_id ||
                (!functions.empty() && groupFamily(functions.front()) != groupFamily(need.function)) ||
                (need.function != Fn::SpiCs && std::ranges::find(functions, need.function) != functions.end()))
            {
                entry.fail("pins in a group need matching peripherals and units, and distinct functions");
            }
            functions.push_back(need.function);
        }
        type.pins.push_back(need);
    }
    for (const auto &[id, item] : type.config.items)
    {
        if ((has(item.descriptor, Flag::Gpio) && !pin_ids.contains(id)) ||
            (has(item.descriptor, Flag::HwUnit) && (units.contains(id) == sub_units.contains(id))))
        {
            pins.fail("missing or ambiguous needs for parameter '" + item.descriptor.name + "'");
        }
    }
    for (const auto &[_, functions] : groups)
    {
        if (functions.size() < 2) { pins.fail("a pin group needs at least two pins"); }
    }
}

PlanningType readType(const Field &field, bool has_requirements)
{
    PlanningType type;
    type.config.descriptor = {field.member("id").number<uint8_t>(), readMask<uint8_t>(field.member("loops"), kLoops),
                              field.member("name").str()};
    type.hash = field.member("hash").number<uint32_t>();
    const auto items = field.member("items");
    const auto count = items.size(std::numeric_limits<uint16_t>::max());
    // Item names are unique within a kind. A signal and input may share a name.
    std::set<std::pair<ItemKind, std::string>> names;
    for (size_t i = 0; i < count; ++i)
    {
        auto item = readItem(items.at(i));
        if (!names.emplace(item.descriptor.kind, item.descriptor.name).second ||
            !type.config.items.try_emplace(item.descriptor.id, std::move(item)).second)
        {
            items.at(i).fail("duplicate item name or ID");
        }
    }
    const auto frequency = field.member("frequency");
    const auto node = field.member("remote_node");
    type.frequency_param_id = frequency.param();
    type.remote_node_param_id = node.param();
    if (type.remote_node_param_id != hw::kNoParamId)
    {
        const auto &ref = param(node, type.config, type.remote_node_param_id);
        if (ref.ref != "link" || !has(ref, Flag::RebootRequired)) { node.fail("expected an auxiliary node reference"); }
    }
    if (has_requirements)
    {
        const auto attachment = field.member("spi_attachment");
        if (!attachment.value.is_null())
        {
            const auto bus = attachment.member("bus");
            const auto slot = attachment.member("slot");
            const uint16_t bus_id = bus.number<uint16_t>(hw::kNoParamId - 1);
            const uint16_t slot_id = slot.number<uint16_t>(hw::kNoParamId - 1);
            if (param(bus, type.config, bus_id).ref != "bus") { bus.fail("expected a bus reference"); }
            const auto &item = param(slot, type.config, slot_id);
            if (item.value_type != ValueType::U8 || !item.ref.empty()) { slot.fail("expected a u8 node slot"); }
            type.spi_attachment = PlanningSpiAttachment{bus_id, slot_id};
        }
    }
    std::set<uint16_t> drives;
    readPins(field.member("pins"), type, has_requirements, drives);
    if (has_requirements)
    {
        const auto link_drives = field.member("link_drives");
        const auto link_count = link_drives.size(hw::kMaxPinsPerInstance);
        if (link_count && !type.spi_attachment) { link_drives.fail("link drive settings need a bus attachment"); }
        for (size_t i = 0; i < link_count; ++i)
        {
            const auto entry = link_drives.at(i);
            const auto name = entry.member("function");
            const auto function = readName(name, kFunctions);
            if ((function != hw::PinFunction::SpiMiso && function != hw::PinFunction::I2cSda && function != hw::PinFunction::I2cScl) ||
                std::ranges::find(type.link_drives, function, &PlanningLinkDrive::function) != type.link_drives.end())
            {
                name.fail("expected each of the link pins an aux drives once");
            }
            type.link_drives.push_back({readDrive(entry.member("param"), type.config, drives), function});
        }
        const auto clock = field.member("clock");
        type.clock_signal_id = clock.param();
        if (type.clock_signal_id != hw::kNoParamId)
        {
            const auto signal = type.config.items.find(type.clock_signal_id);
            if (signal == type.config.items.end() || signal->second.descriptor.kind != ItemKind::Signal ||
                signal->second.descriptor.value_type != ValueType::U32)
            {
                clock.fail("expected a u32 signal of this type");
            }
        }
    }
    if (type.frequency_param_id != hw::kNoParamId)
    {
        const auto &ref = param(frequency, type.config, type.frequency_param_id);
        if ((ref.value_type != ValueType::U16 && ref.value_type != ValueType::U32) ||
            !has(ref, Flag::RebootRequired) ||
            std::ranges::none_of(type.pins, [](const auto &pin) { return hw::usesFrequency(pin.function); }))
        {
            frequency.fail("expected a frequency parameter for a PWM pin");
        }
    }
    return type;
}
} // namespace

std::expected<PlanningCatalogue, ConfigValidationIssue> parsePlanningCatalogue(std::string_view text)
{
    try
    {
        if (text.size() > kMaxCatalogueBytes) { throw Issue{"$", "planning catalogue exceeds 8 MiB"}; }
        std::vector<std::set<std::string>> keys;
        using ParseEvent = Json::parse_event_t;
        const auto uniqueKeys = [&](int depth, ParseEvent event, Json &value) {
            if (depth > 16) { throw Issue{"$", "planning catalogue is nested too deeply"}; }
            if (event == ParseEvent::object_start) { keys.emplace_back(); }
            if (event == ParseEvent::object_end) { keys.pop_back(); }
            if (event == ParseEvent::key)
            {
                const auto &key = value.get_ref<const std::string &>();
                if (!keys.back().insert(key).second) { throw Issue{"$", "duplicate key '" + key + "'"}; }
            }
            return true;
        };
        const Json json = Json::parse(text, uniqueKeys);
        const Field root{json, "$"};
        const auto version = root.member("version");
        const auto schema = version.number<uint32_t>();
        if (schema != 1 && schema != 2) { version.fail("unsupported planning catalogue version"); }
        PlanningCatalogue catalogue;
        catalogue.has_pin_requirements = schema == 2;
        catalogue.common_hash = root.member("common_hash").number<uint32_t>();
        const auto types = root.member("types");
        const auto count = types.size(256);
        std::set<std::string> names;
        for (size_t i = 0; i < count; ++i)
        {
            auto type = readType(types.at(i), catalogue.has_pin_requirements);
            if (!names.insert(type.config.descriptor.name).second ||
                !catalogue.types.try_emplace(type.config.descriptor.type, std::move(type)).second)
            {
                types.at(i).fail("duplicate type name or ID");
            }
        }
        if (!catalogue.types.contains(defs::kSystemTypeId) || !catalogue.types.contains(defs::kLoopTypeId))
        {
            types.fail("catalogue needs system and loop definitions");
        }
        const bool conditional = std::ranges::any_of(catalogue.types, [](const auto &entry) {
            return std::ranges::any_of(entry.second.pins, [](const auto &pin) { return pin.spi_slot.has_value(); });
        });
        if (conditional && std::ranges::none_of(catalogue.types, [](const auto &entry) {
            return entry.second.spi_attachment.has_value();
        }))
        {
            types.fail("conditional chip selects need an SPI node binding");
        }
        return catalogue;
    }
    catch (const Issue &issue) { return std::unexpected(issue); }
    catch (const Json::exception &error) { return std::unexpected(Issue{"$", error.what()}); }
}

std::expected<PlanningCatalogue, ConfigValidationIssue> loadPlanningCatalogue(
    const std::filesystem::path &executable, const std::filesystem::path &override_path)
{
    Path path = override_path;
    if (path.empty())
    {
        if (!executable.is_absolute())
        {
            return std::unexpected(Issue{"planning catalogue", "default lookup requires the absolute executable path"});
        }
        const auto dir = executable.parent_path();
#ifdef _WIN32
        path = dir / "planning.json";
#else
        // Build and portable copies have a sidecar. A Linux package uses its share directory.
        path = dir / "planning.json";
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) && !ec)
        {
            path = dir.parent_path() / DRIVELINK_PLANNING_DATADIR / "planning.json";
        }
#endif
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) { return std::unexpected(Issue{path.string(), "cannot open planning catalogue"}); }
    std::string text;
    char buffer[4096];
    while (input.read(buffer, sizeof(buffer)) || input.gcount())
    {
        const auto count = static_cast<size_t>(input.gcount());
        if (count > kMaxCatalogueBytes - text.size())
        {
            return std::unexpected(Issue{path.string(), "planning catalogue exceeds 8 MiB"});
        }
        text.append(buffer, count);
    }
    if (input.bad() || !input.eof()) { return std::unexpected(Issue{path.string(), "cannot read planning catalogue"}); }
    auto result = parsePlanningCatalogue(text);
    if (!result) { result.error().path = path.string() + " " + result.error().path; }
    return result;
}
} // namespace drivelink
