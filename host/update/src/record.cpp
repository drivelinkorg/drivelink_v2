#include "drivelink/update/record.hpp"

#include <algorithm>
#include <array>
#include <charconv>

#include "built_in.hpp"
#include "drivelink/client.hpp"
#include "drivelink/update/error.hpp"
#include "record_json.hpp"

namespace drivelink::update {
namespace {

constexpr std::array kMethods{"serial_rom", "dfu", "ota", "aux_update", "aux_recover"};

std::string textOf(const Json &object, const char *name)
{
    const auto found = object.find(name);
    return found == object.end() ? std::string{} : found->get<std::string>();
}

std::optional<uint8_t> optionalByte(const Json &object, const char *name)
{
    const auto found = object.find(name);
    return found == object.end() ? std::nullopt : std::optional(byteOf(*found));
}

NamedId namedOf(const Json &json) { return {json["id"].get<uint16_t>(), textOf(json, "name"), textOf(json, "title")}; }

StoredFormat formatOf(const Json &json)
{
    StoredFormat format{byteOf(json["writes"]), {}};
    std::ranges::transform(json["reads"], std::back_inserter(format.reads), byteOf);
    return format;
}

FirmwareTarget targetOf(const Json &json)
{
    FirmwareTarget target;
    target.aux = json["role"] == "aux";
    target.mcu = namedOf(json["mcu"]);
    std::ranges::transform(json["boards"], std::back_inserter(target.boards), namedOf);
    target.image = textOf(json, "image");
    target.description = textOf(json, "description");
    if (const auto bus = json.find("bus"); bus != json.end()) {
        target.bus = AuxBus{(*bus)["type"] == "i2c", bus->value("clock_hz", uint32_t{0})};
    }
    return target;
}

RecordFile fileOf(const Json &json)
{
    RecordFile file{textOf(json, "name"), textOf(json, "role"), {}, json["size"].get<uint32_t>(), digestOf(json["sha256"])};
    if (const auto address = textOf(json, "address"); !address.empty()) {
        uint32_t value = 0;
        std::from_chars(address.data() + 2, address.data() + address.size(), value, 16);
        file.address = value;
    }
    return file;
}

// A record that fits its schema.
PackageRecord recordOf(const Json &json)
{
    PackageRecord record;
    record.kind = json["kind"] == "app" ? Kind::App : Kind::Firmware;
    record.name = textOf(json, "name");
    record.version = textOf(json, "version");
    record.commit = textOf(json, "commit");
    record.built = textOf(json, "built");
    record.channel = channelFromName(textOf(json, "channel")).value_or(Channel::Dev);
    record.public_allowed = json["public"]["allowed"].get<bool>();
    record.not_public_reason = textOf(json["public"], "reason");
    const auto &target = json["target"];
    if (record.kind == Kind::App) {
        record.system = {textOf(target, "os"), textOf(target, "release"), textOf(target, "arch")};
    } else {
        record.target = targetOf(target);
    }
    std::ranges::transform(json["files"], std::back_inserter(record.files), fileOf);
    for (const auto &method : json.value("methods", Json::array())) {
        const auto at = std::ranges::find(kMethods, method.get_ref<const std::string &>());
        record.methods.push_back(static_cast<Method>(at - kMethods.begin()));
    }
    const auto &speaks = json["speaks"];
    record.speaks = {optionalByte(speaks, "core"), optionalByte(speaks, "agent"), optionalByte(speaks, "aux_link"),
                     optionalByte(speaks, "diag"), optionalByte(speaks, "app_descriptor")};
    if (const auto needs = json.find("needs"); needs != json.end()) {
        record.needs = {optionalByte(*needs, "loader_boot_abi"), optionalByte(*needs, "flash_mb"), textOf(*needs, "psram")};
    }
    if (const auto stores = json.find("stores"); stores != json.end()) {
        record.stores = Stores{formatOf((*stores)["layout"]), formatOf((*stores)["instances"])};
    }
    return record;
}

// The hash that a version names behind `+g`, if it has at least seven digits.
std::string_view hashIn(std::string_view version)
{
    for (auto at = version.find("+g"); at != std::string_view::npos; at = version.find("+g", at + 2)) {
        const auto rest = version.substr(at + 2);
        const auto hash = rest.substr(0, rest.find_first_not_of("0123456789abcdef"));
        if (hash.size() >= 7) {
            return hash;
        }
    }
    return {};
}

void checkFiles(const PackageRecord &record, std::vector<std::string> &found)
{
    struct Span
    {
        uint64_t begin, end;
        std::string_view name;
    };
    std::vector<std::string_view> names;
    std::vector<Span> spans;
    for (const auto &file : record.files) {
        names.push_back(file.name);
        if (file.address && file.role != "merged") {
            spans.push_back({*file.address, uint64_t{*file.address} + file.size, file.name});
        }
    }
    std::ranges::sort(names);
    if (const auto twice = std::ranges::adjacent_find(names); twice != names.end()) {
        found.push_back("record.files: " + std::string(*twice) + " is listed twice");
    }
    std::ranges::sort(spans, {}, [](const Span &span) { return std::pair(span.begin, span.end); });
    for (size_t i = 1; i < spans.size(); ++i) {
        if (spans[i].begin < spans[i - 1].end) {
            found.push_back("record.files: " + std::string(spans[i].name) + " overlaps " + std::string(spans[i - 1].name));
        }
    }
}

// What the schema can't say.
std::vector<std::string> contradictions(const PackageRecord &record)
{
    std::vector<std::string> found;
    const auto expected = record.kind == Kind::App ? record.system.name() : record.target.image;
    if (record.name != expected) {
        found.push_back("record.name: " + record.name + " is not " + expected);
    }
    if (record.kind == Kind::Firmware && !record.file("app")) {
        found.emplace_back("record.files: no app");
    }
    if (const auto channel = channelOf(record.version); channel != record.channel) {
        found.push_back("record.channel: " + record.version + " is a " + channelName(channel) + " version");
    }
    if (!record.commit.starts_with(hashIn(record.version))) {
        found.push_back("record.commit: " + record.commit + " is not the commit in " + record.version);
    }
    checkFiles(record, found);
    return found;
}

} // namespace

uint8_t byteOf(const Json &number) { return number.get<uint8_t>(); }

protocol::Sha256Digest digestOf(const Json &text)
{
    protocol::Sha256Digest digest{};
    std::ranges::copy(parseHex(text.get_ref<const std::string &>()), digest.begin()); // the schema fixed its length
    return digest;
}

std::string joined(const std::vector<std::string> &lines)
{
    std::string text;
    for (const auto &line : lines) {
        text += (text.empty() ? "" : "; ") + line;
    }
    return text;
}

const char *methodName(Method method) noexcept { return kMethods[static_cast<size_t>(method)]; }

const RecordFile *PackageRecord::file(std::string_view role) const
{
    return findBy(files, role, &RecordFile::role);
}

ReadRecord readRecord(const Json &json)
{
    static const Schema schema(built_in::kPackageSchema);
    bool later = false;
    if (json.is_object() && json.contains("schema") && json["schema"].is_string()) {
        const auto version = schemaVersion(json["schema"].get_ref<const std::string &>(), kRecordMinor);
        if (version == SchemaVersion::OtherMajor) {
            return {};
        }
        later = version == SchemaVersion::LaterMinor;
    }
    if (auto found = schema.problems(json, "record", later); !found.empty()) {
        // A later minor version can have a value that we don't know, such as a new method.
        return {std::nullopt, later ? std::vector<std::string>{} : std::move(found)};
    }
    auto record = recordOf(json);
    if (auto found = contradictions(record); !found.empty()) {
        return {std::nullopt, std::move(found)};
    }
    return {std::move(record), {}};
}

PackageRecord parseRecord(std::string_view json)
{
    const auto parsed = parseJson(json);
    if (!parsed) {
        throw UpdateError(Code::Record, "the package record is not JSON");
    }
    auto read = readRecord(*parsed);
    if (!read.problems.empty()) {
        throw UpdateError(Code::Record, "the package record is wrong: " + joined(read.problems));
    }
    if (!read.record) {
        throw UpdateError(Code::Newer, "the package needs a newer DriveLink: update DriveLink first");
    }
    return std::move(*read.record);
}
} // namespace drivelink::update
