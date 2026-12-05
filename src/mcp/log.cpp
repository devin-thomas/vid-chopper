#include "mcp/log.hpp"

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>

namespace vidchopper::mcp {

auto parse_log_level(const std::string_view text) -> std::optional<LogLevel> {
    if (text == "quiet") {
        return LogLevel::Quiet;
    }
    if (text == "error") {
        return LogLevel::Error;
    }
    if (text == "info") {
        return LogLevel::Info;
    }
    if (text == "debug") {
        return LogLevel::Debug;
    }
    return std::nullopt;
}

Logger::Logger(const LogLevel level, Sink sink)
    : level_ {level}
    , sink_ {std::move(sink)} {
}

auto Logger::log(const LogLevel level, const std::string_view message) -> void {
    if (level > level_ || level == LogLevel::Quiet) {
        return;
    }

    auto line = std::string {message.substr(0, maximum_log_line_bytes)};
    std::ranges::replace_if(
        line, [](const char character) -> bool { return character == '\n' || character == '\r'; }, ' ');

    const std::lock_guard<std::mutex> lock {mutex_};
    if (total_bytes_ + line.size() + 1 > maximum_log_total_bytes) {
        if (!limit_reported_) {
            limit_reported_ = true;
            sink_("vidchopper-mcp: log limit reached; further diagnostics are suppressed.");
        }
        return;
    }
    total_bytes_ += line.size() + 1;
    sink_(line);
}

auto stderr_sink() -> Logger::Sink {
    return [](const std::string_view line) -> void {
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
    };
}

} // namespace vidchopper::mcp
