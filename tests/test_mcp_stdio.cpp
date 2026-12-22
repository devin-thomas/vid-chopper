// The protocol channel takes private copies of stdin and stdout, so a child process or a stray print can neither
// read protocol bytes nor write into the protocol stream.
#include "mcp/stdio_channel.hpp"
#include "test_support.hpp"

#include <string>
#include <string_view>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace vidchopper::mcp;

#ifdef _WIN32

auto main() -> int {
    // The Windows twin is exercised by the end to end test through the real executable.
    return 0;
}

#else

namespace {

[[nodiscard]] auto read_all(const int descriptor) -> std::string {
    auto text = std::string {};
    auto buffer = std::string(256, '\0');
    for (;;) {
        const ssize_t count = ::read(descriptor, buffer.data(), buffer.size());
        if (count <= 0) {
            break;
        }
        text.append(buffer.data(), static_cast<size_t>(count));
    }
    return text;
}

} // namespace

auto main() -> int {
    // Stand-ins for the client's pipes: what the client writes to the server, and what the server writes back.
    int to_server[2] = {-1, -1};
    int from_server[2] = {-1, -1};
    test_support::expect_true(::pipe(to_server) == 0 && ::pipe(from_server) == 0, "pipes should be created");
    test_support::expect_true(::dup2(to_server[0], STDIN_FILENO) >= 0, "stdin should be redirected");
    test_support::expect_true(::dup2(from_server[1], STDOUT_FILENO) >= 0, "stdout should be redirected");
    test_support::expect_eq(
        ::write(to_server[1], "client bytes\n", 13), static_cast<ssize_t>(13), "the client writes its bytes");
    ::close(to_server[1]);
    ::close(to_server[0]);
    ::close(from_server[1]);

    auto channel = ProtocolChannel::open_isolated();
    test_support::expect_true(channel.has_value(), "the channel should open");

    // Anything else in the process that reads stdin now sees the null device, not the client.
    auto leaked = std::string(16, '\0');
    test_support::expect_eq(
        ::read(STDIN_FILENO, leaked.data(), leaked.size()), static_cast<ssize_t>(0), "fd 0 is at end of input");

    // The channel still reads what the client sent.
    auto buffer = std::string(64, '\0');
    const auto received = channel->read_chunk(buffer.data(), buffer.size());
    test_support::expect_eq(std::string_view {buffer.data(), static_cast<size_t>(received)},
        std::string_view {"client bytes\n"},
        "the channel reads the client's bytes");

    // A stray write to stdout goes to stderr; only the channel writes to the client.
    test_support::expect_eq(
        ::write(STDOUT_FILENO, "stray text\n", 11), static_cast<ssize_t>(11), "stray text can be written");
    test_support::expect_true(channel->write_bytes("protocol line\n"), "the channel writes to the client");
    channel.reset();
    test_support::expect_eq(
        read_all(from_server[0]), std::string {"protocol line\n"}, "the client sees protocol bytes only");

    return 0;
}

#endif
