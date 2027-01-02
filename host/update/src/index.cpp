#include "drivelink/update/index.hpp"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

#include "built_in.hpp"
#include "drivelink/client.hpp"
#include "drivelink/update/error.hpp"
#include "monocypher-ed25519.h"
#include "record_json.hpp"

namespace drivelink::update {
namespace {

using Signature = std::array<uint8_t, 64>;
constexpr int kFormat = 1;

struct Envelope
{
    std::string payload, key;
    Signature signature{};
};

[[noreturn]] void refuse(Code code, const std::string &text) { throw UpdateError(code, text); }
[[noreturn]] void notAnIndex() { refuse(Code::Envelope, "not a channel index"); }

// The 64 bytes of a signature in strict base64: 86 digits and two `=`.
bool decodeSignature(std::string_view text, Signature &out)
{
    constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (text.size() != 88 || !text.ends_with("==")) {
        return false;
    }
    uint32_t bits = 0;
    unsigned count = 0;
    size_t at = 0;
    for (const char c : text.substr(0, 86)) {
        const auto value = digits.find(c);
        if (value == std::string_view::npos) {
            return false;
        }
        bits = (bits << 6U) | static_cast<uint32_t>(value);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out[at++] = static_cast<uint8_t>(bits >> count);
        }
    }
    return at == out.size();
}

Envelope openEnvelope(std::string_view file)
{
    if (file.size() > kMaxIndexBytes) {
        refuse(Code::Envelope, "the index has more than " + std::to_string(kMaxIndexBytes) + " bytes");
    }
    const auto outer = parseJson(file);
    if (!outer || !outer->is_object()) {
        notAnIndex();
    }
    const auto format = outer->find("format");
    if (format == outer->end() || !format->is_number_integer()) {
        notAnIndex();
    }
    if (*format != kFormat) {
        refuse(Code::Newer, "the index has format " + format->dump() + ": update DriveLink first");
    }
    const auto payload = outer->find("payload");
    const auto signature = outer->find("signature");
    if (outer->size() != 3 || payload == outer->end() || !payload->is_string() || signature == outer->end() ||
        !signature->is_object() || signature->size() != 2) {
        notAnIndex();
    }
    const auto key = signature->find("key");
    const auto value = signature->find("value");
    Envelope envelope;
    if (key == signature->end() || !key->is_string() || value == signature->end() || !value->is_string() ||
        !decodeSignature(value->get_ref<const std::string &>(), envelope.signature)) {
        notAnIndex();
    }
    envelope.payload = payload->get<std::string>();
    envelope.key = key->get<std::string>();
    return envelope;
}

struct Signer
{
    PublicKey key{};
    bool spare = false;
};

Signer signerOf(const std::string &id, Channel channel, const ChannelKeys &keys, const std::string &spare_seen)
{
    const std::string name = channelName(channel);
    if (!keys.any()) {
        refuse(Code::NoKey, "this DriveLink has no key for the channel " + name);
    }
    if (keys.current && keyId(*keys.current) == id) {
        if (keys.spare && keyId(*keys.spare) == spare_seen) {
            refuse(Code::OldKey, "the key " + id + " was replaced by the spare key " + spare_seen);
        }
        return {*keys.current, false};
    }
    if (keys.spare && keyId(*keys.spare) == id) {
        return {*keys.spare, true};
    }
    refuse(Code::UnknownKey, "the key " + id + " doesn't belong to the channel " + name);
}

Json openPayload(const std::string &payload)
{
    static const Schema schema(built_in::kIndexSchema);
    auto list = parseJson(payload);
    if (!list) {
        refuse(Code::Schema, "the list of versions is not JSON");
    }
    bool later = false;
    if (list->is_object() && list->contains("schema") && (*list)["schema"].is_string()) {
        const auto &given = (*list)["schema"].get_ref<const std::string &>();
        const auto version = schemaVersion(given, kIndexMinor);
        if (version == SchemaVersion::OtherMajor) {
            refuse(Code::Newer, "the list of versions has schema " + given + ": update DriveLink first");
        }
        later = version == SchemaVersion::LaterMinor;
    }
    if (const auto found = schema.problems(*list, "index", later); !found.empty()) {
        refuse(Code::Schema, joined(found));
    }
    return std::move(*list);
}

Download downloadOf(const Json &json)
{
    return {json["name"].get<std::string>(), json["url"].get<std::string>(), json["size"].get<uint32_t>(),
            digestOf(json["sha256"])};
}

bool sameFiles(const std::vector<RecordFile> &files, const std::vector<Download> &downloads)
{
    return std::ranges::equal(files, downloads, [](const RecordFile &file, const Download &download) {
        return file.name == download.name && file.size == download.size && file.sha256 == download.sha256;
    });
}

// What is wrong with a package that we can read.
std::vector<std::string> packageProblems(const IndexVersion &entry, const PackageRecord &record,
                                         const std::vector<Download> &downloads)
{
    std::vector<std::string> found;
    if (record.version != entry.version || record.commit != entry.commit) {
        found.emplace_back("its record is of another version or commit");
    }
    if (!record.public_allowed) {
        found.push_back("not for a public channel: " + record.not_public_reason);
    }
    if (record.kind == Kind::App) {
        if (!sameFiles(record.files, downloads)) {
            found.emplace_back("its downloads are not the files of its record");
        }
    } else if (downloads.size() != 1 ||
               downloads[0].name != "drivelink-firmware-" + record.version + "-" + record.name + ".zip") {
        found.emplace_back("its download is not its zip");
    }
    return found;
}

// The name of a ROS package's file of this version: ros-<distro>-drivelink[-<word>...]_<version>~ubuntu<release>_<arch>.deb
bool isRosFile(std::string_view name, std::string_view version)
{
    const auto lower = [](std::string_view text) {
        return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= 'a' && c <= 'z'; });
    };
    const auto digits = [](std::string_view text) {
        return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
    };
    const auto split = name.find('_');
    if (split == name.npos || !name.starts_with("ros-")) {
        return false;
    }
    auto package = name.substr(4, split - 4);
    size_t word = 0;
    for (; !package.empty(); ++word) {
        const auto end = package.find('-');
        const auto text = package.substr(0, end);
        if (!lower(text) || (word == 1 && text != "drivelink") || end == package.size() - 1) {
            return false;
        }
        package.remove_prefix(end == package.npos ? package.size() : end + 1);
    }
    auto rest = name.substr(split + 1);
    std::string debian(version);
    std::ranges::replace(debian, '-', '~');
    debian += "~ubuntu";
    if (word < 2 || !rest.starts_with(debian)) {
        return false;
    }
    rest.remove_prefix(debian.size());
    const auto dot = rest.find('.');
    const auto end = rest.find('_');
    return dot != rest.npos && end != rest.npos && dot < end && digits(rest.substr(0, dot)) &&
           digits(rest.substr(dot + 1, end - dot - 1)) && (rest.substr(end) == "_amd64.deb" || rest.substr(end) == "_arm64.deb");
}

void checkRos(const IndexVersion &entry, std::vector<std::string> &found)
{
    for (auto file = entry.ros.begin(); file != entry.ros.end(); ++file) {
        if (!isRosFile(file->name, entry.version)) {
            found.push_back(entry.version + ": " + file->name + " is not a ROS package of this version");
        }
        if (std::any_of(entry.ros.begin(), file, [&](const Download &other) { return other.name == file->name; })) {
            found.push_back(entry.version + ": a ROS package is listed twice");
        }
    }
}

IndexVersion versionOf(const Json &json, std::vector<std::string> &found)
{
    IndexVersion entry{json["version"].get<std::string>(),   json["commit"].get<std::string>(),
                       json["published"].get<std::string>(), json["changelog"].get<std::string>(),
                       std::nullopt,                         {},
                       {}};
    if (const auto withdrawn = json.find("withdrawn"); withdrawn != json.end()) {
        entry.withdrawn = (*withdrawn)["reason"].get<std::string>();
    }
    if (const auto ros = json.find("ros"); ros != json.end()) {
        std::ranges::transform(*ros, std::back_inserter(entry.ros), downloadOf);
        checkRos(entry, found);
    }
    for (const auto &item : json["packages"]) {
        IndexPackage package{item["record"]["name"].get<std::string>(), std::nullopt, {}};
        if (entry.package(package.name)) {
            found.push_back(entry.version + ": " + package.name + " is listed twice");
        }
        std::ranges::transform(item["downloads"], std::back_inserter(package.downloads), downloadOf);
        auto read = readRecord(item["record"]);
        package.record = std::move(read.record);
        auto problems = package.record ? packageProblems(entry, *package.record, package.downloads) : std::move(read.problems);
        for (const auto &problem : problems) {
            found.push_back(entry.version + " " + package.name + ": " + problem);
        }
        entry.packages.push_back(std::move(package));
    }
    return entry;
}

void checkOrder(const Json &versions, Channel channel)
{
    std::optional<Version> before;
    for (const auto &entry : versions) {
        const auto &name = entry["version"].get_ref<const std::string &>();
        auto version = parseVersion(name);
        if (!version || version->channel != channel) {
            refuse(Code::Content, name + " is not a version of the channel " + channelName(channel));
        }
        if (before && compareVersions(*version, *before) >= 0) {
            refuse(Code::Content, "the versions are not in order, newest first");
        }
        before = std::move(version);
    }
}

std::optional<PublicKey> keyOf(const Json &json)
{
    if (json.is_null()) {
        return std::nullopt;
    }
    const auto &text = json.get_ref<const std::string &>();
    PublicKey key{};
    if (text.size() != 2 * key.size()) {
        throw std::logic_error("keys: a key has 64 hex digits");
    }
    std::ranges::copy(parseHex(text), key.begin());
    return key;
}

} // namespace

const ChannelKeys &Keys::of(Channel channel) const
{
    static constexpr ChannelKeys none;
    return channel == Channel::Release ? release : channel == Channel::Main ? main : none;
}

Keys parseKeys(std::string_view json)
{
    try {
        const auto parsed = Json::parse(json);
        const auto of = [&parsed](const char *channel) {
            return ChannelKeys{keyOf(parsed.at(channel).at("current")), keyOf(parsed.at(channel).at("spare"))};
        };
        return {of("release"), of("main")};
    } catch (const Json::exception &error) {
        throw std::logic_error(std::string("keys: ") + error.what());
    }
}

const Keys &builtInKeys()
{
    static const Keys keys = parseKeys(built_in::kKeys);
    return keys;
}

std::string keyId(const PublicKey &key)
{
    const auto digest = protocol::sha256(key);
    return hex(std::span(digest).first<8>());
}

const IndexPackage *IndexVersion::package(std::string_view name) const
{
    return findBy(packages, name, &IndexPackage::name);
}

const IndexVersion *Index::version(std::string_view name) const
{
    return findBy(versions, name, &IndexVersion::version);
}

std::chrono::sys_seconds Index::publishedAt() const
{
    // The schema fixed the form: 2027-01-01T13:00:00Z.
    const auto number = [this](size_t at, size_t digits) { return std::stoi(published.substr(at, digits)); };
    const std::chrono::year_month_day day{std::chrono::year(number(0, 4)),
                                          std::chrono::month(static_cast<unsigned>(number(5, 2))),
                                          std::chrono::day(static_cast<unsigned>(number(8, 2)))};
    return std::chrono::sys_days(day) + std::chrono::hours(number(11, 2)) + std::chrono::minutes(number(14, 2)) +
           std::chrono::seconds(number(17, 2));
}

Index readIndex(std::string_view file, Channel channel, const Keys &keys, const ReaderMemory &memory)
{
    const auto envelope = openEnvelope(file);
    const auto signer = signerOf(envelope.key, channel, keys.of(channel), memory.spare_seen);
    if (crypto_ed25519_check(envelope.signature.data(), signer.key.data(),
                             reinterpret_cast<const uint8_t *>(envelope.payload.data()), envelope.payload.size()) != 0) {
        refuse(Code::Signature, "the signature of the index is wrong");
    }
    // From here on the content is ours.
    const auto list = openPayload(envelope.payload);
    Index index;
    index.channel = channel;
    index.sequence = list["sequence"].get<uint64_t>();
    index.published = list["published"].get<std::string>();
    index.key = envelope.key;
    index.spare_key = signer.spare;
    if (list["channel"] != channelName(channel)) {
        refuse(Code::Channel, "the index is of the channel " + list["channel"].get<std::string>() + ", not " +
                                  channelName(channel));
    }
    if (index.sequence < memory.sequence) {
        refuse(Code::Sequence, "the index has sequence " + std::to_string(index.sequence) + ", older than " +
                                   std::to_string(memory.sequence));
    }
    checkOrder(list["versions"], channel);
    std::vector<std::string> found;
    for (const auto &entry : list["versions"]) {
        index.versions.push_back(versionOf(entry, found));
    }
    if (!found.empty()) {
        refuse(Code::Content, joined(found));
    }
    return index;
}
} // namespace drivelink::update
