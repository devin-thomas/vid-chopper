#pragma once

#include "live/live_client.hpp"
#include "services/process_runner.hpp"

#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// What an agent does with a window that takes more than one request. The MCP server and the command line offer the
// same.
namespace vidchopper::live {

namespace code {

inline constexpr auto app_not_found = std::string_view {"APP_NOT_FOUND"};
inline constexpr auto frames_off = std::string_view {"FRAMES_OFF"};
inline constexpr auto frames_unavailable = std::string_view {"FRAMES_UNAVAILABLE"};

} // namespace code

// The state of a window in the form agents get it.
[[nodiscard]] auto describe_window(const Json& state) -> Json;

struct OpenRequest {
    Path source;
    // Empty: the window that shows the video, else a free one, else the only one, else a new one.
    std::string window;
    // Finds the desktop app, to start it.
    std::function<std::optional<Path>()> find_app;
};

struct OpenResult {
    std::optional<OpenWindow> window;
    bool started_app {false};
    std::string warning;
    Failure failure;
};

[[nodiscard]] auto open_video(LiveClient& client, const OpenRequest& request, std::stop_token stop_token) -> OpenResult;

struct CutChoice {
    std::string chapter;
    // "start" or "end"
    std::string edge {"start"};
};

inline constexpr auto maximum_frames = size_t {12};
inline constexpr auto minimum_frame_width = u32 {160};
inline constexpr auto maximum_frame_width = u32 {960};
inline constexpr auto default_frame_width = u32 {480};

struct FramesRequest {
    WindowChoice choice;
    std::vector<std::string> at;
    std::vector<CutChoice> cuts;
    u32 width {default_frame_width};
    // What the stored settings say. The window can forbid it too.
    bool allowed {true};
    Path ffmpeg {"ffmpeg"};
    ProcessExecutor executor {run_process};
};

struct Frame {
    u64 time_ms {0};
    std::string shows;
    std::string jpeg;
};

struct FramesResult {
    Path source;
    std::vector<Frame> frames;
    std::vector<std::string> warnings;
    std::optional<Failure> failure;
};

// Reads the frames at the given times, and the two frames beside each given cut of the window.
[[nodiscard]] auto read_frames(
    LiveClient& client, const FramesRequest& request, std::stop_token stop_token) -> FramesResult;

// The next thing to do about a failure, in one sentence for an agent. Empty when the message says it all.
[[nodiscard]] auto hint_for(const Failure& failure) -> std::string;

} // namespace vidchopper::live
