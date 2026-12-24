#pragma once

#include "core/models.hpp"
#include "live/live_protocol.hpp"
#include "live/local_channel.hpp"

#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The agent's side of an open window. The MCP server and the command line both use it.
namespace vidchopper::live {

namespace code {

inline constexpr auto no_window = std::string_view {"NO_WINDOW"};
inline constexpr auto several_windows = std::string_view {"SEVERAL_WINDOWS"};
inline constexpr auto window_closed = std::string_view {"WINDOW_CLOSED"};
inline constexpr auto window_silent = std::string_view {"WINDOW_NOT_RESPONDING"};
inline constexpr auto cancelled = std::string_view {"CANCELLED"};

} // namespace code

struct Answer {
    // Set when the window did what was asked.
    std::optional<Json> data;
    Failure failure;

    [[nodiscard]] auto ok() const noexcept -> bool {
        return data.has_value();
    }
};

struct Caller {
    // The same for every request of one agent session, so its edits and its undo belong together.
    std::string id;
    std::string name;
};

struct OpenWindow {
    Endpoint endpoint;
    // As the window describes itself: see LiveSession.
    Json state;

    [[nodiscard]] auto id() const -> std::string;
    [[nodiscard]] auto source() const -> std::optional<Path>;
    [[nodiscard]] auto shows(const Path& video) const -> bool;
    [[nodiscard]] auto chapters() const -> std::vector<ChapterSegment>;
};

// Which window a request is for. Without either, the only one that is open.
struct WindowChoice {
    std::string window;
    std::optional<Path> source;
};

struct FoundWindow {
    std::optional<OpenWindow> window;
    Failure failure;
};

class LiveClient final {
public:
    explicit LiveClient(Caller caller);
    LiveClient(const LiveClient&) = delete;
    auto operator=(const LiveClient&) -> LiveClient& = delete;
    LiveClient(LiveClient&&) = delete;
    auto operator=(LiveClient&&) -> LiveClient& = delete;
    ~LiveClient() = default;

    auto set_name(std::string name) -> void;

    // Every window of this user that answers and lets agents in.
    [[nodiscard]] auto windows(std::stop_token stop_token = {}) -> std::vector<OpenWindow>;
    [[nodiscard]] auto find(const WindowChoice& choice, std::stop_token stop_token = {}) -> FoundWindow;
    [[nodiscard]] auto ask(const Endpoint& window,
        std::string_view method,
        Json params = Json::object(),
        std::stop_token stop_token = {},
        std::chrono::milliseconds timeout = std::chrono::seconds {20}) -> Answer;

    // Keeps a connection to the window open until this client goes away, so the window can show that the agent is here.
    auto attend(const Endpoint& window) -> void;

    // The agent was given the chapters of this window as they were at this revision.
    auto shown_to_agent(const std::string& window, const Json& revision) -> void;
    // What others changed since then, as one sentence. Empty when nothing did, or when the agent was given none yet.
    [[nodiscard]] auto changed_since_shown(const OpenWindow& window, std::stop_token stop_token = {}) -> std::string;

private:
    [[nodiscard]] auto request_line(std::string_view method, const Json& params) -> std::string;

    std::mutex mutex_;
    Caller caller_;
    std::map<std::string, std::jthread> attendances_;
    std::map<std::string, std::string> shown_;
};

[[nodiscard]] auto no_window_failure() -> Failure;

} // namespace vidchopper::live
