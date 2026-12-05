#include "acquisition/mcp_handshake.hpp"

#include "core/path_utils.hpp"
#include "services/safe_filesystem.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <sstream>
#include <string_view>

namespace vidchopper {

namespace {

using Json = nlohmann::json;

// The revisions that open with an initialize request, which is what shipping clients send. The server also
// answers the stateless 2026-07-28 revision, but a verifier that speaks initialize covers every client.
constexpr auto handshake_revisions = std::to_array<std::string_view>({"2025-11-25", "2025-06-18"});

[[nodiscard]] auto find_response(const std::vector<Json>& messages, const int id) -> const Json* {
    for (const Json& message : messages) {
        if (message.is_object() && message.contains("id") && message["id"] == id) {
            return &message;
        }
    }
    return nullptr;
}

} // namespace

auto verify_mcp_handshake(
    const Path& executable, const McpDescriptor& descriptor, const HandshakeOptions& options) -> HandshakeResult {
    auto result = HandshakeResult {};
    auto revision = std::string_view {};
    for (const std::string_view candidate : handshake_revisions) {
        if (std::ranges::find(descriptor.protocol_versions, candidate) != descriptor.protocol_versions.end()) {
            revision = candidate;
            break;
        }
    }
    if (revision.empty()) {
        result.error = "The server does not list a protocol revision that starts with an initialize request.";
        return result;
    }

    const auto initialize = Json {{"jsonrpc", "2.0"},
        {"id", 1},
        {"method", "initialize"},
        {"params",
            {{"protocolVersion", std::string {revision}},
                {"capabilities", Json::object()},
                {"clientInfo", {{"name", "vidchopper-agent-setup"}, {"version", options.client_version}}}}}};
    const auto initialized = Json {{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}};
    const auto list = Json {{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}, {"params", Json::object()}};
    const std::string input = initialize.dump() + "\n" + initialized.dump() + "\n" + list.dump() + "\n";

    // The server reads its session from a file; end of file ends the session after the answers are written.
    auto error = std::error_code {};
    const Path directory = std::filesystem::temp_directory_path(error);
    if (error) {
        result.error = "There is no temporary folder for the handshake input.";
        return result;
    }
    const Path input_path = directory / ("vidchopper-handshake-" + random_hex(8) + ".jsonl");
    const CreateResult created = create_file_exclusive(input_path, input);
    if (created.status != CreateStatus::Created) {
        result.error = "Could not stage the handshake input: " + created.detail;
        return result;
    }
    const ProcessResult process = options.executor(ProcessRequest {.executable = executable,
        .timeout = options.timeout,
        .stdout_limit_bytes = 8 * 1024 * 1024,
        .standard_input_file = input_path});
    static_cast<void>(remove_owned_file(input_path, created.identity));
    if (process.state != ProcessExitState::Success) {
        result.error = "The server did not run to the end of the session: "
            + (process.error_message.empty() ? process_exit_state_name(process.state) : process.error_message);
        return result;
    }

    auto messages = std::vector<Json> {};
    auto stream = std::istringstream {process.standard_output};
    auto line = std::string {};
    while (std::getline(stream, line)) {
        Json message = Json::parse(line, nullptr, false);
        if (message.is_discarded() || !message.is_object() || message.value("jsonrpc", "") != "2.0") {
            result.error = "The server wrote something to standard output that is not a JSON-RPC message.";
            return result;
        }
        messages.push_back(std::move(message));
    }

    const Json* initialized_reply = find_response(messages, 1);
    if (initialized_reply == nullptr || !initialized_reply->contains("result")) {
        result.error = "The server did not answer initialize.";
        return result;
    }
    const Json& init = (*initialized_reply)["result"];
    const Json info =
        init.contains("serverInfo") && init["serverInfo"].is_object() ? init["serverInfo"] : Json::object();
    result.server_name = info.value("name", "");
    result.server_version = info.value("version", "");
    result.protocol_version = init.value("protocolVersion", "");
    if (result.server_name != descriptor.name) {
        result.error = "The server introduced itself as '" + result.server_name + "', not '" + descriptor.name + "'.";
        return result;
    }
    if (result.server_version != descriptor.version) {
        result.error =
            "The server reported version " + result.server_version + " but --describe said " + descriptor.version + ".";
        return result;
    }
    const Json* tools_reply = find_response(messages, 2);
    if (tools_reply == nullptr || !tools_reply->contains("result") || !(*tools_reply)["result"].contains("tools")
        || !(*tools_reply)["result"]["tools"].is_array()) {
        result.error = "The server did not answer tools/list.";
        return result;
    }
    for (const Json& tool : (*tools_reply)["result"]["tools"]) {
        result.tools.push_back(tool.value("name", ""));
    }
    auto expected = descriptor.tool_names;
    auto actual = result.tools;
    std::ranges::sort(expected);
    std::ranges::sort(actual);
    if (actual.empty() || actual != expected) {
        result.error = "The tools the server lists do not match its --describe output.";
        return result;
    }
    result.ok = true;
    return result;
}

} // namespace vidchopper
