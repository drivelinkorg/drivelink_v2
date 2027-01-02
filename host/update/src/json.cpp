#include "json.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace drivelink::update {
namespace {

constexpr int kMaxDepth = 64;
struct TooDeep
{
};

// Lengths count Unicode code points: every byte but the continuation bytes of UTF-8.
size_t codePoints(const std::string &text)
{
    return static_cast<size_t>(
        std::ranges::count_if(text, [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; }));
}

bool isType(const Json &value, const std::string &name)
{
    if (name == "integer") {
        return value.is_number_integer();
    }
    if (name == "object") {
        return value.is_object();
    }
    if (name == "array") {
        return value.is_array();
    }
    if (name == "string") {
        return value.is_string();
    }
    if (name == "boolean") {
        return value.is_boolean();
    }
    throw std::logic_error("schema: unknown type " + name);
}

const Json &resolve(const Json &reference, const Json &root)
{
    constexpr std::string_view prefix = "#/$defs/";
    const auto &text = reference.get_ref<const std::string &>();
    if (!text.starts_with(prefix)) {
        throw std::logic_error("schema: unknown reference " + text);
    }
    return root.at("$defs").at(text.substr(prefix.size()));
}

bool below(const Json &a, const Json &b)
{
    // A number of a file can be larger than int64_t; the limits of our schemas are not negative.
    if (a.is_number_unsigned() && b.is_number_unsigned()) {
        return a.get<uint64_t>() < b.get<uint64_t>();
    }
    if (a.is_number_unsigned() != b.is_number_unsigned()) {
        return b.is_number_unsigned();
    }
    return a.get<int64_t>() < b.get<int64_t>();
}

} // namespace

std::optional<Json> parseJson(std::string_view text)
{
    if (text.starts_with("\xEF\xBB\xBF")) {
        return std::nullopt; // the library would skip a byte order mark, other readers don't
    }
    const auto depth = [](int level, Json::parse_event_t, const Json &) {
        if (level > kMaxDepth) {
            throw TooDeep{};
        }
        return true;
    };
    try {
        return Json::parse(text, depth);
    } catch (const Json::exception &) {
        return std::nullopt;
    } catch (const TooDeep &) {
        return std::nullopt;
    }
}

SchemaVersion schemaVersion(std::string_view given, std::string_view own_minor)
{
    const auto dot = given.find('.');
    if (given.substr(0, dot) != kSchemaMajor) {
        return SchemaVersion::OtherMajor;
    }
    const auto minor = dot == std::string_view::npos ? std::string_view{} : given.substr(dot + 1);
    const bool number = !minor.empty() && std::ranges::all_of(minor, [](char c) { return c >= '0' && c <= '9'; });
    if (!number) {
        return SchemaVersion::Ours; // the schema's own pattern refuses it
    }
    const auto digits = minor.substr(std::min(minor.find_first_not_of('0'), minor.size()));
    const auto own = own_minor.substr(std::min(own_minor.find_first_not_of('0'), own_minor.size()));
    const bool later = digits.size() != own.size() ? digits.size() > own.size() : digits > own;
    return later ? SchemaVersion::LaterMinor : SchemaVersion::Ours;
}

// One check of one value.
struct Schema::Walk
{
    const Schema &schema;
    bool later;
    std::vector<std::string> found{};

    void add(const std::string &at, const std::string &text) { found.push_back(at + ": " + text); }

    bool fits(const Json &value, const Json &rule, const std::string &at) const
    {
        Walk walk{schema, false};
        walk.check(value, rule, at);
        return walk.found.empty();
    }

    void text(const Json &value, const Json &rule, const std::string &at)
    {
        const auto &string = value.get_ref<const std::string &>();
        const auto length = codePoints(string);
        if (rule.contains("maxLength") && length > rule["maxLength"].get<size_t>()) {
            // std::regex recurses for each character, so a longer text never gets to the pattern.
            add(at, "is longer than " + rule["maxLength"].dump() + " characters");
            return;
        }
        if (rule.contains("minLength") && length < rule["minLength"].get<size_t>()) {
            add(at, "is shorter than " + rule["minLength"].dump() + " characters");
        }
        if (rule.contains("pattern")) {
            const auto pattern = schema.m_patterns.find(rule["pattern"].get_ref<const std::string &>());
            if (!std::regex_match(string, pattern->second)) {
                add(at, "has the wrong form");
            }
        }
    }

    void object(const Json &value, const Json &rule, const std::string &at)
    {
        for (const auto &name : rule.value("required", Json::array())) {
            if (!value.contains(name.get_ref<const std::string &>())) {
                add(at, name.get<std::string>() + " is missing");
            }
        }
        const auto known = rule.find("properties");
        const bool closed = rule.contains("additionalProperties") && !rule["additionalProperties"].get<bool>();
        for (const auto &[name, item] : value.items()) {
            if (known != rule.end() && known->contains(name)) {
                check(item, (*known)[name], at + "." + name);
            } else if (closed && !later) {
                add(at, name + " is unknown");
            }
        }
    }

    void array(const Json &value, const Json &rule, const std::string &at)
    {
        if (rule.contains("minItems") && value.size() < rule["minItems"].get<size_t>()) {
            add(at, "needs at least " + rule["minItems"].dump() + " items");
        }
        if (rule.value("uniqueItems", false)) {
            auto items = value.get<std::vector<Json>>();
            std::ranges::sort(items);
            if (std::ranges::adjacent_find(items) != items.end()) {
                add(at, "has an item twice");
            }
        }
        if (const auto items = rule.find("items"); items != rule.end()) {
            for (size_t i = 0; i < value.size(); ++i) {
                check(value[i], *items, at + "[" + std::to_string(i) + "]");
            }
        }
    }

    void check(const Json &value, const Json &rule, const std::string &at)
    {
        if (rule.contains("$ref")) {
            check(value, resolve(rule["$ref"], schema.m_root), at);
        }
        if (rule.contains("type") && !isType(value, rule["type"].get_ref<const std::string &>())) {
            add(at, "must be of type " + rule["type"].get<std::string>());
            return;
        }
        if (rule.contains("const") && value != rule["const"]) {
            add(at, "must be " + rule["const"].dump());
        }
        if (rule.contains("enum") && std::ranges::find(rule["enum"], value) == rule["enum"].end()) {
            add(at, "is none of " + rule["enum"].dump());
        }
        if (value.is_string()) {
            text(value, rule, at);
        }
        if (value.is_number_integer() && ((rule.contains("minimum") && below(value, rule["minimum"])) ||
                                          (rule.contains("maximum") && below(rule["maximum"], value)))) {
            add(at, value.dump() + " is out of range");
        }
        if (value.is_object()) {
            object(value, rule, at);
        }
        if (value.is_array()) {
            array(value, rule, at);
        }
        if (const auto parts = rule.find("allOf"); parts != rule.end()) {
            for (const auto &part : *parts) {
                check(value, part, at);
            }
        }
        if (rule.contains("if") && rule.contains("then") && fits(value, rule["if"], at)) {
            check(value, rule["then"], at);
        }
    }
};

Schema::Schema(const char *text) : m_root(Json::parse(text)) { prepare(m_root); }

// Compiles the patterns, and refuses a keyword without support instead of ignoring it.
void Schema::prepare(const Json &schema)
{
    static constexpr std::array known{"$schema",   "title",     "description", "$defs",      "$ref",     "type",
                                      "const",     "enum",      "pattern",     "minLength",  "maxLength", "minimum",
                                      "maximum",   "required",  "properties",  "additionalProperties", "items",
                                      "minItems",  "uniqueItems", "allOf",     "if",         "then"};
    for (const auto &[keyword, value] : schema.items()) {
        if (std::ranges::find(known, keyword) == known.end()) {
            throw std::logic_error("schema: keyword without support: " + keyword);
        }
        if (keyword == "pattern") {
            m_patterns.try_emplace(value.get<std::string>(), value.get<std::string>());
        } else if (keyword == "$defs" || keyword == "properties") {
            for (const auto &part : value) {
                prepare(part);
            }
        } else if (keyword == "allOf") {
            for (const auto &part : value) {
                prepare(part);
            }
        } else if (keyword == "items" || keyword == "if" || keyword == "then") {
            prepare(value);
        }
    }
}

std::vector<std::string> Schema::problems(const Json &value, const std::string &name, bool later) const
{
    Walk walk{*this, later};
    walk.check(value, m_root, name);
    return std::move(walk.found);
}
} // namespace drivelink::update
