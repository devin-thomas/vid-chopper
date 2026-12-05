#pragma once

#include "core/types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

// Line-oriented transport for the stdio server: one JSON-RPC message per line, bounded.
namespace vidchopper::mcp {

enum class ReadStatus : u8 {
    Line = 0,
    // The line exceeded the limit. It was read to its end and discarded.
    TooLong = 1,
    EndOfInput = 2,
};

// Reads newline-delimited lines from a chunk source. The source returns the byte count, 0 at end of input,
// or a negative value on a read error (treated as end of input).
class LineReader final {
public:
    using ChunkSource = std::function<std::ptrdiff_t(char* buffer, size_t capacity)>;

    LineReader(ChunkSource source, size_t maximum_line_bytes);

    // Fills `line` without its terminating "\n" or "\r\n". A final line with no newline is still returned.
    [[nodiscard]] auto read_line(std::string& line) -> ReadStatus;

private:
    ChunkSource source_;
    size_t maximum_line_bytes_ {0};
    std::string buffer_;
    size_t position_ {0};
    bool ended_ {false};
};

// Writes whole lines to a byte sink. Thread-safe; each line is written and flushed as one unit.
class LineWriter final {
public:
    using ByteSink = std::function<bool(std::string_view bytes)>;

    explicit LineWriter(ByteSink sink);

    // Returns false once the sink has failed (for example the client closed the pipe). Later calls stay false.
    auto write_line(std::string_view line) -> bool;

private:
    ByteSink sink_;
    std::mutex mutex_;
    bool failed_ {false};
};

// The process's standard input and output, isolated for the protocol.
//
// open_isolated takes private, non-inheritable copies of stdin and stdout, then points the process's stdin at the
// null device and its stdout at stderr. Nothing else in the process, including a child such as ffprobe or ffmpeg
// that inherits stdin, can read protocol bytes, and nothing that prints to stdout can corrupt the protocol.
class ProtocolChannel final {
public:
    [[nodiscard]] static auto open_isolated() -> std::optional<ProtocolChannel>;

    ProtocolChannel(const ProtocolChannel&) = delete;
    auto operator=(const ProtocolChannel&) -> ProtocolChannel& = delete;
    ProtocolChannel(ProtocolChannel&& other) noexcept;
    auto operator=(ProtocolChannel&& other) noexcept -> ProtocolChannel&;
    ~ProtocolChannel();

    [[nodiscard]] auto read_chunk(char* buffer, size_t capacity) -> std::ptrdiff_t;
    [[nodiscard]] auto write_bytes(std::string_view bytes) -> bool;

private:
    ProtocolChannel(std::intptr_t input, std::intptr_t output);
    auto close() noexcept -> void;

    std::intptr_t input_ {-1};
    std::intptr_t output_ {-1};
};

} // namespace vidchopper::mcp
