#pragma once

#include "mcp/tool_context.hpp"
#include "mcp/tool_registry.hpp"

#include <memory>

// The asynchronous export tools: start an export, follow it, cancel it, read its result and check its outputs.
// Starting is the only one that creates files, and only new ones: nothing here overwrites, replaces or deletes.
namespace vidchopper::mcp {

[[nodiscard]] auto make_start_export_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_list_export_jobs_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_get_export_status_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_cancel_export_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_get_export_result_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_verify_outputs_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;

// Registers the six tools after the inspection tools. Creates the run registry (default limits) when the context
// has none, and the plan store and registry link that register_inspection_tools sets up.
auto register_run_tools(ToolRegistry& registry, const std::shared_ptr<ToolContext>& context) -> void;

// All thirteen tools, in the order a client should meet them.
auto register_all_tools(ToolRegistry& registry, const std::shared_ptr<ToolContext>& context) -> void;

} // namespace vidchopper::mcp
