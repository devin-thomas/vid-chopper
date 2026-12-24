#include "live/window_actions.hpp"

#include "core/frame_time.hpp"
#include "core/path_utils.hpp"
#include "core/timecode.hpp"
#include "live/launch_app.hpp"
#include "services/still_service.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <thread>
#include <utility>

namespace vidchopper::live {

namespace {

constexpr auto start_timeout = std::chrono::seconds {40};
constexpr auto open_timeout = std::chrono::seconds {130};
constexpr auto frame_threads = size_t {4};

[[nodiscard]] auto wrong(std::string message) -> Failure {
    return Failure {.code = std::string {code::invalid_request}, .message = std::move(message), .retryable = true};
}

// Adds the frames on both sides of a cut. Returns what is wrong with the choice, or nothing.
[[nodiscard]] auto add_cut(const Json& state, const CutChoice& cut, std::vector<Frame>& frames) -> std::string {
    const Json chapters = state.value("chapters", Json::array());
    const auto chapter = std::ranges::find_if(chapters,
        [&cut](const Json& candidate) -> bool { return candidate.value("id", std::string {}) == cut.chapter; });
    if (chapter == chapters.end()) {
        return std::format("There is no chapter {} in the window. Read its chapters again.", cut.chapter);
    }
    if (cut.edge != "start" && cut.edge != "end") {
        return "A cut is at the start or the end of a chapter.";
    }
    const Json video = state.value("video", Json::object());
    const Json stated = video.value("frame_rate", Json::object());
    const FrameRate rate = stepping_frame_rate(FrameRate {
        .numerator = stated.value("numerator", u32 {0}),
        .denominator = stated.value("denominator", u32 {1}),
    });
    const std::string text = chapter->value(cut.edge, std::string {});
    const u64 time = parse_millisecond_timecode(text).value_or(0);
    const u64 frame = frame_at_or_after(time, rate);
    const std::string where = std::format("the {} of {} ({})", cut.edge, cut.chapter, text);
    if (frame > 0) {
        frames.push_back(Frame {.time_ms = frame_start_ms(frame - 1, rate), .shows = "Last frame before " + where});
    }
    if (time < video.value("duration_ms", u64 {0})) {
        frames.push_back(Frame {.time_ms = frame_start_ms(frame, rate), .shows = "First frame from " + where});
    }
    return {};
}

} // namespace

auto describe_window(const Json& state) -> Json {
    auto data = Json::object();
    for (const char* const name :
        {"window", "app_version", "visible", "revision", "chapters", "unsaved_changes", "changed", "output"}) {
        if (state.contains(name)) {
            data[name] = state[name];
        }
    }
    if (state.contains("video") && state["video"].is_object()) {
        data["source"] = state["video"].value("source", std::string {});
        data["duration"] = state["video"].value("duration", std::string {});
    }
    if (state.contains("selected") && state["selected"].is_string()) {
        data["selected"] = state["selected"];
    }
    data["problems"] = state.value("problems", Json::array());
    data["frames_allowed"] = state.value("frames", true);
    const Json exported = state.value("export", Json::object());
    const Json clips = exported.value("clips", Json::array());
    data["export"] = Json {
        {"state", exported.value("state", std::string {"none"})},
        {"percent", exported.value("percent", 0)},
        {"clips_saved",
            std::ranges::count_if(clips,
                [](const Json& clip) -> bool {
                    const std::string clip_state = clip.value("state", std::string {});
                    return clip_state == "saved" || clip_state == "kept";
                })},
        {"clips", clips.size()},
        {"message", exported.value("message", std::string {})},
    };
    return data;
}

auto open_video(LiveClient& client, const OpenRequest& request, const std::stop_token stop_token) -> OpenResult {
    std::vector<OpenWindow> windows = client.windows(stop_token);
    if (!request.window.empty()) {
        std::erase_if(windows, [&request](const OpenWindow& window) -> bool { return window.id() != request.window; });
        if (windows.empty()) {
            return OpenResult {.failure = no_window_failure()};
        }
    }
    const auto showing = std::ranges::find_if(
        windows, [&request](const OpenWindow& window) -> bool { return window.shows(request.source); });
    if (showing != windows.end()) {
        return OpenResult {.window = std::move(*showing)};
    }
    // A window without a video, then the only window there is.
    auto target =
        std::ranges::find_if(windows, [](const OpenWindow& window) -> bool { return !window.source().has_value(); });
    if (target == windows.end() && windows.size() == 1) {
        target = windows.begin();
    }
    if (target != windows.end()) {
        Answer answer = client.ask(
            target->endpoint, "open", Json {{"path", path_to_utf8(request.source)}}, stop_token, open_timeout);
        if (!answer.ok()) {
            return OpenResult {.failure = std::move(answer.failure)};
        }
        return OpenResult {.window = OpenWindow {.endpoint = target->endpoint, .state = std::move(*answer.data)}};
    }

    const std::optional<Path> app = request.find_app ? request.find_app() : std::nullopt;
    if (!app.has_value()) {
        return OpenResult {.failure = Failure {
                               .code = std::string {code::app_not_found},
                               .message = "No VidChopper window is open, and the desktop app was not found.",
                           }};
    }
    const LaunchResult launched = launch_app(*app, {"--no-activate", path_to_utf8(request.source)});
    if (!launched.started) {
        return OpenResult {.failure = Failure {.code = std::string {code::app_not_found}, .message = launched.error}};
    }
    const auto deadline = std::chrono::steady_clock::now() + start_timeout;
    while (std::chrono::steady_clock::now() < deadline && !stop_token.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds {150});
        FoundWindow found = client.find(WindowChoice {.source = request.source}, stop_token);
        if (found.window.has_value()) {
            return OpenResult {
                .window = std::move(found.window),
                .started_app = true,
                .warning = launched.independent
                    ? std::string {}
                    : std::string {"The window may close when this agent session ends. Save before that."},
            };
        }
    }
    return OpenResult {.failure = Failure {
                           .code = std::string {code::window_silent},
                           .message = "VidChopper was started but does not show this video yet.",
                           .retryable = true,
                       }};
}

auto read_frames(LiveClient& client, const FramesRequest& request, const std::stop_token stop_token) -> FramesResult {
    auto result = FramesResult {};
    const auto refuse = [&result](Failure failure) -> FramesResult {
        result.failure = std::move(failure);
        return result;
    };
    if (request.at.empty() && request.cuts.empty()) {
        return refuse(wrong("Name times in the video, or cuts of the open window."));
    }
    if (request.width < minimum_frame_width || request.width > maximum_frame_width) {
        return refuse(
            wrong(std::format("Frames can be {} to {} pixels wide.", minimum_frame_width, maximum_frame_width)));
    }

    const FoundWindow found = client.find(request.choice, stop_token);
    auto source = request.choice.source;
    auto allowed = request.allowed;
    if (found.window.has_value()) {
        source = source.has_value() ? source : found.window->source();
        allowed = allowed && found.window->state.value("frames", true);
    } else if (!request.cuts.empty() || !source.has_value()) {
        return refuse(found.failure);
    }
    if (!source.has_value()) {
        return refuse(Failure {.code = std::string {code::no_video}, .message = "No video is open in this window."});
    }
    if (!allowed) {
        return refuse(
            Failure {.code = std::string {code::frames_off}, .message = "The person turned off frames for agents."});
    }
    result.source = *source;

    auto wanted = std::vector<Frame> {};
    for (const std::string& time : request.at) {
        const std::optional<u64> parsed = parse_millisecond_timecode(time);
        if (!parsed.has_value()) {
            return refuse(wrong(std::format("'{}' is not a time. Write it as HH:MM:SS.mmm.", time)));
        }
        wanted.push_back(Frame {.time_ms = *parsed, .shows = "Frame at " + format_millisecond_timecode(*parsed)});
    }
    for (const CutChoice& cut : request.cuts) {
        if (std::string problem = add_cut(found.window->state, cut, wanted); !problem.empty()) {
            return refuse(wrong(std::move(problem)));
        }
    }
    if (wanted.size() > maximum_frames) {
        return refuse(wrong(std::format(
            "That is {} frames. One call reads at most {}, and a cut takes two.", wanted.size(), maximum_frames)));
    }

    auto stills = StillService {request.ffmpeg, request.executor};
    auto pictures = std::vector<StillResult>(wanted.size());
    {
        auto next = std::atomic<size_t> {0};
        auto threads = std::vector<std::jthread> {};
        for (auto thread = size_t {0}; thread < (std::min)(frame_threads, wanted.size()); ++thread) {
            threads.emplace_back([&]() -> void {
                for (size_t index = next++; index < wanted.size(); index = next++) {
                    pictures[index] = stills.read(
                        StillRequest {
                            .source_path = *source,
                            .start_ms = wanted[index].time_ms,
                            .count = 1,
                            .maximum_width = request.width,
                            .format = StillFormat::Jpeg,
                        },
                        stop_token);
                }
            });
        }
    }
    for (auto index = size_t {0}; index < wanted.size(); ++index) {
        if (pictures[index].ok()) {
            wanted[index].jpeg = std::move(pictures[index].pictures.front());
            result.frames.push_back(std::move(wanted[index]));
        } else {
            result.warnings.push_back(std::format("{}: {}", wanted[index].shows, pictures[index].error_message));
        }
    }
    if (stop_token.stop_requested()) {
        return refuse(
            Failure {.code = std::string {code::cancelled}, .message = "The call was cancelled.", .retryable = true});
    }
    if (result.frames.empty()) {
        return refuse(Failure {.code = std::string {code::frames_unavailable}, .message = result.warnings.front()});
    }
    return result;
}

auto hint_for(const Failure& failure) -> std::string {
    constexpr auto hints = std::array<std::pair<std::string_view, std::string_view>, 15> {{
        {code::no_window,
            "Open the video in the window when the person wants to see it. Everything else works without a window."},
        {code::several_windows, "Pass 'window' with one of the ids in the details."},
        {code::window_closed, "Open the video in a window again, or work without one."},
        {code::window_silent, "Read the window before you repeat an edit: it may have been made."},
        {code::conflict,
            "The details hold the newest chapters and revision. Keep what the person did, send a new edit with that "
            "revision, and go on with the task. Do not wait for the person to finish."},
        {code::exporting, "Follow the export, or cancel it."},
        {code::unsaved_changes,
            "Ask the person, or save the chapters to a chapter file or export them, then open the video."},
        {code::person_busy, "Try again in a moment."},
        {code::stopped,
            "Stop working in the window and tell the person. Do not try again unless they say they allowed it."},
        {code::nothing_to_undo, "Read the chapters and make a new edit."},
        {code::version_mismatch, "Tell the person which part to update."},
        {code::no_video, "Open a video in the window first."},
        {code::app_not_found, "Ask the person to open VidChopper, or work without a window."},
        {code::frames_off,
            "Work from the chapter times and names. Only the person can turn frames on, in VidChopper's Settings, Agents."},
        {code::frames_unavailable, "Check the times against the length of the video, and whether FFmpeg works."},
    }};
    const auto found = std::ranges::find(
        hints, std::string_view {failure.code}, &std::pair<std::string_view, std::string_view>::first);
    return found == hints.end() ? std::string {} : std::string {found->second};
}

} // namespace vidchopper::live
