#include "cli/live_cli.hpp"

#include "acquisition/install_discovery.hpp"
#include "core/path_utils.hpp"
#include "core/timecode.hpp"
#include "live/live_client.hpp"
#include "live/window_actions.hpp"
#include "request/settings_resolution.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <ostream>
#include <system_error>
#include <utility>

namespace vidchopper {

namespace {

using live::Failure;
using live::Json;

constexpr auto live_word = std::string_view {"live"};
constexpr auto longest_wait_seconds = i64 {3600};
constexpr auto one_wait_seconds = i64 {20};

constexpr auto usage = std::string_view {
    "Usage: VidChopperCLI live <command> [options]\n"
    "\n"
    "Works in an open VidChopper window. The person sees each change as it is made, and can undo it.\n"
    "Every command prints one JSON document: {\"ok\":true,\"data\":{...}} or {\"ok\":false,\"error\":{...}}.\n"
    "\n"
    "Commands:\n"
    "  list                          The open windows.\n"
    "  open <video>                  Open a video in the window. Starts the app when it is not running.\n"
    "  show                          The video, its chapters with their ids, and the revision to edit from.\n"
    "      --wait <seconds>          Wait until the chapters change after --since <revision>.\n"
    "  edit --base-revision <rev>    Change chapters. All operations apply, or none.\n"
    "      --operations <json|->     The list of operations, or - to read it from standard input.\n"
    "      --label <text>            What the change does. The person sees it.\n"
    "  undo                          Take back your own latest edit.\n"
    "  select <chapter-id>           Show the person a chapter. --edge start|end chooses the cut.\n"
    "  output                        Set --output-directory, --container, --audio, --encoder, --crf, --cq, --preset or\n"
    "                                --threads for this window.\n"
    "  export                        Export in the window. Takes the options of output, and --revision to export only\n"
    "                                the chapters you read. --wait <seconds> follows it to the end.\n"
    "  cancel                        Stop the window's export.\n"
    "  frames --save-to <folder>     Save frames as JPEG files: --cut <chapter-id>[:start|end], --at <time>, both as\n"
    "                                often as needed, and --width <pixels>. --source <video> works without a window.\n"
    "\n"
    "Options for every command:\n"
    "  --window <id>                 Which window, when several are open.\n"
    "  --source <video>              The window that shows this video.\n"
    "  --as <name>                   Your name in the window. Use the same one each time: undo goes by it.\n"
    "\n"
    "Operations: {\"op\":\"rename\",\"id\":\"c1\",\"name\":\"Intro\"}, {\"op\":\"move\",\"id\":\"c2\",\"start\":\"00:01:12.000\"},\n"
    "  {\"op\":\"split\",\"at\":\"00:02:00.000\",\"name\":\"Part two\"}, {\"op\":\"remove\",\"id\":\"c3\"},\n"
    "  {\"op\":\"add\",\"name\":\"Outro\",\"start\":\"...\",\"end\":\"...\"}, {\"op\":\"replace\",\"chapters\":[...]}\n"};

struct Options {
    std::string command;
    std::vector<std::string> values;
    std::map<std::string, std::vector<std::string>, std::less<>> named;
    std::string error;

    [[nodiscard]] auto has(const std::string_view name) const -> bool {
        return named.find(name) != named.end();
    }
    [[nodiscard]] auto text(const std::string_view name, std::string fallback = {}) const -> std::string {
        const auto found = named.find(name);
        return found == named.end() ? std::move(fallback) : found->second.back();
    }
    [[nodiscard]] auto all(const std::string_view name) const -> std::vector<std::string> {
        const auto found = named.find(name);
        return found == named.end() ? std::vector<std::string> {} : found->second;
    }
};

[[nodiscard]] auto parse_number(const std::string_view text) -> std::optional<i64> {
    auto value = i64 {0};
    const char* const last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data(), last, value);
    return error == std::errc {} && end == last && value >= 0 ? std::optional<i64> {value} : std::nullopt;
}

// Every option takes a value, and an unknown one is refused: a typo must not change what a command does.
[[nodiscard]] auto parse_options(const std::vector<std::string>& arguments) -> Options {
    constexpr auto everywhere = std::array<std::string_view, 3> {"--window", "--source", "--as"};
    constexpr auto output = std::array<std::string_view, 8> {
        "--output-directory", "--container", "--audio", "--encoder", "--crf", "--cq", "--preset", "--threads"};
    const auto allowed = std::map<std::string_view, std::vector<std::string_view>> {
        {"list", {}},
        {"open", {}},
        {"show", {"--wait", "--since"}},
        {"edit", {"--base-revision", "--operations", "--label"}},
        {"undo", {}},
        {"select", {"--edge"}},
        {"output", {output.begin(), output.end()}},
        {"export",
            {"--revision",
                "--wait",
                "--output-directory",
                "--container",
                "--audio",
                "--encoder",
                "--crf",
                "--cq",
                "--preset",
                "--threads"}},
        {"cancel", {}},
        {"frames", {"--save-to", "--cut", "--at", "--width"}},
    };
    auto options = Options {};
    if (arguments.size() < 2) {
        options.error = "Name a command. `VidChopperCLI live --help` lists them.";
        return options;
    }
    options.command = arguments[1];
    const auto command = allowed.find(options.command);
    if (command == allowed.end()) {
        options.error =
            std::format("There is no command '{}'. `VidChopperCLI live --help` lists them.", options.command);
        return options;
    }
    for (auto index = size_t {2}; index < arguments.size(); ++index) {
        const std::string& argument = arguments[index];
        if (!argument.starts_with("--")) {
            options.values.push_back(argument);
            continue;
        }
        const bool known = std::ranges::find(everywhere, argument) != everywhere.end()
            || std::ranges::find(command->second, argument) != command->second.end();
        if (!known) {
            options.error = std::format("'live {}' has no option {}.", options.command, argument);
            return options;
        }
        if (index + 1 >= arguments.size()) {
            options.error = std::format("{} needs a value.", argument);
            return options;
        }
        options.named[argument].push_back(arguments[++index]);
    }
    const size_t expected = options.command == "open" || options.command == "select" ? 1 : 0;
    if (options.values.size() != expected) {
        options.error = options.command == "open" ? "Name one video: live open <video>."
            : options.command == "select"
            ? "Name one chapter: live select <chapter-id>."
            : std::format("'live {}' takes no '{}'.", options.command, options.values.front());
    }
    return options;
}

// The agent that runs this command, as far as its environment tells.
[[nodiscard]] auto default_name() -> std::string {
    constexpr auto known = std::array<std::pair<const char*, std::string_view>, 4> {{
        {"CLAUDECODE", "Claude Code"},
        {"CODEX_SANDBOX", "Codex"},
        {"CODEX_THREAD_ID", "Codex"},
        {"GEMINI_CLI", "Gemini"},
    }};
    for (const auto& [variable, name] : known) {
#ifdef _WIN32
        auto size = size_t {0};
        const bool set = getenv_s(&size, nullptr, 0, variable) == 0 && size > 0;
#else
        const bool set = std::getenv(variable) != nullptr;
#endif
        if (set) {
            return std::string {name};
        }
    }
    return "Command line";
}

struct Result {
    std::optional<Json> data;
    std::vector<std::string> warnings;
    Failure failure;
};

[[nodiscard]] auto failed(std::string message, const std::string_view error = live::code::invalid_request) -> Result {
    return Result {.failure = Failure {.code = std::string {error}, .message = std::move(message)}};
}

[[nodiscard]] auto succeeded(Json data, std::vector<std::string> warnings = {}) -> Result {
    return Result {.data = std::optional<Json> {std::in_place, std::move(data)}, .warnings = std::move(warnings)};
}

[[nodiscard]] auto result_of(live::Answer answer) -> Result {
    return answer.ok() ? succeeded(std::move(*answer.data)) : Result {.failure = std::move(answer.failure)};
}

[[nodiscard]] auto full_path(const std::string& text) -> Path {
    auto error = std::error_code {};
    const Path path = path_from_utf8(text);
    const Path full = std::filesystem::absolute(path, error);
    return error ? path : full.lexically_normal();
}

[[nodiscard]] auto choice_of(const Options& options) -> live::WindowChoice {
    auto choice = live::WindowChoice {.window = options.text("--window")};
    if (options.has("--source")) {
        choice.source = full_path(options.text("--source"));
    }
    return choice;
}

[[nodiscard]] auto output_changes(const Options& options, std::string& error) -> Json {
    auto changes = Json::object();
    for (const std::string_view name : {"--container", "--audio", "--encoder", "--preset"}) {
        if (options.has(name)) {
            changes[std::string {name.substr(2)}] = options.text(name);
        }
    }
    for (const std::string_view name : {"--crf", "--cq", "--threads"}) {
        if (options.has(name)) {
            const std::optional<i64> number = parse_number(options.text(name));
            if (!number.has_value()) {
                error = std::format("{} must be a whole number.", name);
                return changes;
            }
            changes[std::string {name.substr(2)}] = static_cast<u64>(*number);
        }
    }
    if (options.has("--output-directory")) {
        changes["directory"] = path_to_utf8(full_path(options.text("--output-directory")));
    }
    return changes;
}

[[nodiscard]] auto wait_seconds(const Options& options) -> std::optional<i64> {
    const std::optional<i64> seconds = parse_number(options.text("--wait", "0"));
    return seconds.has_value() && *seconds <= longest_wait_seconds ? seconds : std::nullopt;
}

class LiveCommand final {
public:
    LiveCommand(const CliRunRequest& request, const Options& options)
        : request_ {request}
        , options_ {options}
        , name_ {options.text("--as", default_name())}
        , client_ {live::Caller {.id = "cli-" + name_, .name = name_}} {
    }

    [[nodiscard]] auto run() -> Result {
        if (options_.command == "list") {
            return list();
        }
        if (options_.command == "open") {
            return open();
        }
        if (options_.command == "frames") {
            return frames();
        }
        live::FoundWindow found = client_.find(choice_of(options_));
        if (!found.window.has_value()) {
            return Result {.failure = std::move(found.failure)};
        }
        const live::Endpoint& window = found.window->endpoint;
        if (options_.command == "show") {
            return show(*found.window);
        }
        if (options_.command == "edit") {
            return edit(window);
        }
        if (options_.command == "undo") {
            return result_of(client_.ask(window, "undo"));
        }
        if (options_.command == "select") {
            auto parameters = Json {{"id", options_.values.front()}};
            if (options_.has("--edge")) {
                parameters["edge"] = options_.text("--edge");
            }
            return result_of(client_.ask(window, "select", std::move(parameters)));
        }
        if (options_.command == "output") {
            auto error = std::string {};
            const Json changes = output_changes(options_, error);
            if (!error.empty() || changes.empty()) {
                return failed(error.empty() ? "Name at least one setting to change." : error);
            }
            return result_of(client_.ask(window, "output", changes));
        }
        if (options_.command == "export") {
            return start_export(*found.window);
        }
        const live::Answer answer = client_.ask(window, "cancel_export");
        return answer.ok() ? succeeded(Json {{"export", (*answer.data)["export"]}})
                           : Result {.failure = answer.failure};
    }

private:
    [[nodiscard]] auto list() -> Result {
        auto windows = Json::array();
        for (const live::OpenWindow& window : client_.windows()) {
            auto entry = Json {{"window", window.id()}};
            if (const std::optional<Path> source = window.source(); source.has_value()) {
                entry["source"] = path_to_utf8(*source);
            }
            windows.push_back(std::move(entry));
        }
        return succeeded(Json {{"windows", std::move(windows)}});
    }

    [[nodiscard]] auto open() -> Result {
        const Path source = full_path(options_.values.front());
        auto error = std::error_code {};
        if (!std::filesystem::is_regular_file(source, error)) {
            return failed(std::format("There is no file at {}.", path_to_utf8(source)), "SOURCE_NOT_FOUND");
        }
        const live::OpenResult opened = live::open_video(client_,
            live::OpenRequest {
                .source = source,
                .window = options_.text("--window"),
                .find_app = [this]() { return find_desktop_app(request_.executable_path); },
            },
            {});
        if (!opened.window.has_value()) {
            return Result {.failure = opened.failure};
        }
        Json data = live::describe_window(opened.window->state);
        data["started_app"] = opened.started_app;
        return succeeded(
            std::move(data), opened.warning.empty() ? std::vector<std::string> {} : std::vector {opened.warning});
    }

    [[nodiscard]] auto show(const live::OpenWindow& window) -> Result {
        const std::optional<i64> seconds = wait_seconds(options_);
        if (!seconds.has_value()) {
            return failed(std::format("--wait must be 0 to {} seconds.", longest_wait_seconds));
        }
        if (*seconds == 0) {
            return succeeded(live::describe_window(window.state));
        }
        const std::string since = options_.text("--since", window.state.value("revision", std::string {}));
        for (i64 left = *seconds; true; left -= one_wait_seconds) {
            const live::Answer answer = client_.ask(window.endpoint,
                "wait",
                Json {{"revision", since}, {"seconds", (std::min)(left, one_wait_seconds)}},
                {},
                std::chrono::seconds {one_wait_seconds + 10});
            if (!answer.ok() || answer.data->value("changed", false) || left <= one_wait_seconds) {
                return answer.ok() ? succeeded(live::describe_window(*answer.data))
                                   : Result {.failure = answer.failure};
            }
        }
    }

    [[nodiscard]] auto edit(const live::Endpoint& window) -> Result {
        auto text = options_.text("--operations", "-");
        if (text == "-") {
            text.assign(std::istreambuf_iterator<char> {std::cin}, std::istreambuf_iterator<char> {});
        }
        Json operations = Json::parse(text, nullptr, false);
        if (operations.is_object()) {
            operations = Json::array({operations});
        }
        if (!operations.is_array()) {
            return failed("--operations must be a JSON list of operations.");
        }
        auto parameters = Json {{"base_revision", options_.text("--base-revision")}, {"operations", operations}};
        if (options_.has("--label")) {
            parameters["label"] = options_.text("--label");
        }
        return result_of(client_.ask(window, "edit", std::move(parameters)));
    }

    [[nodiscard]] auto start_export(const live::OpenWindow& window) -> Result {
        auto error = std::string {};
        const Json changes = output_changes(options_, error);
        const std::optional<i64> seconds = wait_seconds(options_);
        if (!error.empty() || !seconds.has_value()) {
            return failed(error.empty() ? std::format("--wait must be 0 to {} seconds.", longest_wait_seconds) : error);
        }
        const std::string revision = options_.text("--revision", window.state.value("revision", std::string {}));
        live::Answer answer =
            client_.ask(window.endpoint, "export", Json {{"revision", revision}, {"output", changes}});
        if (!answer.ok()) {
            return Result {.failure = std::move(answer.failure)};
        }
        Json exported = (*answer.data)["export"];
        const u64 run = exported.value("run", u64 {0});
        u64 sequence = answer.data->value("export_sequence", u64 {0});
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds {*seconds};
        while (exported.value("state", std::string {}) == "running" && std::chrono::steady_clock::now() < deadline) {
            answer = client_.ask(window.endpoint,
                "wait",
                Json {{"export_sequence", sequence}, {"seconds", one_wait_seconds}},
                {},
                std::chrono::seconds {one_wait_seconds + 10});
            if (!answer.ok()) {
                return Result {.failure = std::move(answer.failure)};
            }
            sequence = answer.data->value("export_sequence", u64 {0});
            if ((*answer.data)["export"].value("run", u64 {0}) != run) {
                break;
            }
            exported = (*answer.data)["export"];
        }
        return succeeded(Json {{"export", std::move(exported)}});
    }

    [[nodiscard]] auto frames() -> Result {
        const std::optional<i64> width =
            parse_number(options_.text("--width", std::to_string(live::default_frame_width)));
        if (!options_.has("--save-to") || !width.has_value()) {
            return failed(width.has_value() ? "Name a folder with --save-to." : "--width must be a whole number.");
        }
        const SettingsResolution stored = resolve_settings(
            SettingsResolutionRequest {.executable_path = request_.executable_path, .use_gui_config = true});
        auto wanted = live::FramesRequest {
            .choice = choice_of(options_),
            .at = options_.all("--at"),
            .width = static_cast<u32>((std::min)(*width, i64 {100000})),
            .allowed = stored.loaded.export_settings.agents_see_frames,
            .ffmpeg = path_from_utf8(stored.loaded.export_settings.ffmpeg_path),
        };
        for (const std::string& cut : options_.all("--cut")) {
            const size_t colon = cut.find(':');
            wanted.cuts.push_back(live::CutChoice {
                .chapter = cut.substr(0, colon),
                .edge = colon == std::string::npos ? std::string {"start"} : cut.substr(colon + 1),
            });
        }
        live::FramesResult read = live::read_frames(client_, wanted, {});
        if (read.failure.has_value()) {
            return Result {.failure = std::move(*read.failure)};
        }
        const Path folder = full_path(options_.text("--save-to"));
        auto error = std::error_code {};
        std::filesystem::create_directories(folder, error);
        auto saved = Json::array();
        for (const live::Frame& frame : read.frames) {
            std::string name = "frame " + format_millisecond_timecode(frame.time_ms);
            std::ranges::replace(name, ':', '-');
            // A folder an agent names can hold other people's files. Nothing in it is replaced.
            Path path = folder / (name + ".jpg");
            for (auto number = 2; std::filesystem::exists(path, error); ++number) {
                path = folder / std::format("{} {}.jpg", name, number);
            }
            auto file = std::ofstream {path, std::ios::binary};
            file.write(frame.jpeg.data(), static_cast<std::streamsize>(frame.jpeg.size()));
            file.close();
            if (!file) {
                return failed(
                    std::format("The frame could not be saved to {}.", path_to_utf8(path)), "PERMISSION_DENIED");
            }
            saved.push_back(Json {
                {"path", path_to_utf8(path)},
                {"time", format_millisecond_timecode(frame.time_ms)},
                {"shows", frame.shows},
            });
        }
        return succeeded(Json {{"source", path_to_utf8(read.source)}, {"frames", std::move(saved)}}, read.warnings);
    }

    const CliRunRequest& request_;
    const Options& options_;
    std::string name_;
    live::LiveClient client_;
};

} // namespace

auto is_live_command(const std::vector<std::string>& arguments) -> bool {
    return !arguments.empty() && arguments.front() == live_word;
}

auto live_usage() -> std::string_view {
    return usage;
}

auto run_live_cli(const CliRunRequest& request) -> CliExitCode {
    const std::vector<std::string>& arguments = request.arguments;
    if (arguments.size() == 1 || std::ranges::find(arguments, "--help") != arguments.end()
        || std::ranges::find(arguments, "-h") != arguments.end()) {
        request.output << usage;
        return CliExitCode::Success;
    }
    const Options options = parse_options(arguments);
    const Result result = options.error.empty() ? LiveCommand {request, options}.run() : failed(options.error);
    auto document = Json::object();
    document["ok"] = result.data.has_value();
    if (result.data.has_value()) {
        document["data"] = *result.data;
    } else {
        auto error = Json {
            {"code", result.failure.code},
            {"message", result.failure.message},
            {"retryable", result.failure.retryable},
        };
        if (const std::string hint = live::hint_for(result.failure); !hint.empty()) {
            error["hint"] = hint;
        }
        if (!result.failure.details.is_null()) {
            error["details"] = result.failure.details;
        }
        document["error"] = std::move(error);
    }
    document["warnings"] = result.warnings;
    request.output << document.dump(2, ' ', false, Json::error_handler_t::replace) << '\n';
    return result.data.has_value() ? CliExitCode::Success : CliExitCode::ValidationError;
}

} // namespace vidchopper
