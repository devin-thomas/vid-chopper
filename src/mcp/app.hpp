#pragma once

#include "mcp/json_rpc.hpp"
#include "mcp/protocol.hpp"
#include "mcp/tool_registry.hpp"

#include <string>
#include <string_view>

namespace vidchopper::mcp {

inline constexpr auto server_name = std::string_view {"vidchopper-mcp"};

// The identity and usage guidance the server sends at initialize and server/discover.
[[nodiscard]] auto make_server_identity(std::string version) -> ServerIdentity;

// The structured descriptor printed by --describe: version, transport, protocol revisions and every tool.
[[nodiscard]] auto describe_server(const ToolRegistry& registry, std::string_view version) -> Json;

} // namespace vidchopper::mcp
