#pragma once

#include "core/types.hpp"

#include <functional>
#include <mutex>
#include <optional>
#include <string_view>

// Diagnostics go to stderr only, never stdout, and they are bounded: each line is cut at a fixed length and the
// total is capped for the life of the process. Messages carry metadata (method names, counts), never media
// contents or tool arguments.
namespace vidchopper::mcp {

enum class LogLevel : u8 {
    Quiet = 0,
    Error = 1,
    Info = 2,
    Debug = 3,
};

[[nodiscard]] auto parse_log_level(std::string_view text) -> std::optional<LogLevel>;

inline constexpr auto maximum_log_line_bytes = size_t {1024};
inline constexpr auto maximum_log_total_bytes = size_t {1024 * 1024};

class Logger final {
public:
    using Sink = std::function<void(std::string_view line)>;

    Logger(LogLevel level, Sink sink);

    auto log(LogLevel level, std::string_view message) -> void;

private:
    LogLevel level_ {LogLevel::Info};
    Sink sink_;
    std::mutex mutex_;
    size_t total_bytes_ {0};
    bool limit_reported_ {false};
};

// Writes each line to stderr and flushes it.
[[nodiscard]] auto stderr_sink() -> Logger::Sink;

} // namespace vidchopper::mcp
