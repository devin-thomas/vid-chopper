#include "mcp/app.hpp"

#include <string>
#include <utility>

namespace vidchopper::mcp {

auto make_server_identity(std::string version) -> ServerIdentity {
    return ServerIdentity {
        .name = std::string {server_name},
        .title = "VidChopper",
        .version = std::move(version),
        .instructions =
            "VidChopper cuts one local video into chapter clips with FFmpeg. Use absolute local file paths, never "
            "URLs. Usual order: get_capabilities (is FFmpeg installed), probe_video (duration and embedded "
            "chapters), then pick chapters: generate_chapters for an even split, read_chapter_file for an existing "
            "ChapterFile, or write them yourself. validate_chapters checks them and plan_export previews the exact "
            "clip paths without writing anything. start_export runs the export in the background and returns a "
            "run_id at once: call get_export_status with wait_seconds 20 (it waits for progress) until terminal is "
            "true, then "
            "get_export_result for the exact clip and manifest paths (verify_outputs checks them again from disk). "
            "When get_capabilities lists an open window with the video, or the person wants to watch, work there: "
            "open_in_window or get_window, then edit_chapters with the revision you read. The person sees each edit at once "
            "and may edit too: keep what they did, in chapters with edited_by_person and after an EDIT_CONFLICT. get_frames shows the pictures at a cut. start_export "
            "with chapter_source {\"kind\":\"window\"} exports in that window. "
            "cancel_export stops a run; list_export_jobs shows this session's runs. No tool overwrites or deletes a "
            "file: if plan_export, start_export or save_chapter_file reports OUTPUT_COLLISION, choose another path. "
            "Leave optional arguments out rather than passing null.",
    };
}

auto describe_server(const ToolRegistry& registry, const std::string_view version) -> Json {
    auto descriptor = Json::object();
    descriptor["name"] = std::string {server_name};
    descriptor["product"] = "VidChopper";
    descriptor["version"] = std::string {version};
    descriptor["transport"] = "stdio";
    auto protocol = Json::object();
    protocol["current"] = std::string {modern_protocol_version};
    auto handshake = Json::array();
    for (const std::string_view revision : handshake_protocol_versions) {
        handshake.push_back(std::string {revision});
    }
    protocol["handshake"] = std::move(handshake);
    descriptor["protocol"] = std::move(protocol);
    descriptor["tool_contract_version"] = 2;
    descriptor["requires"] = Json {{"ffmpeg", "6.1 through 9.x"}, {"gui", false}, {"network", false}};

    auto tools = Json::array();
    for (const ToolDefinition& definition : registry.definitions()) {
        auto tool = Json::object();
        tool["name"] = definition.name;
        tool["title"] = definition.annotations.title;
        tool["description"] = definition.description;
        tool["read_only"] = definition.annotations.read_only;
        tools.push_back(std::move(tool));
    }
    descriptor["tools"] = std::move(tools);
    return descriptor;
}

} // namespace vidchopper::mcp
