#pragma once

#include "core/types.hpp"
#include "mcp/json_rpc.hpp"

#include <string>
#include <vector>

// A validator for the JSON Schema 2020-12 subset the tool schemas use. It is deliberately strict about the
// schema itself: a keyword it does not implement is reported by schema_problems instead of being ignored.
namespace vidchopper::mcp {

struct SchemaViolation {
    // A JSON Pointer to the offending value, "" for the root.
    std::string pointer;
    std::string message;
    // For a property the schema does not allow: the allowed property it most likely stands for, or "".
    std::string suggestion;

    [[nodiscard]] auto operator==(const SchemaViolation&) const -> bool = default;
};

struct SchemaValidation {
    std::vector<SchemaViolation> violations;
    // Violations found beyond the reporting bound.
    size_t omitted_count {0};

    [[nodiscard]] auto ok() const noexcept -> bool {
        return violations.empty();
    }
};

inline constexpr auto default_schema_violation_limit = size_t {8};

[[nodiscard]] auto validate_against_schema(const Json& schema,
    const Json& instance,
    size_t violation_limit = default_schema_violation_limit) -> SchemaValidation;

// Problems that make a schema unusable here: unsupported keywords, wrong keyword value types, a missing type.
[[nodiscard]] auto schema_problems(const Json& schema) -> std::vector<std::string>;

// Builders for the tool schemas. Every object is closed (additionalProperties false).
namespace schema {

struct Property {
    std::string name;
    Json definition;
    bool required {false};
};

[[nodiscard]] auto string_type(std::string description, size_t min_length = 0, size_t max_length = 4096) -> Json;
[[nodiscard]] auto integer_type(std::string description, i64 minimum, i64 maximum) -> Json;
[[nodiscard]] auto number_type(std::string description) -> Json;
[[nodiscard]] auto boolean_type(std::string description) -> Json;
[[nodiscard]] auto enum_type(const std::vector<std::string>& values, std::string description) -> Json;
[[nodiscard]] auto const_type(std::string value) -> Json;
[[nodiscard]] auto array_type(Json items, size_t max_items, std::string description, size_t min_items = 0) -> Json;
[[nodiscard]] auto object_type(const std::vector<Property>& properties, std::string description = {}) -> Json;
[[nodiscard]] auto one_of(std::vector<Json> alternatives, std::string description = {}) -> Json;

} // namespace schema

} // namespace vidchopper::mcp
