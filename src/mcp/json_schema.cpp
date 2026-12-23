#include "mcp/json_schema.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <regex>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace vidchopper::mcp {

namespace {

constexpr auto annotation_keywords =
    std::to_array<std::string_view>({"$schema", "title", "description", "default", "examples", "$comment"});
constexpr auto validation_keywords = std::to_array<std::string_view>({"type",
    "properties",
    "required",
    "additionalProperties",
    "enum",
    "const",
    "minimum",
    "maximum",
    "minLength",
    "maxLength",
    "pattern",
    "minItems",
    "maxItems",
    "items",
    "oneOf"});
constexpr auto maximum_pattern_subject_bytes = size_t {256};

class Collector final {
public:
    explicit Collector(const size_t limit)
        : limit_ {limit} {
    }

    auto add(const std::string_view pointer, std::string message, std::string suggestion = {}) -> void {
        if (validation_.violations.size() >= limit_) {
            ++validation_.omitted_count;
            return;
        }
        validation_.violations.push_back(SchemaViolation {
            .pointer = std::string {pointer}, .message = std::move(message), .suggestion = std::move(suggestion)});
    }

    // Further violations are only counted, so there is no point in wording them.
    [[nodiscard]] auto full() const noexcept -> bool {
        return validation_.violations.size() >= limit_;
    }

    [[nodiscard]] auto take() -> SchemaValidation {
        return std::move(validation_);
    }

private:
    size_t limit_ {default_schema_violation_limit};
    SchemaValidation validation_;
};

[[nodiscard]] auto contains_keyword(
    const std::span<const std::string_view> keywords, const std::string_view key) -> bool {
    return std::ranges::find(keywords, key) != keywords.end();
}

[[nodiscard]] auto type_matches(const Json& instance, const std::string_view type) -> bool {
    if (type == "object") {
        return instance.is_object();
    }
    if (type == "array") {
        return instance.is_array();
    }
    if (type == "string") {
        return instance.is_string();
    }
    if (type == "boolean") {
        return instance.is_boolean();
    }
    if (type == "null") {
        return instance.is_null();
    }
    if (type == "number") {
        return instance.is_number();
    }
    if (type == "integer") {
        if (instance.is_number_integer()) {
            return true;
        }
        if (instance.is_number_float()) {
            const auto value = instance.get<f64>();
            return std::isfinite(value) && std::floor(value) == value;
        }
    }
    return false;
}

[[nodiscard]] auto json_pointer_child(const std::string_view parent, const std::string_view token) -> std::string {
    auto escaped = std::string {};
    for (const char character : token) {
        if (character == '~') {
            escaped += "~0";
        } else if (character == '/') {
            escaped += "~1";
        } else {
            escaped.push_back(character);
        }
    }
    return std::format("{}/{}", parent, escaped);
}

[[nodiscard]] auto utf8_length(const std::string& text) -> size_t {
    auto count = size_t {0};
    for (const char character : text) {
        if ((static_cast<unsigned char>(character) & 0xC0U) != 0x80U) {
            ++count;
        }
    }
    return count;
}

[[nodiscard]] auto type_names(const Json& type) -> std::vector<std::string> {
    auto names = std::vector<std::string> {};
    if (type.is_string()) {
        names.push_back(type.get<std::string>());
    } else if (type.is_array()) {
        for (const Json& entry : type) {
            if (entry.is_string()) {
                names.push_back(entry.get<std::string>());
            }
        }
    }
    return names;
}

[[nodiscard]] auto describe_types(const std::vector<std::string>& names) -> std::string {
    auto text = std::string {};
    for (const std::string& name : names) {
        text += text.empty() ? name : " or " + name;
    }
    return text;
}

auto validate_node(const Json& schema, const Json& instance, const std::string& pointer, Collector& collector) -> void;

[[nodiscard]] auto edit_distance(const std::string_view left, const std::string_view right) -> size_t {
    auto previous = std::vector<size_t>(right.size() + 1);
    for (auto column = size_t {0}; column <= right.size(); ++column) {
        previous[column] = column;
    }
    for (auto row = size_t {1}; row <= left.size(); ++row) {
        auto current = std::vector<size_t>(right.size() + 1);
        current[0] = row;
        for (auto column = size_t {1}; column <= right.size(); ++column) {
            const size_t substitution = previous[column - 1] + (left[row - 1] == right[column - 1] ? 0 : 1);
            current[column] = (std::min)({previous[column] + 1, current[column - 1] + 1, substitution});
        }
        previous = std::move(current);
    }
    return previous[right.size()];
}

// The allowed property that a rejected property name most likely stands for. This only words the error; it never
// changes what the schema accepts. A property the caller already supplied is not offered again. The nearest spelling
// wins when it differs by at most half the longer name (chapters_file for chapter_files). Otherwise, when the call has
// exactly one rejected property and is missing exactly one required property, that property is the likely meaning
// (path for source).
[[nodiscard]] auto likely_property(
    const std::string_view rejected, const Json& schema, const Json& instance) -> std::string {
    if (!schema.contains("properties")) {
        return {};
    }
    auto best = std::string {};
    auto best_distance = std::numeric_limits<size_t>::max();
    for (const auto& [name, definition] : schema["properties"].items()) {
        if (instance.contains(name)) {
            continue;
        }
        // The distance is at least the difference in length, so these cannot be close enough.
        if (rejected.size() > name.size() * 2 || name.size() > rejected.size() * 2) {
            continue;
        }
        const size_t distance = edit_distance(rejected, name);
        if (distance < best_distance && distance * 2 <= (std::max)(rejected.size(), name.size())) {
            best = name;
            best_distance = distance;
        }
    }
    if (!best.empty() || !schema.contains("required")) {
        return best;
    }
    const Json& properties = schema["properties"];
    const auto rejected_count = std::ranges::count_if(
        instance.items(), [&properties](const auto& entry) -> bool { return !properties.contains(entry.key()); });
    if (rejected_count != 1) {
        return {};
    }
    for (const Json& name : schema["required"]) {
        const auto& required = name.get_ref<const std::string&>();
        if (instance.contains(required)) {
            continue;
        }
        if (!best.empty()) {
            return {};
        }
        best = required;
    }
    return best;
}

[[nodiscard]] auto allowed_property_names(const Json& schema) -> std::string {
    auto names = std::string {};
    if (schema.contains("properties")) {
        for (const auto& [name, definition] : schema["properties"].items()) {
            names += names.empty() ? name : ", " + name;
        }
    }
    return names;
}

[[nodiscard]] auto count_violations(const Json& schema, const Json& instance) -> SchemaValidation {
    auto collector = Collector {default_schema_violation_limit};
    validate_node(schema, instance, "", collector);
    return collector.take();
}

[[nodiscard]] auto discriminator_of(const Json& alternative) -> const Json* {
    if (!alternative.contains("properties") || !alternative["properties"].contains("kind")) {
        return nullptr;
    }
    const Json& kind = alternative["properties"]["kind"];
    return kind.contains("const") ? &kind["const"] : nullptr;
}

auto validate_one_of(
    const Json& alternatives, const Json& instance, const std::string& pointer, Collector& collector) -> void {
    auto matches = size_t {0};
    for (const Json& alternative : alternatives) {
        if (count_violations(alternative, instance).ok()) {
            ++matches;
        }
    }
    if (matches == 1) {
        return;
    }
    if (matches > 1) {
        collector.add(pointer, "matches more than one allowed shape.");
        return;
    }

    if (instance.is_object() && instance.contains("kind") && instance["kind"].is_string()) {
        auto known = std::string {};
        for (const Json& alternative : alternatives) {
            const Json* const discriminator = discriminator_of(alternative);
            if (discriminator == nullptr) {
                continue;
            }
            if (*discriminator == instance["kind"]) {
                validate_node(alternative, instance, pointer, collector);
                return;
            }
            known += known.empty() ? discriminator->get<std::string>() : ", " + discriminator->get<std::string>();
        }
        if (!known.empty()) {
            collector.add(json_pointer_child(pointer, "kind"), std::format("must be one of: {}.", known));
            return;
        }
    }
    collector.add(pointer, "does not match any allowed shape.");
}

auto validate_object(
    const Json& schema, const Json& instance, const std::string& pointer, Collector& collector) -> void {
    const Json empty_properties = Json::object();
    const Json& properties = schema.contains("properties") ? schema["properties"] : empty_properties;
    for (const auto& [name, value] : instance.items()) {
        const std::string child = json_pointer_child(pointer, name);
        if (properties.contains(name)) {
            validate_node(properties[name], value, child, collector);
            continue;
        }
        if (!schema.contains("additionalProperties")) {
            continue;
        }
        const Json& additional = schema["additionalProperties"];
        if (additional.is_boolean()) {
            if (additional.get<bool>()) {
                continue;
            }
            // Finding a suggestion walks every property, which would make a request with many unknown ones quadratic.
            if (collector.full()) {
                collector.add(child, {});
            } else {
                const std::string suggestion = likely_property(name, schema, instance);
                if (!suggestion.empty()) {
                    collector.add(
                        child, std::format("is not an allowed property. Did you mean `{}`?", suggestion), suggestion);
                } else if (const std::string allowed = allowed_property_names(schema); !allowed.empty()) {
                    collector.add(child, std::format("is not an allowed property. Allowed properties: {}.", allowed));
                } else {
                    collector.add(child, "is not an allowed property.");
                }
            }
        } else {
            validate_node(additional, value, child, collector);
        }
    }

    // After the properties, so that a rejected name (and what it probably meant) is reported before the property it
    // leaves missing.
    if (schema.contains("required")) {
        for (const Json& name : schema["required"]) {
            if (!instance.contains(name.get<std::string>())) {
                collector.add(json_pointer_child(pointer, name.get<std::string>()), "is required.");
            }
        }
    }
}

auto validate_array(
    const Json& schema, const Json& instance, const std::string& pointer, Collector& collector) -> void {
    if (schema.contains("minItems") && instance.size() < schema["minItems"].get<size_t>()) {
        collector.add(pointer, std::format("must contain at least {} item(s).", schema["minItems"].get<size_t>()));
    }
    if (schema.contains("maxItems") && instance.size() > schema["maxItems"].get<size_t>()) {
        collector.add(pointer, std::format("must contain at most {} item(s).", schema["maxItems"].get<size_t>()));
    }
    if (schema.contains("items")) {
        for (auto index = size_t {0}; index < instance.size(); ++index) {
            validate_node(schema["items"], instance[index], std::format("{}/{}", pointer, index), collector);
        }
    }
}

auto validate_string(
    const Json& schema, const Json& instance, const std::string& pointer, Collector& collector) -> void {
    const auto& text = instance.get_ref<const std::string&>();
    const size_t length = utf8_length(text);
    if (schema.contains("minLength") && length < schema["minLength"].get<size_t>()) {
        collector.add(
            pointer, std::format("must be at least {} character(s) long.", schema["minLength"].get<size_t>()));
    }
    if (schema.contains("maxLength") && length > schema["maxLength"].get<size_t>()) {
        collector.add(pointer, std::format("must be at most {} character(s) long.", schema["maxLength"].get<size_t>()));
    }
    if (schema.contains("pattern")) {
        const auto pattern = schema["pattern"].get<std::string>();
        const bool matches = text.size() <= maximum_pattern_subject_bytes
            && std::regex_search(text, std::regex {pattern, std::regex::ECMAScript});
        if (!matches) {
            collector.add(pointer, std::format("must match the pattern {}.", pattern));
        }
    }
}

auto validate_number(
    const Json& schema, const Json& instance, const std::string& pointer, Collector& collector) -> void {
    const auto value = instance.get<f64>();
    if (schema.contains("minimum") && value < schema["minimum"].get<f64>()) {
        collector.add(pointer, std::format("must be at least {}.", schema["minimum"].dump()));
    }
    if (schema.contains("maximum") && value > schema["maximum"].get<f64>()) {
        collector.add(pointer, std::format("must be at most {}.", schema["maximum"].dump()));
    }
}

auto validate_node(const Json& schema, const Json& instance, const std::string& pointer, Collector& collector) -> void {
    if (schema.contains("type")) {
        const std::vector<std::string> names = type_names(schema["type"]);
        const bool matches = std::ranges::any_of(
            names, [&instance](const std::string& name) -> bool { return type_matches(instance, name); });
        if (!matches) {
            collector.add(pointer, std::format("must be of type {}.", describe_types(names)));
            return;
        }
    }
    if (schema.contains("const") && instance != schema["const"]) {
        collector.add(pointer, std::format("must equal {}.", schema["const"].dump()));
        return;
    }
    if (schema.contains("enum")) {
        const bool listed = std::ranges::any_of(
            schema["enum"], [&instance](const Json& allowed) -> bool { return allowed == instance; });
        if (!listed) {
            auto allowed_text = std::string {};
            for (const Json& allowed : schema["enum"]) {
                allowed_text += allowed_text.empty() ? allowed.dump() : ", " + allowed.dump();
            }
            collector.add(pointer, std::format("must be one of: {}.", allowed_text));
            return;
        }
    }
    if (instance.is_object()) {
        validate_object(schema, instance, pointer, collector);
    } else if (instance.is_array()) {
        validate_array(schema, instance, pointer, collector);
    } else if (instance.is_string()) {
        validate_string(schema, instance, pointer, collector);
    } else if (instance.is_number()) {
        validate_number(schema, instance, pointer, collector);
    }
    if (schema.contains("oneOf")) {
        validate_one_of(schema["oneOf"], instance, pointer, collector);
    }
}

auto collect_schema_problems(
    const Json& schema, const std::string& pointer, std::vector<std::string>& problems) -> void {
    if (!schema.is_object()) {
        problems.push_back(std::format("{}: a schema must be an object.", pointer));
        return;
    }
    for (const auto& [keyword, value] : schema.items()) {
        const bool known =
            contains_keyword(annotation_keywords, keyword) || contains_keyword(validation_keywords, keyword);
        if (!known) {
            problems.push_back(std::format("{}: unsupported keyword '{}'.", pointer, keyword));
        }
        static_cast<void>(value);
    }
    if (!schema.contains("type") && !schema.contains("oneOf") && !schema.contains("const")) {
        problems.push_back(std::format("{}: a schema needs a type, oneOf or const.", pointer));
    }
    if (schema.contains("properties")) {
        for (const auto& [name, child] : schema["properties"].items()) {
            collect_schema_problems(child, json_pointer_child(pointer + "/properties", name), problems);
        }
    }
    if (schema.contains("items")) {
        collect_schema_problems(schema["items"], pointer + "/items", problems);
    }
    if (schema.contains("oneOf")) {
        for (auto index = size_t {0}; index < schema["oneOf"].size(); ++index) {
            collect_schema_problems(schema["oneOf"][index], std::format("{}/oneOf/{}", pointer, index), problems);
        }
    }
    if (schema.contains("required") && schema.contains("properties")) {
        for (const Json& name : schema["required"]) {
            if (!schema["properties"].contains(name.get<std::string>())) {
                problems.push_back(
                    std::format("{}: required property '{}' is not declared.", pointer, name.get<std::string>()));
            }
        }
    }
}

[[nodiscard]] auto with_description(Json schema, std::string description) -> Json {
    if (!description.empty()) {
        schema["description"] = std::move(description);
    }
    return schema;
}

} // namespace

auto validate_against_schema(
    const Json& schema, const Json& instance, const size_t violation_limit) -> SchemaValidation {
    auto collector = Collector {violation_limit};
    validate_node(schema, instance, "", collector);
    return collector.take();
}

auto schema_problems(const Json& schema) -> std::vector<std::string> {
    auto problems = std::vector<std::string> {};
    collect_schema_problems(schema, "", problems);
    return problems;
}

namespace schema {

auto string_type(std::string description, const size_t min_length, const size_t max_length) -> Json {
    auto definition = Json {{"type", "string"}, {"minLength", min_length}, {"maxLength", max_length}};
    return with_description(std::move(definition), std::move(description));
}

auto integer_type(std::string description, const i64 minimum, const i64 maximum) -> Json {
    auto definition = Json {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
    return with_description(std::move(definition), std::move(description));
}

auto number_type(std::string description) -> Json {
    return with_description(Json {{"type", "number"}}, std::move(description));
}

auto boolean_type(std::string description) -> Json {
    return with_description(Json {{"type", "boolean"}}, std::move(description));
}

auto enum_type(const std::vector<std::string>& values, std::string description) -> Json {
    auto definition = Json {{"type", "string"}, {"enum", values}};
    return with_description(std::move(definition), std::move(description));
}

auto const_type(std::string value) -> Json {
    return Json {{"type", "string"}, {"const", std::move(value)}};
}

auto array_type(Json items, const size_t max_items, std::string description, const size_t min_items) -> Json {
    auto definition =
        Json {{"type", "array"}, {"items", std::move(items)}, {"minItems", min_items}, {"maxItems", max_items}};
    return with_description(std::move(definition), std::move(description));
}

auto object_type(const std::vector<Property>& properties, std::string description) -> Json {
    auto definition = Json {{"type", "object"}, {"additionalProperties", false}};
    definition["properties"] = Json::object();
    auto required = Json::array();
    for (const Property& property : properties) {
        definition["properties"][property.name] = property.definition;
        if (property.required) {
            required.push_back(property.name);
        }
    }
    if (!required.empty()) {
        definition["required"] = std::move(required);
    }
    return with_description(std::move(definition), std::move(description));
}

auto one_of(std::vector<Json> alternatives, std::string description) -> Json {
    auto definition = Json::object();
    definition["oneOf"] = std::move(alternatives);
    return with_description(std::move(definition), std::move(description));
}

} // namespace schema

} // namespace vidchopper::mcp
