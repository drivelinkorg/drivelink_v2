#pragma once
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace drivelink::update {
using Json = nlohmann::json;

// JSON from a source we don't control. Nothing for a text that isn't JSON, or that is nested so
// deeply that walking through it could use up the stack.
std::optional<Json> parseJson(std::string_view text);

// Checks a value against a schema, for the part of JSON Schema 2020-12 that packaging/channels
// uses: the same as tools/json_schema.py, with the same rules for a later minor version.
class Schema
{
  public:
    // Throws std::logic_error for a keyword or reference it doesn't know: the schema is ours.
    explicit Schema(const char *text);
    // What is wrong with `value`, as readable lines; empty when it fits. With `later` the value is of a
    // later minor version, and fields that the schema doesn't know are no problem.
    std::vector<std::string> problems(const Json &value, const std::string &name, bool later) const;

  private:
    struct Walk;
    void prepare(const Json &schema);

    Json m_root;
    std::map<std::string, std::regex, std::less<>> m_patterns;
};

// `major.minor` of a schema version, compared with our own major.
enum class SchemaVersion
{
    Ours,       // the same version, or an older minor one
    LaterMinor, // has fields we may not know
    OtherMajor
};
SchemaVersion schemaVersion(std::string_view given);
inline constexpr std::string_view kSchemaMajor = "1";
inline constexpr std::string_view kSchemaMinor = "0";
} // namespace drivelink::update
