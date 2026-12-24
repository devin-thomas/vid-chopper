#include "mcp/tool_registry.hpp"

#include "mcp/json_schema.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <format>
#include <stdexcept>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto maximum_tool_name_bytes = size_t {64};
constexpr auto maximum_exception_text_bytes = size_t {200};

[[nodiscard]] auto valid_tool_name(const std::string_view name) -> bool {
    if (name.empty() || name.size() > maximum_tool_name_bytes) {
        return false;
    }
    return std::ranges::all_of(name, [](const char character) -> bool {
        const auto code = static_cast<unsigned char>(character);
        return std::isalnum(code) != 0 || character == '_' || character == '-';
    });
}

[[nodiscard]] auto error_json(const ToolFailure& failure) -> Json {
    auto error = Json {
        {"code", failure.code},
        {"message", failure.message},
        {"retryable", failure.retryable},
    };
    if (!failure.hint.empty()) {
        error["hint"] = failure.hint;
    }
    if (!failure.details.is_null()) {
        error["details"] = failure.details;
    }
    return error;
}

[[nodiscard]] auto envelope(const ToolOutcome& outcome) -> Json {
    auto result = Json::object();
    result["ok"] = outcome.ok;
    if (outcome.ok) {
        result["data"] = outcome.data;
    } else {
        result["error"] = error_json(outcome.failure);
    }
    result["warnings"] = outcome.warnings;
    return result;
}

[[nodiscard]] auto error_schema() -> Json {
    return schema::object_type(
        {
            {"code",
                schema::string_type("Stable error code such as INVALID_ARGUMENT or OUTPUT_COLLISION.", 1, 64),
                true},
            {"message", schema::string_type("What went wrong, in one or two sentences.", 1, 4096), true},
            {"retryable", schema::boolean_type("True when calling again after fixing the cause can succeed."), true},
            {"hint", schema::string_type("What to do next.", 0, 1024), false},
            {"details",
                Json {{"type", "object"}, {"description", "Machine-readable specifics for this error code."}},
                false},
        },
        "Present only when ok is false.");
}

} // namespace

auto tool_success(Json data, std::vector<std::string> warnings) -> ToolOutcome {
    return ToolOutcome {.ok = true, .data = std::move(data), .warnings = std::move(warnings)};
}

auto tool_failure(const std::string_view code,
    std::string message,
    const bool retryable,
    std::string hint,
    Json details) -> ToolOutcome {
    return ToolOutcome {
        .ok = false,
        .failure =
            ToolFailure {
                .code = std::string {code},
                .message = std::move(message),
                .retryable = retryable,
                .hint = std::move(hint),
                .details = std::move(details),
            },
    };
}

auto result_envelope_schema(const Json& data_schema) -> Json {
    return schema::object_type({
        {"ok", schema::boolean_type("True when the tool did its job; false when error explains why not."), true},
        {"data", data_schema, false},
        {"error", error_schema(), false},
        {"warnings",
            schema::array_type(schema::string_type("A non-fatal remark.", 0, 1024), 32, "Non-fatal remarks."),
            true},
    });
}

auto call_result_for(const ToolOutcome& outcome) -> Json {
    const Json structured = envelope(outcome);
    auto result = Json::object();
    auto text = Json::object();
    text["type"] = "text";
    text["text"] = to_wire(structured);
    result["content"] = Json::array({std::move(text)});
    for (const ToolImage& image : outcome.images) {
        result["content"].push_back(Json {{"type", "image"}, {"data", image.base64}, {"mimeType", image.mime_type}});
    }
    result["structuredContent"] = structured;
    result["isError"] = !outcome.ok;
    return result;
}

auto ToolRegistry::add(ToolDefinition definition) -> void {
    if (!valid_tool_name(definition.name)) {
        throw std::invalid_argument(std::format("Invalid tool name '{}'.", definition.name));
    }
    if (find(definition.name) != nullptr) {
        throw std::invalid_argument(std::format("Duplicate tool name '{}'.", definition.name));
    }
    if (!definition.handler) {
        throw std::invalid_argument(std::format("Tool '{}' has no handler.", definition.name));
    }
    if (definition.input_schema.value("type", "") != "object"
        || definition.input_schema.value("additionalProperties", true)) {
        throw std::invalid_argument(std::format("Tool '{}' needs a closed object input schema.", definition.name));
    }
    for (const Json* const checked : {&definition.input_schema, &definition.data_schema}) {
        const std::vector<std::string> problems = schema_problems(*checked);
        if (!problems.empty()) {
            throw std::invalid_argument(
                std::format("Tool '{}' has an unusable schema: {}", definition.name, problems.front()));
        }
    }
    definitions_.push_back(std::move(definition));
}

auto ToolRegistry::find(const std::string_view name) const -> const ToolDefinition* {
    const auto match = std::ranges::find_if(
        definitions_, [name](const ToolDefinition& definition) -> bool { return definition.name == name; });
    return match == definitions_.end() ? nullptr : &*match;
}

auto ToolRegistry::list() const -> Json {
    auto tools = Json::array();
    for (const ToolDefinition& definition : definitions_) {
        auto tool = Json::object();
        tool["name"] = definition.name;
        tool["title"] = definition.annotations.title;
        tool["description"] = definition.description;
        tool["inputSchema"] = definition.input_schema;
        tool["outputSchema"] = result_envelope_schema(definition.data_schema);
        tool["annotations"] = Json {
            {"title", definition.annotations.title},
            {"readOnlyHint", definition.annotations.read_only},
            {"destructiveHint", definition.annotations.destructive},
            {"idempotentHint", definition.annotations.idempotent},
            {"openWorldHint", definition.annotations.open_world},
        };
        tools.push_back(std::move(tool));
    }
    return tools;
}

namespace {

// Clients and models often send null for an optional field they do not use. No tool field takes null, so an
// object member that is null means the same as one that is absent, at any depth. A null in a list stays, and fails
// the schema like any other wrong value. A null for a required field is reported as missing.
auto drop_null_members(Json& value) -> void {
    if (value.is_object()) {
        for (auto member = value.begin(); member != value.end();) {
            if (member->is_null()) {
                member = value.erase(member);
            } else {
                drop_null_members(*member);
                ++member;
            }
        }
    } else if (value.is_array()) {
        for (Json& element : value) {
            drop_null_members(element);
        }
    }
}

} // namespace

auto ToolRegistry::call(
    const ToolDefinition& tool, const Json& supplied_arguments, const std::stop_token stop_token) const -> Json {
    Json arguments = supplied_arguments;
    drop_null_members(arguments);
    const SchemaValidation validation = validate_against_schema(tool.input_schema, arguments);
    if (!validation.ok()) {
        auto violations = Json::array();
        for (const SchemaViolation& violation : validation.violations) {
            auto entry = Json::object();
            entry["path"] = violation.pointer;
            entry["message"] = violation.message;
            if (!violation.suggestion.empty()) {
                entry["suggestion"] = violation.suggestion;
            }
            violations.push_back(std::move(entry));
        }
        const SchemaViolation& first = validation.violations.front();
        auto details = Json::object();
        details["violations"] = std::move(violations);
        details["omitted_count"] = validation.omitted_count;
        return call_result_for(tool_failure(error_code::invalid_argument,
            std::format("Invalid arguments for {}: '{}' {}", tool.name, first.pointer, first.message),
            true,
            "Fix the listed arguments and call the tool again.",
            std::move(details)));
    }

    auto outcome = ToolOutcome {};
    try {
        outcome = tool.handler(arguments, stop_token);
    } catch (const std::exception& error) {
        auto text = std::string {error.what()};
        if (text.size() > maximum_exception_text_bytes) {
            text.resize(maximum_exception_text_bytes);
        }
        outcome = tool_failure(error_code::internal_error,
            std::format("The tool failed unexpectedly: {}", text),
            false,
            "Report this problem; retrying the same call is unlikely to help.");
    }

    Json result = call_result_for(outcome);
    if (result["content"][0]["text"].get_ref<const std::string&>().size() > maximum_result_bytes) {
        return call_result_for(tool_failure(error_code::result_too_large,
            "The result is larger than the server's response limit.",
            false,
            "Ask for less data, for example fewer jobs per call."));
    }
    return result;
}

} // namespace vidchopper::mcp
