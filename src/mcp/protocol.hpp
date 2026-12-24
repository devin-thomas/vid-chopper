#pragma once

#include "core/types.hpp"
#include "mcp/json_rpc.hpp"
#include "mcp/tool_registry.hpp"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// MCP protocol layer for the stdio server.
//
// Specification revisions implemented (https://modelcontextprotocol.io/specification, checked 2026-12-04):
//   2026-07-28  the current revision. Stateless: every request carries _meta["io.modelcontextprotocol/protocolVersion"]
//               and clientCapabilities, server/discover replaces initialize, results carry resultType, ping is gone.
//   2025-11-25 and 2025-06-18  the handshake revisions that shipping clients still negotiate: initialize,
//               notifications/initialized, ping. 2025-06-18 is the first revision with structuredContent.
// The server is dual-era, as the 2026-07-28 versioning page allows: a request carrying modern _meta is served
// statelessly, and an initialize request selects handshake semantics for the process. Protocol revisions older
// than 2025-06-18 are answered with the newest handshake revision, so a client that cannot speak it disconnects.
namespace vidchopper::mcp {

inline constexpr auto modern_protocol_version = std::string_view {"2026-07-28"};
inline constexpr auto handshake_protocol_versions = std::to_array<std::string_view>({"2025-11-25", "2025-06-18"});
inline constexpr auto protocol_version_meta_key = std::string_view {"io.modelcontextprotocol/protocolVersion"};
inline constexpr auto client_capabilities_meta_key = std::string_view {"io.modelcontextprotocol/clientCapabilities"};
inline constexpr auto client_info_meta_key = std::string_view {"io.modelcontextprotocol/clientInfo"};
inline constexpr auto server_info_meta_key = std::string_view {"io.modelcontextprotocol/serverInfo"};
// How long a client may cache the tool list and the discover result, in milliseconds.
inline constexpr auto cache_lifetime_ms = i64 {300000};

struct ServerIdentity {
    std::string name {"vidchopper-mcp"};
    std::string title {"VidChopper"};
    std::string version;
    std::string instructions;
};

enum class ProtocolEra : u8 {
    Handshake = 0,
    Modern = 1,
};

struct PendingToolCall {
    Json id;
    const ToolDefinition* tool {nullptr};
    Json arguments = Json::object();
    ProtocolEra era {ProtocolEra::Handshake};
};

struct ProtocolStep {
    // A message to write now.
    std::optional<Json> response;
    // A tools/call to run on a worker.
    std::optional<PendingToolCall> call;
    // The request-id key of an in-flight request the client asked to cancel.
    std::optional<std::string> cancel_key;
};

// Not thread-safe: feed it from the reader thread only. tool_response may be called from any thread.
class ProtocolHandler final {
public:
    ProtocolHandler(const ToolRegistry& registry, ServerIdentity identity);

    // Called with the client's name and version whenever a client says who it is.
    auto on_client(std::function<void(const std::string&)> callback) -> void {
        client_callback_ = std::move(callback);
    }

    [[nodiscard]] auto handle(std::string_view line) -> ProtocolStep;
    [[nodiscard]] auto tool_response(const PendingToolCall& call, Json call_result) const -> Json;

    [[nodiscard]] auto handshake_complete() const noexcept -> bool {
        return handshake_complete_;
    }
    [[nodiscard]] auto negotiated_version() const noexcept -> const std::string& {
        return negotiated_version_;
    }
    [[nodiscard]] auto client_description() const -> const std::string& {
        return client_description_;
    }

private:
    [[nodiscard]] auto handle_request(const IncomingMessage& message) -> ProtocolStep;
    [[nodiscard]] auto handle_notification(const IncomingMessage& message) -> ProtocolStep;
    [[nodiscard]] auto handle_initialize(const IncomingMessage& message) -> Json;
    [[nodiscard]] auto handle_discover(const IncomingMessage& message) const -> Json;
    [[nodiscard]] auto handle_tools_list(const IncomingMessage& message, ProtocolEra era) const -> Json;
    [[nodiscard]] auto handle_tools_call(const IncomingMessage& message, ProtocolEra era) const -> ProtocolStep;
    [[nodiscard]] auto server_info() const -> Json;
    auto note_client(const Json& client_info) const -> void;

    const ToolRegistry* registry_ {nullptr};
    ServerIdentity identity_;
    bool handshake_complete_ {false};
    std::string negotiated_version_;
    std::string client_description_;
    std::function<void(const std::string&)> client_callback_;
};

} // namespace vidchopper::mcp
