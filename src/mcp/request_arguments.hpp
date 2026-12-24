#pragma once

#include "mcp/json_schema.hpp"
#include "mcp/tool_context.hpp"
#include "request/export_request.hpp"
#include "request/request_resolver.hpp"

#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// The export request that plan_export and start_export both accept, and the planning step they share. Running an
// export directly follows exactly the same parsing, resolution and collision rules as planning it first.
namespace vidchopper::mcp {

inline constexpr auto maximum_command_arguments = size_t {160};

// The properties of an ExportRequest: jobs or batch, the aggregate manifest paths and stop_on_first_error.
[[nodiscard]] auto export_request_properties() -> std::vector<schema::Property>;

// An ExportRequest resolved to exact jobs: sources probed, chapters validated, settings applied, outputs planned
// under the create-only policy and checked for collisions. Nothing was created or reserved.
struct PlannedRequest {
    ExportRequest request;
    RequestResolution resolution;
    std::optional<Path> aggregate_json_path;
    std::optional<Path> aggregate_csv_path;
    BaseSettings base;
    std::vector<std::string> warnings;
    // The chapters of the only job were read from an open window.
    bool from_window {false};
};

struct PlanningOutcome {
    std::optional<PlannedRequest> planned;
    // Set when planning did not succeed: the failure to return from the tool.
    std::optional<ToolOutcome> failure;
};

// `arguments` must already satisfy the input schema. Exactly one of jobs and batch is required.
[[nodiscard]] auto plan_request(
    const ToolContext& context, const Json& arguments, std::stop_token stop_token) -> PlanningOutcome;

} // namespace vidchopper::mcp
