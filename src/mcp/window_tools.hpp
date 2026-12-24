#pragma once

#include "live/live_client.hpp"
#include "mcp/tool_context.hpp"
#include "mcp/tool_registry.hpp"

#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// The tools that work in an open VidChopper window, where the person sees every change as it is made.
namespace vidchopper::mcp {

[[nodiscard]] auto make_get_window_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_open_in_window_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_edit_chapters_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_undo_edit_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_show_chapter_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
[[nodiscard]] auto make_set_window_output_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;
// Pictures from a video, also without a window.
[[nodiscard]] auto make_get_frames_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition;

// Creates the client and the run follower when the context has none, and registers the seven tools.
auto register_window_tools(ToolRegistry& registry, const std::shared_ptr<ToolContext>& context) -> void;

// How an agent client is called in the window: "claude-code 2.1" is "Claude Code".
[[nodiscard]] auto agent_display_name(const std::string& client) -> std::string;

[[nodiscard]] auto window_failure(const live::Failure& failure) -> ToolOutcome;
[[nodiscard]] auto open_windows_schema() -> Json;
[[nodiscard]] auto open_windows_json(const ToolContext& context, std::stop_token stop_token) -> Json;

// Replaces {"kind":"window"} by the chapters of the window that has `source` open, as an inline chapter source.
[[nodiscard]] auto resolve_window_chapters(const ToolContext& context,
    const Json& source,
    Json& chapter_source,
    std::vector<std::string>& warnings,
    std::stop_token stop_token) -> std::optional<ToolOutcome>;

// Tells every window that shows exactly these chapters of this video that they are saved now.
auto note_chapters_saved(
    const ToolContext& context, const std::vector<ChapterSegment>& chapters, std::stop_token stop_token) -> void;

} // namespace vidchopper::mcp
