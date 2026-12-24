#pragma once

#include "core/types.hpp"
#include "mcp/json_rpc.hpp"

#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// The tool registry is the seam between the protocol layer and the tools. The asynchronous run tools are added by
// registering more ToolDefinitions; nothing in the protocol layer knows a tool by name.
namespace vidchopper::mcp {

// Stable machine-readable error codes. A client may branch on these; the message text may change.
namespace error_code {

inline constexpr auto invalid_argument = std::string_view {"INVALID_ARGUMENT"};
inline constexpr auto invalid_settings = std::string_view {"INVALID_SETTINGS"};
inline constexpr auto invalid_chapter_source = std::string_view {"INVALID_CHAPTER_SOURCE"};
inline constexpr auto invalid_batch_pairing = std::string_view {"INVALID_BATCH_PAIRING"};
inline constexpr auto no_embedded_chapters = std::string_view {"NO_EMBEDDED_CHAPTERS"};
inline constexpr auto source_not_found = std::string_view {"SOURCE_NOT_FOUND"};
inline constexpr auto tool_unavailable = std::string_view {"TOOL_UNAVAILABLE"};
inline constexpr auto probe_failed = std::string_view {"PROBE_FAILED"};
inline constexpr auto output_collision = std::string_view {"OUTPUT_COLLISION"};
inline constexpr auto permission_denied = std::string_view {"PERMISSION_DENIED"};
inline constexpr auto plan_not_found = std::string_view {"PLAN_NOT_FOUND"};
inline constexpr auto plan_stale = std::string_view {"PLAN_STALE"};
// The open window shows the video with other chapters than the export would make.
inline constexpr auto window_differs = std::string_view {"WINDOW_DIFFERS"};
inline constexpr auto queue_full = std::string_view {"QUEUE_FULL"};
inline constexpr auto run_not_found = std::string_view {"RUN_NOT_FOUND"};
inline constexpr auto run_limit_reached = std::string_view {"RUN_LIMIT_REACHED"};
inline constexpr auto source_changed = std::string_view {"SOURCE_CHANGED"};
inline constexpr auto encoder_unavailable = std::string_view {"ENCODER_UNAVAILABLE"};
inline constexpr auto shutting_down = std::string_view {"SHUTTING_DOWN"};
inline constexpr auto cancelled = std::string_view {"CANCELLED"};
inline constexpr auto result_too_large = std::string_view {"RESULT_TOO_LARGE"};
inline constexpr auto internal_error = std::string_view {"INTERNAL_ERROR"};
inline constexpr auto output_path_too_long = std::string_view {"OUTPUT_PATH_TOO_LONG"};

} // namespace error_code

inline constexpr auto maximum_result_bytes = size_t {2 * 1024 * 1024};
// SPEC section 4 asks for finite limits on request sizes. This is a memory bound on one JSON-RPC line, not a rule
// about content: it is large enough for a batch of many videos with inline chapters (255 chapters of a few hundred
// bytes each is about 100 KB per video) and small enough that one request cannot exhaust memory.
inline constexpr auto maximum_request_bytes = size_t {16 * 1024 * 1024};

struct ToolAnnotations {
    std::string title;
    bool read_only {true};
    bool destructive {false};
    bool idempotent {true};
    bool open_world {false};
};

struct ToolFailure {
    std::string code;
    std::string message;
    bool retryable {false};
    // One sentence telling the caller what to do next.
    std::string hint;
    // A JSON object with bounded machine-readable detail, or null.
    Json details;
};

// A picture that goes to the agent beside the structured result.
struct ToolImage {
    std::string mime_type;
    std::string base64;
};

struct ToolOutcome {
    bool ok {false};
    Json data;
    ToolFailure failure;
    std::vector<std::string> warnings;
    std::vector<ToolImage> images;
};

[[nodiscard]] auto tool_success(Json data, std::vector<std::string> warnings = {}) -> ToolOutcome;
[[nodiscard]] auto tool_failure(std::string_view code,
    std::string message,
    bool retryable,
    std::string hint = {},
    Json details = Json {}) -> ToolOutcome;

using ToolHandler = std::function<ToolOutcome(const Json& arguments, std::stop_token stop_token)>;

struct ToolDefinition {
    // 1 to 64 characters from [A-Za-z0-9_-].
    std::string name;
    std::string description;
    // The root must be a closed object schema.
    Json input_schema;
    // The schema of the `data` member of a successful result.
    Json data_schema;
    ToolAnnotations annotations;
    ToolHandler handler;
};

// The outputSchema every tool advertises: the common result envelope around the tool's data schema.
[[nodiscard]] auto result_envelope_schema(const Json& data_schema) -> Json;

class ToolRegistry final {
public:
    // Throws std::invalid_argument for a duplicate name, a bad name, or a schema that schema_problems rejects.
    auto add(ToolDefinition definition) -> void;

    [[nodiscard]] auto find(std::string_view name) const -> const ToolDefinition*;
    [[nodiscard]] auto definitions() const noexcept -> const std::vector<ToolDefinition>& {
        return definitions_;
    }
    // The `tools` array of a tools/list result, in registration order.
    [[nodiscard]] auto list() const -> Json;
    // Validates the arguments against the input schema, runs the handler and builds a CallToolResult. Never
    // throws: a handler exception becomes an INTERNAL_ERROR result.
    [[nodiscard]] auto call(
        const ToolDefinition& tool, const Json& arguments, std::stop_token stop_token) const -> Json;

private:
    std::vector<ToolDefinition> definitions_;
};

// A CallToolResult (content text fallback, structuredContent, isError) for an outcome.
[[nodiscard]] auto call_result_for(const ToolOutcome& outcome) -> Json;

} // namespace vidchopper::mcp
