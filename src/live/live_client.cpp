#include "live/live_client.hpp"

#include "core/path_utils.hpp"
#include "core/timecode.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <system_error>
#include <utility>

namespace vidchopper::live {

namespace {

// A window that is busy for longer than this is left out of the list.
constexpr auto listing_timeout = std::chrono::seconds {3};
constexpr auto attendance_timeout = std::chrono::hours {24 * 365};

[[nodiscard]] auto failure_of(const CallStatus status) -> Failure {
    switch (status) {
    case CallStatus::Ok:
        break;
    case CallStatus::NotFound:
    case CallStatus::Closed:
        return Failure {
            .code = std::string {code::window_closed},
            .message = "The VidChopper window was closed. Edits that were not saved went with it.",
        };
    case CallStatus::Untrusted:
        return Failure {
            .code = std::string {code::window_closed},
            .message = "The window belongs to another user of this computer.",
        };
    case CallStatus::TimedOut:
        return Failure {
            .code = std::string {code::window_silent},
            .message = "The VidChopper window did not answer in time. Read its chapters before trying again.",
            .retryable = true,
        };
    case CallStatus::Cancelled:
        return Failure {
            .code = std::string {code::cancelled},
            .message = "The call was cancelled. Read the chapters to see whether it was too late.",
            .retryable = true,
        };
    }
    return Failure {.code = std::string {code::window_silent}, .message = "The window sent something unreadable."};
}

[[nodiscard]] auto parse_answer(const std::string& line) -> Answer {
    const Json reply = Json::parse(line, nullptr, false);
    if (reply.is_object() && reply.value("ok", false) && reply.contains("data")) {
        return Answer {.data = std::optional<Json> {std::in_place, reply["data"]}};
    }
    if (reply.is_object() && reply.contains("error") && reply["error"].is_object()) {
        const Json& error = reply["error"];
        return Answer {.failure = Failure {
                           .code = error.value("code", std::string {code::window_silent}),
                           .message = error.value("message", std::string {}),
                           .retryable = error.value("retryable", false),
                           .details = error.contains("details") ? error["details"] : Json {},
                       }};
    }
    return Answer {.failure = failure_of(CallStatus::Ok)};
}

} // namespace

auto OpenWindow::id() const -> std::string {
    return state.value("window", std::string {});
}

auto OpenWindow::source() const -> std::optional<Path> {
    if (!state.contains("video") || !state["video"].is_object()) {
        return std::nullopt;
    }
    return path_from_utf8(state["video"].value("source", std::string {}));
}

auto OpenWindow::shows(const Path& video) const -> bool {
    const std::optional<Path> open = source();
    auto error = std::error_code {};
    return open.has_value() && (*open == video || std::filesystem::equivalent(*open, video, error));
}

auto OpenWindow::chapters() const -> std::vector<ChapterSegment> {
    auto result = std::vector<ChapterSegment> {};
    for (const Json& chapter : state.value("chapters", Json::array())) {
        result.push_back(ChapterSegment {
            .name = chapter.value("name", std::string {}),
            .start_ms = parse_millisecond_timecode(chapter.value("start", std::string {})).value_or(0),
            .end_ms = parse_millisecond_timecode(chapter.value("end", std::string {})).value_or(0),
            .output_name = chapter.value("output_name", std::string {}),
        });
    }
    return result;
}

auto LiveClient::shown_to_agent(const std::string& window, const Json& revision) -> void {
    if (revision.is_string()) {
        const auto lock = std::scoped_lock {mutex_};
        shown_[window] = revision.get<std::string>();
    }
}

auto LiveClient::changed_since_shown(const OpenWindow& window, const std::stop_token stop_token) -> std::string {
    auto shown = std::string {};
    {
        const auto lock = std::scoped_lock {mutex_};
        const auto found = shown_.find(window.id());
        if (found == shown_.end() || Json(found->second) == window.state["revision"]) {
            return {};
        }
        shown = found->second;
    }
    const Answer answer = ask(window.endpoint, "state", Json {{"since", shown}}, stop_token);
    auto changes = std::string {};
    for (const Json& change : answer.ok() ? answer.data->value("changes", Json::array()) : Json::array()) {
        const auto by = change.value("by", std::string {});
        changes += (changes.empty() ? "" : ", ") + (by == "person" ? std::string {"the person"} : by) + ": "
            + change.value("change", std::string {});
    }
    return changes.empty() ? std::string {}
                           : "The window changed after you last read it (" + changes
            + "). This uses the chapters as they are now. Keep what the person did: do not put your own values back.";
}

auto no_window_failure() -> Failure {
    return Failure {
        .code = std::string {code::no_window},
        .message = "No VidChopper window is open on this computer.",
    };
}

LiveClient::LiveClient(Caller caller)
    : caller_ {std::move(caller)} {
}

auto LiveClient::set_name(std::string name) -> void {
    const auto lock = std::scoped_lock {mutex_};
    caller_.name = std::move(name);
}

auto LiveClient::request_line(const std::string_view method, const Json& params) -> std::string {
    const auto lock = std::scoped_lock {mutex_};
    return to_line(Json {
        {"live", protocol_version},
        {"caller", {{"id", caller_.id}, {"name", caller_.name}}},
        {"method", method},
        {"params", params},
    });
}

auto LiveClient::ask(const Endpoint& window,
    const std::string_view method,
    Json params,
    const std::stop_token stop_token,
    const std::chrono::milliseconds timeout) -> Answer {
    const CallResult result = call(window.address, request_line(method, params), timeout, stop_token);
    return result.ok() ? parse_answer(result.line) : Answer {.failure = failure_of(result.status)};
}

auto LiveClient::windows(const std::stop_token stop_token) -> std::vector<OpenWindow> {
    auto result = std::vector<OpenWindow> {};
    for (const Endpoint& endpoint : list_endpoints()) {
        Answer answer = ask(endpoint, "state", Json::object(), stop_token, listing_timeout);
        if (answer.ok()) {
            result.push_back(OpenWindow {.endpoint = endpoint, .state = std::move(*answer.data)});
        }
    }
    return result;
}

auto LiveClient::find(const WindowChoice& choice, const std::stop_token stop_token) -> FoundWindow {
    // Why a window that is there cannot be used is more helpful than that none was found.
    auto refusal = std::optional<Failure> {};
    auto open = std::vector<OpenWindow> {};
    for (const Endpoint& endpoint : list_endpoints()) {
        if (!choice.window.empty() && std::to_string(endpoint.process_id) != choice.window) {
            continue;
        }
        Answer answer = ask(endpoint, "state", Json::object(), stop_token);
        if (answer.ok()) {
            open.push_back(OpenWindow {.endpoint = endpoint, .state = std::move(*answer.data)});
        } else if (answer.failure.code != code::window_closed) {
            refusal = answer.failure;
        }
    }
    if (choice.source.has_value()) {
        std::erase_if(open, [&choice](const OpenWindow& window) -> bool { return !window.shows(*choice.source); });
    }
    if (open.size() == 1) {
        return FoundWindow {.window = std::move(open.front())};
    }
    if (open.empty()) {
        if (refusal.has_value()) {
            return FoundWindow {.failure = *refusal};
        }
        Failure failure = no_window_failure();
        if (choice.source.has_value()) {
            failure.message = "This video is not open in a VidChopper window.";
        } else if (!choice.window.empty()) {
            failure.message = std::format("There is no VidChopper window {}.", choice.window);
        }
        return FoundWindow {.failure = std::move(failure)};
    }
    auto listed = Json::array();
    for (const OpenWindow& window : open) {
        const std::optional<Path> source = window.source();
        auto entry = Json {{"window", window.id()}};
        if (source.has_value()) {
            entry["source"] = path_to_utf8(*source);
        }
        listed.push_back(std::move(entry));
    }
    return FoundWindow {.failure = Failure {
                            .code = std::string {code::several_windows},
                            .message = "Several VidChopper windows are open. Say which one with 'window'.",
                            .details = Json {{"windows", std::move(listed)}},
                        }};
}

auto LiveClient::attend(const Endpoint& window) -> void {
    const std::string line = request_line("attend", Json::object());
    const auto lock = std::scoped_lock {mutex_};
    if (attendances_.contains(window.address)) {
        return;
    }
    // Ends when the window closes, when the person stops agents, or with this client.
    attendances_.emplace(window.address, std::jthread {[address = window.address, line](const std::stop_token stop) {
        static_cast<void>(call(address, line, attendance_timeout, stop));
    }});
}

} // namespace vidchopper::live
