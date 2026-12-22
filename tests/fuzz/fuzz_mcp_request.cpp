// The MCP server's input: lines of JSON-RPC from a client, through the line reader, the protocol, schema validation and
// every tool that creates nothing. A stand-in answers for ffprobe, so no process starts.

#include "core/path_utils.hpp"
#include "fuzz_support.hpp"
#include "mcp/app.hpp"
#include "mcp/inspection_tools.hpp"
#include "mcp/json_schema.hpp"
#include "mcp/protocol.hpp"
#include "mcp/run_tools.hpp"
#include "mcp/stdio_channel.hpp"
#include "mcp/tool_context.hpp"
#include "mcp/tool_registry.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>

using namespace vidchopper;
using namespace vidchopper::mcp;

namespace {

constexpr auto media_directory = std::string_view {"/tmp/vidchopper-fuzz"};

[[nodiscard]] auto fake_tool(const ProcessRequest& request) -> ProcessResult {
    const bool version = !request.arguments.empty() && request.arguments.front() == "-version";
    const std::string name = path_to_utf8(request.executable.filename());
    return ProcessResult {
        .state = ProcessExitState::Success,
        .standard_output = version
            ? name + " version 8.1.2 Copyright\n"
            : R"({"format":{"duration":"3600.5"},"streams":[{"index":0,"codec_type":"video","codec_name":"h264",)"
              R"("avg_frame_rate":"30000/1001","width":1920,"height":1080}],"chapters":[{"start_time":"0.0",)"
              R"("end_time":"10.0","tags":{"title":"One"}},{"start_time":"10.0","end_time":"3600.5"}]})",
    };
}

struct World {
    ToolRegistry registry;
    std::shared_ptr<ToolContext> context {std::make_shared<ToolContext>()};

    World() {
        const Path folder = path_from_utf8(media_directory);
        std::filesystem::create_directories(folder);
        std::ofstream {folder / "event.mp4"} << "media";
        std::ofstream {folder / "event.json"}
            << R"({"version":1,"chapters":[{"name":"One","start":0,"end":"00:01:00"}]})";
        std::ofstream {folder / "event.yaml"} << "chapters:\n  - {name: One, start: 0, end: '00:01:00'}\n";
        context->executable_path = folder / "VidChopperMCP";
        context->config_options.explicit_path = folder / "settings.ini";
        context->process_executor = fake_tool;
        context->product_version = "1.0.0";
        context->limits =
            ReportedLimits {.maximum_message_bytes = 64 * 1024, .concurrent_tool_calls = 1, .pending_tool_calls = 1};
        auto all = ToolRegistry {};
        register_all_tools(all, context);
        for (const ToolDefinition& tool : all.definitions()) {
            if (tool.annotations.read_only) {
                registry.add(tool);
            }
        }
        context->registry = &registry;
    }
};

auto check_response(const Json& response) -> void {
    const Json read = Json::parse(to_wire(response), nullptr, false);
    fuzz_support::require(!read.is_discarded() && read.is_object(), "a response is one JSON object");
    fuzz_support::require(read["jsonrpc"] == "2.0" && read.contains("id"), "a response follows JSON-RPC");
    fuzz_support::require(read.contains("result") != read.contains("error"), "a response has a result or an error");
}

} // namespace

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* const data, const size_t size) -> int {
    static const auto world = World {};
    auto offset = size_t {0};
    auto reader = LineReader {[&](char* const buffer, const size_t capacity) -> std::ptrdiff_t {
                                  const size_t count = (std::min)({capacity, size - offset, size_t {4093}});
                                  std::memcpy(buffer, data + offset, count);
                                  offset += count;
                                  return static_cast<std::ptrdiff_t>(count);
                              },
        size_t {64 * 1024}};
    auto handler = ProtocolHandler {world.registry, make_server_identity("1.0.0")};
    auto line = std::string {};
    for (auto lines = 0; lines < 16; ++lines) {
        const ReadStatus status = reader.read_line(line);
        if (status == ReadStatus::EndOfInput) {
            break;
        }
        if (status == ReadStatus::TooLong) {
            continue;
        }
        const ProtocolStep step = handler.handle(line);
        if (step.response.has_value()) {
            check_response(*step.response);
        }
        if (!step.call.has_value()) {
            continue;
        }
        const ToolDefinition& tool = *step.call->tool;
        const Json result = world.registry.call(tool, step.call->arguments, {});
        const SchemaValidation promised =
            validate_against_schema(result_envelope_schema(tool.data_schema), result["structuredContent"]);
        if (!promised.ok()) {
            fuzz_support::require(false,
                std::format("{} answers in its own output schema: {} {}",
                    tool.name,
                    promised.violations.front().pointer,
                    promised.violations.front().message));
        }
        fuzz_support::require(
            result["structuredContent"].value("error", Json::object()).value("code", "") != error_code::internal_error,
            "bad input is never reported as an internal error");
        check_response(handler.tool_response(*step.call, result));
    }
    return 0;
}
