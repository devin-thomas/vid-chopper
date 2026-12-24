#pragma once

#include "core/types.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// How an agent's program reaches an open VidChopper window: a named pipe on Windows, a Unix socket elsewhere. Only the
// same user of the same computer can open it, and nothing listens on the network.
//
// One connection carries one request line and one reply line. The caller closing it takes the request back, which is
// how a call that waits is cancelled, and how a window notices that an agent has gone.
namespace vidchopper::live {

inline constexpr auto maximum_line_bytes = size_t {16 * 1024 * 1024};
inline constexpr auto maximum_connections = size_t {64};

struct Endpoint {
    std::string address;
    u64 process_id {0};

    [[nodiscard]] auto operator==(const Endpoint&) const -> bool = default;
};

// The endpoints of this user's open windows, by process id. Found by name, so neither side depends on a file that a
// sandboxed or packaged program might see somewhere else.
[[nodiscard]] auto list_endpoints() -> std::vector<Endpoint>;

// The answer to one request. Thread-safe. Only the first send counts.
class Reply final {
public:
    struct State;

    explicit Reply(std::shared_ptr<State> state);

    auto send(std::string line) const -> void;
    [[nodiscard]] auto caller_left() const -> bool;

private:
    std::shared_ptr<State> state_;
};

struct ServerHandlers {
    // Both run on a connection's own thread and must not block. `connection` is never used twice.
    std::function<void(u64 connection, std::string line, Reply reply)> request;
    // The caller closed the connection before it got a reply.
    std::function<void(u64 connection)> caller_left;
};

class LocalServer final {
public:
    LocalServer();
    LocalServer(const LocalServer&) = delete;
    auto operator=(const LocalServer&) -> LocalServer& = delete;
    LocalServer(LocalServer&&) = delete;
    auto operator=(LocalServer&&) -> LocalServer& = delete;
    // Closes every connection and waits for its thread.
    ~LocalServer();

    // Returns what went wrong, or nothing.
    [[nodiscard]] auto start(ServerHandlers handlers) -> std::string;
    auto stop() -> void;
    [[nodiscard]] auto address() const -> const std::string&;

private:
    struct Implementation;
    std::unique_ptr<Implementation> implementation_;
};

enum class CallStatus : u8 {
    Ok = 0,
    // Nothing listens there: the window has closed.
    NotFound = 1,
    // Something listens there that does not belong to this user.
    Untrusted = 2,
    // The window closed the connection without a reply.
    Closed = 3,
    TimedOut = 4,
    Cancelled = 5,
};

struct CallResult {
    CallStatus status {CallStatus::NotFound};
    std::string line;

    [[nodiscard]] auto ok() const noexcept -> bool {
        return status == CallStatus::Ok;
    }
};

[[nodiscard]] auto call(const std::string& address,
    std::string_view line,
    std::chrono::milliseconds timeout,
    std::stop_token stop_token = {}) -> CallResult;

} // namespace vidchopper::live
