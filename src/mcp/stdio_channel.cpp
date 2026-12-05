#include "mcp/stdio_channel.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace vidchopper::mcp {

namespace {

constexpr auto read_chunk_bytes = size_t {64 * 1024};

} // namespace

LineReader::LineReader(ChunkSource source, const size_t maximum_line_bytes)
    : source_ {std::move(source)}
    , maximum_line_bytes_ {maximum_line_bytes} {
}

auto LineReader::read_line(std::string& line) -> ReadStatus {
    line.clear();
    auto overflowed = false;
    auto consumed_any = false;
    for (;;) {
        if (position_ >= buffer_.size()) {
            buffer_.clear();
            position_ = 0;
            if (ended_) {
                break;
            }
            buffer_.resize(read_chunk_bytes);
            const std::ptrdiff_t received = source_(buffer_.data(), buffer_.size());
            if (received <= 0) {
                ended_ = true;
                buffer_.clear();
                break;
            }
            buffer_.resize(static_cast<size_t>(received));
        }

        const char* const begin = buffer_.data() + position_;
        const size_t available = buffer_.size() - position_;
        const void* const newline = std::memchr(begin, '\n', available);
        const size_t take =
            newline == nullptr ? available : static_cast<size_t>(static_cast<const char*>(newline) - begin);
        consumed_any = true;
        if (!overflowed) {
            if (line.size() + take > maximum_line_bytes_) {
                overflowed = true;
                line.clear();
            } else {
                line.append(begin, take);
            }
        }
        position_ += take + (newline == nullptr ? 0 : 1);
        if (newline != nullptr) {
            if (!overflowed && !line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            return overflowed ? ReadStatus::TooLong : ReadStatus::Line;
        }
    }

    // End of input. A final line without a newline is still a line.
    if (consumed_any) {
        if (!overflowed && !line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        return overflowed ? ReadStatus::TooLong : ReadStatus::Line;
    }
    return ReadStatus::EndOfInput;
}

LineWriter::LineWriter(ByteSink sink)
    : sink_ {std::move(sink)} {
}

auto LineWriter::write_line(const std::string_view line) -> bool {
    const std::lock_guard<std::mutex> lock {mutex_};
    if (failed_) {
        return false;
    }
    auto framed = std::string {line};
    framed.push_back('\n');
    failed_ = !sink_(framed);
    return !failed_;
}

ProtocolChannel::ProtocolChannel(const std::intptr_t input, const std::intptr_t output)
    : input_ {input}
    , output_ {output} {
}

ProtocolChannel::ProtocolChannel(ProtocolChannel&& other) noexcept
    : input_ {std::exchange(other.input_, -1)}
    , output_ {std::exchange(other.output_, -1)} {
}

auto ProtocolChannel::operator=(ProtocolChannel&& other) noexcept -> ProtocolChannel& {
    if (this != &other) {
        close();
        input_ = std::exchange(other.input_, -1);
        output_ = std::exchange(other.output_, -1);
    }
    return *this;
}

ProtocolChannel::~ProtocolChannel() {
    close();
}

#ifdef _WIN32

auto ProtocolChannel::open_isolated() -> std::optional<ProtocolChannel> {
    const HANDLE standard_input = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE standard_output = GetStdHandle(STD_OUTPUT_HANDLE);
    const HANDLE standard_error = GetStdHandle(STD_ERROR_HANDLE);
    const bool usable = standard_input != nullptr && standard_input != INVALID_HANDLE_VALUE
        && standard_output != nullptr && standard_output != INVALID_HANDLE_VALUE;
    if (!usable) {
        return std::nullopt;
    }

    const HANDLE self = GetCurrentProcess();
    HANDLE input_copy = nullptr;
    HANDLE output_copy = nullptr;
    if (DuplicateHandle(self, standard_input, self, &input_copy, 0, FALSE, DUPLICATE_SAME_ACCESS) == FALSE) {
        return std::nullopt;
    }
    if (DuplicateHandle(self, standard_output, self, &output_copy, 0, FALSE, DUPLICATE_SAME_ACCESS) == FALSE) {
        CloseHandle(input_copy);
        return std::nullopt;
    }

    // Children inherit stdin through GetStdHandle, so give them the null device and drop the original handles.
    SECURITY_ATTRIBUTES inheritable {};
    inheritable.nLength = sizeof(inheritable);
    inheritable.bInheritHandle = TRUE;
    const HANDLE null_device = CreateFileW(L"NUL",
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        &inheritable,
        OPEN_EXISTING,
        0,
        nullptr);
    if (null_device != INVALID_HANDLE_VALUE) {
        SetStdHandle(STD_INPUT_HANDLE, null_device);
        CloseHandle(standard_input);
    }
    if (standard_error != nullptr && standard_error != INVALID_HANDLE_VALUE) {
        SetStdHandle(STD_OUTPUT_HANDLE, standard_error);
        if (standard_output != standard_error) {
            CloseHandle(standard_output);
        }
    }
    return ProtocolChannel {reinterpret_cast<std::intptr_t>(input_copy), reinterpret_cast<std::intptr_t>(output_copy)};
}

auto ProtocolChannel::read_chunk(char* const buffer, const size_t capacity) -> std::ptrdiff_t {
    DWORD received = 0;
    const auto request = static_cast<DWORD>(capacity);
    if (ReadFile(reinterpret_cast<HANDLE>(input_), buffer, request, &received, nullptr) == FALSE) {
        return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
    }
    return static_cast<std::ptrdiff_t>(received);
}

auto ProtocolChannel::write_bytes(const std::string_view bytes) -> bool {
    auto offset = size_t {0};
    while (offset < bytes.size()) {
        DWORD written = 0;
        const auto request = static_cast<DWORD>(bytes.size() - offset);
        if (WriteFile(reinterpret_cast<HANDLE>(output_), bytes.data() + offset, request, &written, nullptr) == FALSE
            || written == 0) {
            return false;
        }
        offset += written;
    }
    return true;
}

auto ProtocolChannel::close() noexcept -> void {
    for (std::intptr_t* const handle : {&input_, &output_}) {
        if (*handle != -1) {
            CloseHandle(reinterpret_cast<HANDLE>(*handle));
            *handle = -1;
        }
    }
}

#else

auto ProtocolChannel::open_isolated() -> std::optional<ProtocolChannel> {
    // A closed pipe must fail the write, not kill the process.
    std::signal(SIGPIPE, SIG_IGN);

    const int input = ::fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
    if (input < 0) {
        return std::nullopt;
    }
    const int output = ::fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    if (output < 0) {
        ::close(input);
        return std::nullopt;
    }

    const int null_device = ::open("/dev/null", O_RDONLY);
    if (null_device >= 0) {
        ::dup2(null_device, STDIN_FILENO);
        ::close(null_device);
    }
    ::dup2(STDERR_FILENO, STDOUT_FILENO);
    return ProtocolChannel {input, output};
}

auto ProtocolChannel::read_chunk(char* const buffer, const size_t capacity) -> std::ptrdiff_t {
    for (;;) {
        const ssize_t received = ::read(static_cast<int>(input_), buffer, capacity);
        if (received >= 0 || errno != EINTR) {
            return static_cast<std::ptrdiff_t>(received);
        }
    }
}

auto ProtocolChannel::write_bytes(const std::string_view bytes) -> bool {
    auto offset = size_t {0};
    while (offset < bytes.size()) {
        const ssize_t written = ::write(static_cast<int>(output_), bytes.data() + offset, bytes.size() - offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        offset += static_cast<size_t>(written);
    }
    return true;
}

auto ProtocolChannel::close() noexcept -> void {
    for (std::intptr_t* const descriptor : {&input_, &output_}) {
        if (*descriptor != -1) {
            ::close(static_cast<int>(*descriptor));
            *descriptor = -1;
        }
    }
}

#endif

} // namespace vidchopper::mcp
