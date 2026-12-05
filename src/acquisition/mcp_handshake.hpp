#pragma once

#include "acquisition/install_manifest.hpp"
#include "core/types.hpp"
#include "services/process_runner.hpp"

#include <chrono>
#include <string>
#include <vector>

namespace vidchopper {

// Starts the MCP server the way a client would, completes the stdio handshake and lists its tools, then ends the
// session by closing its input. Nothing is exported and nothing is written; the server only answers.

struct HandshakeResult {
    bool ok {false};
    std::string server_name;
    std::string server_version;
    std::string protocol_version;
    std::vector<std::string> tools;
    // What went wrong, in one sentence.
    std::string error;
};

struct HandshakeOptions {
    ProcessExecutor executor {run_process};
    std::chrono::milliseconds timeout {std::chrono::seconds {20}};
    // The version a client reports of itself.
    std::string client_version;
};

// `descriptor` is what the executable said in --describe; the handshake must agree with it.
[[nodiscard]] auto verify_mcp_handshake(
    const Path& executable, const McpDescriptor& descriptor, const HandshakeOptions& options) -> HandshakeResult;

} // namespace vidchopper
