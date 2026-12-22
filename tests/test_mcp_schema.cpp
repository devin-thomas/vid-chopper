#include "mcp/json_schema.hpp"
#include "mcp_test_support.hpp"

#include <chrono>
#include <format>
#include <string>
#include <string_view>
#include <vector>

using namespace vidchopper;
using namespace vidchopper::mcp;

namespace {

[[nodiscard]] auto violates(const Json& schema, const Json& instance, const std::string_view pointer) -> bool {
    const SchemaValidation validation = validate_against_schema(schema, instance);
    for (const SchemaViolation& violation : validation.violations) {
        if (violation.pointer == pointer) {
            return true;
        }
    }
    return false;
}

auto test_scalar_keywords() -> void {
    const Json text = schema::string_type("text", 2, 4);
    test_support::expect_true(validate_against_schema(text, Json("abc")).ok(), "a string inside the bounds is valid");
    test_support::expect_true(!validate_against_schema(text, Json("a")).ok(), "a string below minLength is invalid");
    test_support::expect_true(
        !validate_against_schema(text, Json("abcde")).ok(), "a string above maxLength is invalid");
    test_support::expect_true(
        validate_against_schema(text, Json("\xC3\xA9\xC3\xA9")).ok(), "length counts characters, not bytes");
    test_support::expect_true(!validate_against_schema(text, Json(5)).ok(), "a number is not a string");

    const Json integer = schema::integer_type("n", 0, 51);
    test_support::expect_true(validate_against_schema(integer, Json(20)).ok(), "an integer in range is valid");
    test_support::expect_true(
        validate_against_schema(integer, Json(20.0)).ok(), "an integral float counts as an integer");
    test_support::expect_true(!validate_against_schema(integer, Json(20.5)).ok(), "a fraction is not an integer");
    test_support::expect_true(!validate_against_schema(integer, Json(52)).ok(), "above the maximum is invalid");
    test_support::expect_true(!validate_against_schema(integer, Json(-1)).ok(), "below the minimum is invalid");
    test_support::expect_true(!validate_against_schema(integer, Json("20")).ok(), "a numeric string is not an integer");

    const Json flag = schema::boolean_type("b");
    test_support::expect_true(validate_against_schema(flag, Json(true)).ok(), "a boolean is valid");
    test_support::expect_true(!validate_against_schema(flag, Json(1)).ok(), "1 is not a boolean");

    const Json choice = schema::enum_type({"auto", "x264"}, "encoder");
    test_support::expect_true(validate_against_schema(choice, Json("auto")).ok(), "a listed value is valid");
    const SchemaValidation unlisted = validate_against_schema(choice, Json("h265"));
    test_support::expect_true(!unlisted.ok(), "an unlisted value is invalid");
    test_support::expect_true(
        unlisted.violations.front().message.find("auto") != std::string::npos, "the message lists the choices");

    auto pattern = schema::string_type("p", 1, 32);
    pattern["pattern"] = "^[a-z0-9]+$";
    test_support::expect_true(validate_against_schema(pattern, Json("slow5")).ok(), "a matching pattern is valid");
    test_support::expect_true(
        !validate_against_schema(pattern, Json("slow 5")).ok(), "a non-matching pattern is invalid");

    const Json union_type = Json::parse(R"({"type":["string","integer"],"minimum":0,"maxLength":4})");
    test_support::expect_true(validate_against_schema(union_type, Json("0:10")).ok(), "a string matches the union");
    test_support::expect_true(validate_against_schema(union_type, Json(1500)).ok(), "an integer matches the union");
    test_support::expect_true(!validate_against_schema(union_type, Json(-5)).ok(), "minimum applies to numbers");
    test_support::expect_true(
        !validate_against_schema(union_type, Json("too long")).ok(), "maxLength applies to strings");
    test_support::expect_true(!validate_against_schema(union_type, Json(true)).ok(), "a boolean matches neither");
}

auto test_objects_and_arrays() -> void {
    const Json shape = schema::object_type({
        {"name", schema::string_type("n", 1, 10), true},
        {"count", schema::integer_type("c", 1, 5), false},
    });
    test_support::expect_true(
        validate_against_schema(shape, Json::parse(R"({"name":"a"})")).ok(), "a required property alone is valid");
    test_support::expect_true(
        violates(shape, Json::parse(R"({})"), "/name"), "a missing required property is reported at its path");
    test_support::expect_true(
        violates(shape, Json::parse(R"({"name":"a","extra":1})"), "/extra"), "an unknown property is rejected");
    test_support::expect_true(violates(shape, Json::parse(R"({"name":"a","count":9})"), "/count"),
        "a bad property value is reported at its path");
    test_support::expect_true(!validate_against_schema(shape, Json::array()).ok(), "an array is not an object");

    const Json list = schema::array_type(schema::integer_type("i", 0, 9), 3, "list", 1);
    test_support::expect_true(
        validate_against_schema(list, Json::parse("[1,2]")).ok(), "an array inside the bounds is valid");
    test_support::expect_true(!validate_against_schema(list, Json::parse("[]")).ok(), "below minItems is invalid");
    test_support::expect_true(
        !validate_against_schema(list, Json::parse("[1,2,3,4]")).ok(), "above maxItems is invalid");
    test_support::expect_true(violates(list, Json::parse("[1,99]"), "/1"), "an item violation names the item");

    const Json escaped = schema::object_type({{"a/b", schema::integer_type("x", 0, 1), false}});
    test_support::expect_true(violates(escaped, Json::parse(R"({"a/b":5})"), "/a~1b"), "pointers escape slashes");
}

[[nodiscard]] auto suggestion_for(
    const Json& schema, const Json& instance, const std::string_view pointer) -> std::string {
    for (const SchemaViolation& violation : validate_against_schema(schema, instance).violations) {
        if (violation.pointer == pointer) {
            return violation.suggestion;
        }
    }
    return "<no violation>";
}

auto test_unknown_property_suggestions() -> void {
    const Json shape = schema::object_type({
        {"source", schema::string_type("s", 1, 10), true},
        {"chapter_files", schema::string_type("c", 1, 10), false},
        {"count", schema::integer_type("n", 1, 5), false},
    });
    test_support::expect_eq(suggestion_for(shape, Json::parse(R"({"path":"a"})"), "/path"),
        std::string {"source"},
        "the one missing required property is what a rejected name most likely stands for");
    const SchemaValidation renamed = validate_against_schema(shape, Json::parse(R"({"path":"a"})"));
    test_support::expect_true(
        renamed.violations.size() == 2, "the unknown name and the missing source are both listed");
    test_support::expect_true(renamed.violations.back().message.find("Did you mean `source`?") != std::string::npos
            || renamed.violations.front().message.find("Did you mean `source`?") != std::string::npos,
        "the message names the suggestion");

    test_support::expect_eq(
        suggestion_for(shape, Json::parse(R"({"source":"a","chapters_file":"b"})"), "/chapters_file"),
        std::string {"chapter_files"},
        "a near spelling wins over the missing-property rule");
    test_support::expect_eq(suggestion_for(shape, Json::parse(R"({"source":"a","cuont":2})"), "/cuont"),
        std::string {"count"},
        "a transposed spelling is matched");

    const SchemaValidation unrelated = validate_against_schema(shape, Json::parse(R"({"source":"a","extra":1})"));
    test_support::expect_eq(unrelated.violations.size(), size_t {1}, "an unrelated name is one violation");
    test_support::expect_true(unrelated.violations.front().suggestion.empty(), "an unrelated name has no suggestion");
    test_support::expect_true(
        unrelated.violations.front().message.find("Allowed properties: chapter_files, count, source.")
            != std::string::npos,
        "an unrelated name lists the allowed properties");

    test_support::expect_eq(suggestion_for(shape, Json::parse(R"({"path":"a","file":"b"})"), "/path"),
        std::string {},
        "two rejected names with one missing property are not guessed");
    test_support::expect_eq(suggestion_for(shape, Json::parse(R"({"source":"a","sourc":"b"})"), "/sourc"),
        std::string {},
        "a property that was already supplied is not suggested again");
}

auto test_one_of() -> void {
    const Json shapes = schema::one_of({
        schema::object_type(
            {{"kind", schema::const_type("file"), true}, {"path", schema::string_type("p", 1, 20), true}}),
        schema::object_type({{"kind", schema::const_type("embedded"), true}}),
    });
    test_support::expect_true(
        validate_against_schema(shapes, Json::parse(R"({"kind":"embedded"})")).ok(), "the embedded shape matches");
    test_support::expect_true(
        validate_against_schema(shapes, Json::parse(R"({"kind":"file","path":"/a"})")).ok(), "the file shape matches");
    test_support::expect_true(
        violates(shapes, Json::parse(R"({"kind":"file"})"), "/path"), "the matching branch explains what is missing");
    test_support::expect_true(
        violates(shapes, Json::parse(R"({"kind":"url"})"), "/kind"), "an unknown kind lists the choices");
    test_support::expect_true(violates(shapes, Json::parse(R"({"kind":"embedded","path":"/a"})"), "/path"),
        "an extra property is not smuggled through");
    test_support::expect_true(
        violates(shapes, Json::parse(R"({"path":"/a"})"), ""), "a shape without a kind matches nothing");
}

auto test_violation_bound() -> void {
    const Json list = schema::array_type(schema::integer_type("i", 0, 1), 100, "list");
    auto items = Json::array();
    for (auto index = 0; index < 50; ++index) {
        items.push_back(99);
    }
    const SchemaValidation validation = validate_against_schema(list, items, 5);
    test_support::expect_eq(validation.violations.size(), size_t {5}, "violations are bounded");
    test_support::expect_eq(validation.omitted_count, size_t {45}, "the rest are counted");
}

auto test_schema_problems() -> void {
    test_support::expect_true(
        schema_problems(Json::parse(R"({"type":"object","properties":{"a":{"type":"string"}},"required":["a"]})"))
            .empty(),
        "a supported schema has no problems");
    test_support::expect_true(!schema_problems(Json::parse(R"({"type":"string","format":"uri"})")).empty(),
        "an unsupported keyword is reported");
    test_support::expect_true(
        !schema_problems(Json::parse(R"({"properties":{}})")).empty(), "a schema without a type is reported");
    test_support::expect_true(
        !schema_problems(Json::parse(R"({"type":"object","required":["x"],"properties":{}})")).empty(),
        "a required property that is not declared is reported");
    test_support::expect_true(
        !schema_problems(Json::parse(R"({"type":"object","properties":{"a":{"type":"strng","oneOf":[5]}}})")).empty(),
        "problems inside nested schemas are reported");
}

auto test_tool_schemas() -> void {
    const auto root = mcp_test::TempDir {"schema"};
    const mcp_test::FakeFfprobe ffprobe;
    const std::unique_ptr<mcp_test::ToolHarness> harness = mcp_test::make_harness(ffprobe, root.path());
    test_support::expect_eq(harness->registry.definitions().size(), size_t {7}, "seven tools are registered");

    for (const ToolDefinition& tool : harness->registry.definitions()) {
        test_support::expect_true(
            schema_problems(tool.input_schema).empty(), tool.name + " input schema should be supported");
        test_support::expect_true(schema_problems(result_envelope_schema(tool.data_schema)).empty(),
            tool.name + " output schema should be supported");
        test_support::expect_eq(tool.input_schema["type"], Json("object"), tool.name + " input root is an object");
        test_support::expect_eq(tool.input_schema["additionalProperties"], Json(false), tool.name + " input is closed");
        test_support::expect_true(
            !tool.description.empty() && tool.description.size() < 900, tool.name + " has a short description");
        test_support::expect_true(
            tool.description.find("Example arguments") != std::string::npos, tool.name + " shows example arguments");
        const Json example = Json::parse(tool.description.substr(tool.description.find("Example arguments: ") + 19));
        test_support::expect_true(validate_against_schema(tool.input_schema, example).ok(),
            tool.name + " description example should satisfy its own schema");
        // Every property a model fills in carries a description.
        for (const auto& [name, property] : tool.input_schema["properties"].items()) {
            test_support::expect_true(
                property.contains("description"), tool.name + "." + name + " should be described");
        }
    }

    const Json listed = harness->registry.list();
    test_support::expect_eq(listed.size(), size_t {7}, "tools/list shape has seven tools");
    for (const Json& tool : listed) {
        for (const char* const key : {"name", "title", "description", "inputSchema", "outputSchema", "annotations"}) {
            test_support::expect_true(tool.contains(key), std::string {"a listed tool carries "} + key);
        }
        test_support::expect_true(tool["annotations"].contains("readOnlyHint"), "annotations carry the read-only hint");
    }
}

// A request may hold as many unknown properties as fit in one message. Checking them must not take time that grows with
// the square of their number: the call runs on a worker and cannot be cancelled while it is being checked.
auto test_many_unknown_properties() -> void {
    const Json closed = schema::object_type({{"source", schema::string_type("s"), true}});
    auto instance = Json::object();
    constexpr auto count = size_t {200000};
    for (auto index = size_t {0}; index < count; ++index) {
        instance[std::format("s{}", index)] = 1;
    }
    const auto started = std::chrono::steady_clock::now();
    const SchemaValidation result = validate_against_schema(closed, instance);
    const auto elapsed = std::chrono::steady_clock::now() - started;
    test_support::expect_eq(result.violations.size() + result.omitted_count, count + 1, "every violation is counted");
    test_support::expect_true(
        elapsed < std::chrono::seconds {20}, "many unknown properties are checked in linear time");
}

} // namespace

auto main() -> int {
    test_many_unknown_properties();
    test_scalar_keywords();
    test_objects_and_arrays();
    test_unknown_property_suggestions();
    test_one_of();
    test_violation_bound();
    test_schema_problems();
    test_tool_schemas();
    return 0;
}
