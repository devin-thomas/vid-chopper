#include "mcp/inspection_tools.hpp"

#include "mcp/plan_store.hpp"

#include <utility>

namespace vidchopper::mcp {

auto register_inspection_tools(ToolRegistry& registry, const std::shared_ptr<ToolContext>& context) -> void {
    context->registry = &registry;
    if (!context->plans) {
        context->plans = std::make_shared<PlanStore>();
    }
    registry.add(make_get_capabilities_tool(context));
    registry.add(make_probe_video_tool(context));
    registry.add(make_read_chapter_file_tool(context));
    registry.add(make_generate_chapters_tool(context));
    registry.add(make_validate_chapters_tool(context));
    registry.add(make_save_chapter_file_tool(context));
    registry.add(make_plan_export_tool(context));
}

} // namespace vidchopper::mcp
