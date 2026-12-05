#pragma once

#include "mcp/tool_context.hpp"
#include "mcp/tool_registry.hpp"

#include <memory>

// The discovery, inspection and planning tools. None of them creates or changes a user file, except
// save_chapter_file, which creates one new ChapterFile and never replaces anything.
namespace vidchopper::mcp {

[[nodiscard]] auto make_get_capabilities_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_probe_video_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_read_chapter_file_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_generate_chapters_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_validate_chapters_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_save_chapter_file_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_plan_export_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;

// Registers the seven tools in the order a client should meet them. Sets context->registry and creates the
// plan store when the context has none.
auto register_inspection_tools(ToolRegistry& registry, const std::shared_ptr<ToolContext>& context) -> void;

} // namespace vidchopper::mcp
