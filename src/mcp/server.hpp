#pragma once

#include "core/types.hpp"
#include "mcp/log.hpp"
#include "mcp/protocol.hpp"
#include "mcp/stdio_channel.hpp"
#include "mcp/tool_registry.hpp"

#include <chrono>

namespace vidchopper::mcp {

struct ServerLimits {
    // A longer line is discarded and answered with an Invalid Request error.
    size_t maximum_line_bytes {1024 * 1024};
    // Tool calls that run at the same time. The read loop never runs a tool itself, so a slow call cannot stop
    // the server from reading a cancellation or answering another request.
    size_t worker_count {4};
    // Calls running or waiting for a worker. A call beyond this is answered with QUEUE_FULL.
    size_t maximum_pending_calls {16};
    // How long end of input waits for calls still running before it cancels them.
    std::chrono::milliseconds drain_timeout {std::chrono::seconds {30}};
};

// The stdio server loop. Reads one message per line, answers on the writer and returns when input ends.
class Server final {
public:
    Server(const ToolRegistry& registry, ServerIdentity identity, ServerLimits limits, Logger& logger);

    // Runs until the reader reports end of input and every accepted call has finished or been cancelled.
    // Returns 0 on an orderly end, 1 when the writer failed.
    [[nodiscard]] auto serve(LineReader& reader, LineWriter& writer) -> int;

private:
    const ToolRegistry* registry_ {nullptr};
    ServerIdentity identity_;
    ServerLimits limits_;
    Logger* logger_ {nullptr};
};

} // namespace vidchopper::mcp
