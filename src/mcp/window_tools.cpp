#include "mcp/window_tools.hpp"

#include "core/path_utils.hpp"
#include "core/timecode.hpp"
#include "live/window_actions.hpp"
#include "mcp/window_runs.hpp"
#include "request/settings_resolution.hpp"
#include "services/safe_filesystem.hpp"
#include "services/tool_discovery.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <format>
#include <thread>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto largest_count = i64 {9007199254740991};
constexpr auto maximum_operations = size_t {1000};
constexpr auto maximum_windows_listed = size_t {16};
constexpr auto maximum_wait_seconds = i64 {30};

// ---- Schemas ------------------------------------------------------------------------------------------------

[[nodiscard]] auto window_property() -> schema::Property {
    return schema::Property {.name = "window",
        .definition =
            schema::string_type("Which open window, from get_window. Needed only when several are open.", 1, 24),
        .required = false};
}

[[nodiscard]] auto revision_type(std::string description) -> Json {
    return schema::string_type(std::move(description), 3, 40);
}

[[nodiscard]] auto chapter_id_type() -> Json {
    return schema::string_type("Chapter id such as c3. It stays with the chapter when others move.", 2, 24);
}

[[nodiscard]] auto live_chapter_schema() -> Json {
    return schema::object_type({
        {"id", chapter_id_type(), true},
        {"name", schema::string_type("Chapter name. The clip is named after it.", 0, 1024), true},
        {"start", schema::string_type("Start as HH:MM:SS.mmm.", 1, 32), true},
        {"end", schema::string_type("End as HH:MM:SS.mmm.", 1, 32), true},
        {"output_name", schema::string_type("Clip name, when it is not the chapter name.", 0, 1024), false},
        {"edited_by_person",
            schema::boolean_type("True when the person named this chapter or moved one of its cuts. Keep it that way, "
                                 "unless they ask for something else."),
            false},
    });
}

[[nodiscard]] auto live_chapters_schema(std::string description) -> Json {
    return schema::array_type(live_chapter_schema(), maximum_chapters, std::move(description));
}

[[nodiscard]] auto output_schema() -> Json {
    return schema::object_type(
        {
            {"directory", schema::string_type("Folder the clips go in.", 0, maximum_path_characters), true},
            {"container", schema::enum_type({"source", "mp4", "mkv"}, "File type of the clips."), true},
            {"audio", schema::enum_type({"copy", "aac"}, "Keep the audio as it is, or encode it as AAC."), true},
            {"encoder", schema::string_type("auto, x264, hevc_nvenc or hevc_videotoolbox.", 1, 32), true},
        },
        "Where the clips go and how they are made.");
}

[[nodiscard]] auto window_export_schema() -> Json {
    return schema::object_type(
        {
            {"state",
                schema::enum_type({"none", "running", "succeeded", "failed", "cancelled"}, "The last export."),
                true},
            {"percent", schema::integer_type("Progress of the export.", 0, 100), true},
            {"clips_saved", schema::integer_type("Clips that are done.", 0, 1000), true},
            {"clips", schema::integer_type("Clips in the export.", 0, 1000), true},
            {"message", schema::string_type("Why it stopped, when it did.", 0, 1024), true},
        },
        "The window's own export. start_export starts one and returns a run_id to follow it with.");
}

[[nodiscard]] auto window_data_schema() -> Json {
    return schema::object_type({
        {"window", schema::string_type("Id of the window.", 1, 24), true},
        {"app_version", schema::string_type("Version of the open app.", 0, 64), true},
        {"visible", schema::boolean_type("False when the window is hidden or minimised."), true},
        {"source", schema::string_type("The open video. Absent when none is open.", 1, maximum_path_characters), false},
        {"duration", schema::string_type("Length of the video as HH:MM:SS.mmm.", 1, 32), false},
        {"revision", revision_type("Pass this as base_revision to edit_chapters. Every change gives a new one."), true},
        {"chapters", live_chapters_schema("The chapters as the person sees them now, in order."), true},
        {"selected", schema::string_type("Id of the chapter the person is looking at.", 2, 24), false},
        {"unsaved_changes",
            schema::boolean_type("True when there are edits that were not exported or saved to a chapter file."),
            true},
        {"problems",
            schema::array_type(schema::object_type({
                                   {"chapter", chapter_id_type(), true},
                                   {"field", schema::enum_type({"name", "start", "end"}, "What has to change."), true},
                                   {"message", schema::string_type("What is wrong.", 0, 1024), true},
                               }),
                maximum_chapters,
                "What stops an export. Empty when the chapters are fine."),
            true},
        {"output", output_schema(), false},
        {"export", window_export_schema(), true},
        {"frames_allowed",
            schema::boolean_type("False when the person turned frames off, so get_frames returns none."),
            true},
        {"changed",
            schema::boolean_type("With wait_seconds: whether the chapters changed after since_revision."),
            false},
    });
}

[[nodiscard]] auto shown_properties() -> std::vector<schema::Property> {
    return {
        {"revision", revision_type("The revision after this call. Use it as the next base_revision."), true},
        {"shown",
            schema::boolean_type("True when the window had this change on the screen before this reply. False when the "
                                 "window is hidden."),
            true},
        {"shown_after_ms", schema::integer_type("How long that took, in milliseconds.", 0, largest_count), false},
    };
}

// ---- Translation --------------------------------------------------------------------------------------------

[[nodiscard]] auto choice_from(const Json& arguments) -> live::WindowChoice {
    auto choice = live::WindowChoice {.window = arguments.value("window", std::string {})};
    if (arguments.contains("source")) {
        choice.source = parse_local_path(arguments["source"]);
    }
    return choice;
}

// Finds the window, asks it, and lets the person see that this agent is here.
struct Asked {
    std::optional<live::OpenWindow> window;
    std::optional<Json> data;
    std::optional<ToolOutcome> failure;
};

[[nodiscard]] auto ask_window(const ToolContext& context,
    const Json& arguments,
    const std::string_view method,
    Json parameters,
    const std::stop_token stop_token) -> Asked {
    live::FoundWindow found = context.windows->find(choice_from(arguments), stop_token);
    if (!found.window.has_value()) {
        return Asked {.failure = window_failure(found.failure)};
    }
    context.windows->attend(found.window->endpoint);
    live::Answer answer = context.windows->ask(found.window->endpoint, method, std::move(parameters), stop_token);
    // These answers hold every change the agent does not know of. The others only name the revision.
    if (answer.ok() && (method == "state" || method == "wait" || method == "edit" || method == "undo")) {
        context.windows->shown_to_agent(found.window->id(), (*answer.data)["revision"]);
    }
    if (!answer.ok()) {
        if (answer.failure.details.is_object()) {
            context.windows->shown_to_agent(found.window->id(), answer.failure.details.value("revision", Json {}));
        }
        return Asked {.window = std::move(found.window), .failure = window_failure(answer.failure)};
    }
    return Asked {.window = std::move(found.window), .data = std::move(answer.data)};
}

[[nodiscard]] auto edit_operation_schema() -> Json {
    const Json time = schema::string_type("Time as HH:MM:SS.mmm.", 1, 32);
    const Json name = schema::string_type("Chapter name.", 1, 1024);
    const Json chapter = schema::object_type({{"name", name, true},
        {"start", time, true},
        {"end", time, true},
        {"output_name", schema::string_type("Clip name, when it should differ.", 1, 1024), false}});
    return schema::one_of(
        {
            schema::object_type(
                {{"op", schema::const_type("rename"), true}, {"id", chapter_id_type(), true}, {"name", name, true}},
                "Rename a chapter."),
            schema::object_type({{"op", schema::const_type("move"), true},
                                    {"id", chapter_id_type(), true},
                                    {"start", time, false},
                                    {"end", time, false}},
                "Move the start, the end or both. A neighbour that shares the cut moves with it."),
            schema::object_type({{"op", schema::const_type("split"), true}, {"at", time, true}, {"name", name, false}},
                "Split the chapter at this time. name is for the second half."),
            schema::object_type({{"op", schema::const_type("remove"), true}, {"id", chapter_id_type(), true}},
                "Remove a chapter. That part of the video is then not exported."),
            schema::object_type({{"op", schema::const_type("add"), true},
                                    {"name", name, true},
                                    {"start", time, true},
                                    {"end", time, true}},
                "Add a chapter where there is a gap."),
            schema::object_type(
                {{"op", schema::const_type("replace"), true},
                    {"chapters", schema::array_type(chapter, maximum_chapters, "All chapters, in order.", 1), true}},
                "Replace the whole list."),
        },
        "One change.");
}

// ---- Frames -------------------------------------------------------------------------------------------------

[[nodiscard]] auto base64(const std::string_view bytes) -> std::string {
    constexpr auto letters = std::string_view {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"};
    auto result = std::string {};
    result.reserve((bytes.size() + 2) / 3 * 4);
    for (auto index = size_t {0}; index < bytes.size(); index += 3) {
        const auto at = [&bytes, index](const size_t offset) -> u32 {
            return index + offset < bytes.size() ? static_cast<unsigned char>(bytes[index + offset]) : 0U;
        };
        const u32 group = (at(0) << 16U) | (at(1) << 8U) | at(2);
        result.push_back(letters[(group >> 18U) & 63U]);
        result.push_back(letters[(group >> 12U) & 63U]);
        result.push_back(index + 1 < bytes.size() ? letters[(group >> 6U) & 63U] : '=');
        result.push_back(index + 2 < bytes.size() ? letters[group & 63U] : '=');
    }
    return result;
}

// The person's choice in the app also counts while no window is open.
[[nodiscard]] auto frames_allowed(const ToolContext& context, const BaseSettings& base) -> bool {
    auto options = context.config_options;
    options.explicit_path.reset();
    const SettingsResolution app = resolve_settings(SettingsResolutionRequest {
        .executable_path = context.executable_path,
        .use_gui_config = true,
        .config_options = options,
    });
    const bool app_allows =
        !app.ok() || !app.loaded.loaded_gui_settings || app.loaded.export_settings.agents_see_frames;
    return base.settings.agents_see_frames && app_allows;
}

[[nodiscard]] auto run_get_frames(
    const ToolContext& context, const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
    const BaseSettings base = load_base_settings(context);
    auto request = live::FramesRequest {
        .choice = choice_from(arguments),
        .at = arguments.value("at", std::vector<std::string> {}),
        .width = arguments.value("width", live::default_frame_width),
        .allowed = frames_allowed(context, base),
        .ffmpeg = path_from_utf8(base.settings.ffmpeg_path),
        .executor = context.process_executor,
    };
    for (const Json& cut : arguments.value("cuts", Json::array())) {
        request.cuts.push_back(live::CutChoice {
            .chapter = cut["chapter"].get<std::string>(), .edge = cut.value("edge", std::string {"start"})});
    }
    if (arguments.contains("source")) {
        const PathArgument given = existing_file_argument(arguments["source"], "source");
        if (given.failure.has_value()) {
            return *given.failure;
        }
        request.choice.source = given.path;
    }
    const live::FramesResult result = live::read_frames(*context.windows, request, stop_token);
    if (result.failure.has_value()) {
        return window_failure(*result.failure);
    }
    auto outcome = tool_success(Json {{"source", path_to_utf8(result.source)}}, result.warnings);
    auto frames = Json::array();
    for (const live::Frame& frame : result.frames) {
        outcome.images.push_back(ToolImage {.mime_type = "image/jpeg", .base64 = base64(frame.jpeg)});
        frames.push_back(Json {{"image", outcome.images.size()},
            {"time", format_millisecond_timecode(frame.time_ms)},
            {"shows", frame.shows}});
    }
    outcome.data["frames"] = std::move(frames);
    return outcome;
}

[[nodiscard]] auto run_open(
    const ToolContext& context, const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
    const PathArgument given = existing_file_argument(arguments["source"], "source");
    if (given.failure.has_value()) {
        return *given.failure;
    }
    const live::OpenResult result = live::open_video(*context.windows,
        live::OpenRequest {
            .source = *given.path, .window = arguments.value("window", std::string {}), .find_app = context.find_app},
        stop_token);
    if (!result.window.has_value()) {
        return window_failure(result.failure);
    }
    context.windows->attend(result.window->endpoint);
    Json data = live::describe_window(result.window->state);
    context.windows->shown_to_agent(result.window->id(), data["revision"]);
    data["started_app"] = result.started_app;
    return tool_success(
        std::move(data), result.warning.empty() ? std::vector<std::string> {} : std::vector {result.warning});
}

} // namespace

// ---- Shared -------------------------------------------------------------------------------------------------

auto agent_display_name(const std::string& client) -> std::string {
    const std::string name = client.substr(0, client.find(' '));
    constexpr auto known = std::array<std::pair<std::string_view, std::string_view>, 6> {{
        {"claude-code", "Claude Code"},
        {"claude-ai", "Claude"},
        {"codex-mcp-client", "Codex"},
        {"cursor-vscode", "Cursor"},
        {"gemini-cli-mcp-client", "Gemini"},
        {"mcp-inspector", "MCP Inspector"},
    }};
    for (const auto& [id, title] : known) {
        if (name == id) {
            return std::string {title};
        }
    }
    auto result = std::string {};
    auto starts_word = true;
    for (const char letter : name) {
        const bool separator = letter == '-' || letter == '_';
        const auto code = static_cast<unsigned char>(letter);
        result.push_back(separator ? ' ' : starts_word ? static_cast<char>(std::toupper(code)) : letter);
        starts_word = separator;
    }
    return result.empty() ? "An agent" : result;
}

auto window_failure(const live::Failure& failure) -> ToolOutcome {
    return tool_failure(failure.code, failure.message, failure.retryable, live::hint_for(failure), failure.details);
}

auto open_windows_schema() -> Json {
    return schema::array_type(schema::object_type({
                                  {"window", schema::string_type("Id of the window.", 1, 24), true},
                                  {"source", schema::string_type("The open video.", 1, maximum_path_characters), false},
                              }),
        maximum_windows_listed,
        "VidChopper windows the person has open. When one shows the video you work on, work in it with get_window and "
        "edit_chapters.");
}

auto open_windows_json(const ToolContext& context, const std::stop_token stop_token) -> Json {
    auto listed = Json::array();
    if (!context.windows) {
        return listed;
    }
    for (const live::OpenWindow& window : context.windows->windows(stop_token)) {
        if (listed.size() >= maximum_windows_listed) {
            break;
        }
        auto entry = Json {{"window", window.id()}};
        if (const std::optional<Path> source = window.source(); source.has_value()) {
            entry["source"] = path_to_utf8(*source);
        }
        listed.push_back(std::move(entry));
    }
    return listed;
}

auto resolve_window_chapters(const ToolContext& context,
    const Json& source,
    Json& chapter_source,
    std::vector<std::string>& warnings,
    const std::stop_token stop_token) -> std::optional<ToolOutcome> {
    if (chapter_source.value("kind", std::string {}) != "window") {
        return std::nullopt;
    }
    if (!context.windows) {
        return window_failure(live::no_window_failure());
    }
    const live::FoundWindow found =
        context.windows->find(live::WindowChoice {.source = parse_local_path(source)}, stop_token);
    if (!found.window.has_value()) {
        return window_failure(found.failure);
    }
    auto chapters = Json::array();
    for (const ChapterSegment& chapter : found.window->chapters()) {
        chapters.push_back(chapter_json(chapter));
    }
    chapter_source = Json {{"kind", "inline"}, {"chapters", std::move(chapters)}};
    if (std::string changed = context.windows->changed_since_shown(*found.window, stop_token); !changed.empty()) {
        warnings.push_back(std::move(changed));
        context.windows->shown_to_agent(found.window->id(), found.window->state["revision"]);
    }
    return std::nullopt;
}

auto note_chapters_saved(
    const ToolContext& context, const std::vector<ChapterSegment>& chapters, const std::stop_token stop_token) -> void {
    if (!context.windows) {
        return;
    }
    for (const live::OpenWindow& window : context.windows->windows(stop_token)) {
        if (window.source().has_value() && window.chapters() == chapters) {
            static_cast<void>(context.windows->ask(
                window.endpoint, "mark_saved", Json {{"revision", window.state["revision"]}}, stop_token));
        }
    }
}

// ---- Tools --------------------------------------------------------------------------------------------------

auto make_get_window_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    return ToolDefinition {
        .name = "get_window",
        .description =
            "Read the VidChopper window the person has open: the video, the chapters with their ids and whether the "
            "person edited them, the revision to edit from, what is selected, problems, output settings and the state of its export. Pass wait_seconds "
            "with since_revision to wait until the person changes something. Errors: NO_WINDOW (none is open), "
            "SEVERAL_WINDOWS (pass window), AGENTS_STOPPED (the person does not want agents in it now). "
            "Example arguments: {}",
        .input_schema = schema::object_type(
            {
                window_property(),
                {"source", path_property_schema("Choose the window that has this video open."), false},
                {"since_revision", revision_type("The revision you last read, for waiting."), false},
                {"wait_seconds",
                    schema::integer_type(
                        "Wait up to this long for a change after since_revision.", 0, maximum_wait_seconds),
                    false},
            },
            "No arguments are required when one window is open."),
        .data_schema = window_data_schema(),
        .annotations = ToolAnnotations {.title = "Read the open window", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const bool waits = arguments.contains("since_revision") && arguments.value("wait_seconds", 0) > 0;
            const Json parameters = waits ? Json {{"revision", arguments["since_revision"]},
                                                {"seconds", (std::min)(arguments["wait_seconds"].get<i64>(), i64 {15})}}
                                          : Json::object();
            const auto deadline =
                std::chrono::steady_clock::now() + std::chrono::seconds {arguments.value("wait_seconds", i64 {0})};
            while (true) {
                const Asked asked = ask_window(*context, arguments, waits ? "wait" : "state", parameters, stop_token);
                if (asked.failure.has_value()) {
                    return *asked.failure;
                }
                if (!waits || asked.data->value("changed", false) || stop_token.stop_requested()
                    || std::chrono::steady_clock::now() >= deadline) {
                    return tool_success(live::describe_window(*asked.data));
                }
            }
        },
    };
}

auto make_open_in_window_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    Json data = window_data_schema();
    data["properties"]["started_app"] = schema::boolean_type("True when the desktop app was started for this.");
    data["required"].push_back("started_app");
    return ToolDefinition {
        .name = "open_in_window",
        .description =
            "Open a video in the VidChopper window, starting the desktop app when it is not running, so the person can "
            "watch the edits. Use it when the person wants to see the work. It does not take the keyboard from them. "
            "When the video is open already, that window is used as it is. Errors: UNSAVED_CHANGES (the window holds "
            "another video with edits that were not saved), EXPORTING, PROBE_FAILED. "
            "Example arguments: {\"source\":\"/Users/me/Videos/event.mp4\"}",
        .input_schema = schema::object_type(
            {
                {"source", path_property_schema("Absolute path of the local video."), true},
                window_property(),
            },
            "Example: {\"source\":\"/Users/me/Videos/event.mp4\"}"),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Open in the window", .read_only = false, .idempotent = true},
        .handler = [context = std::move(context)](const Json& arguments, const std::stop_token stop_token)
            -> ToolOutcome { return run_open(*context, arguments, stop_token); },
    };
}

auto make_edit_chapters_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto properties = std::vector<schema::Property> {
        {"applied", schema::boolean_type("False when the chapters already were like this."), true},
        {"changed", live_chapters_schema("The chapters this edit changed or added, as they are now."), true},
        {"removed", schema::array_type(chapter_id_type(), maximum_chapters, "Ids that are gone."), true},
        {"chapter_count", schema::integer_type("Chapters after the edit.", 1, 1000), true},
        {"changes_by_others",
            schema::array_type(schema::object_type({
                                   {"revision", revision_type("The revision after the change."), true},
                                   {"by", schema::string_type("person, or the name of an agent.", 0, 256), true},
                                   {"change", schema::string_type("What was changed.", 0, 256), true},
                               }),
                1000,
                "Changes to other chapters since base_revision that you have not seen. Keep them."),
            false},
    };
    for (schema::Property& property : shown_properties()) {
        properties.push_back(std::move(property));
    }
    return ToolDefinition {
        .name = "edit_chapters",
        .description =
            "Change chapters in the open VidChopper window. The person sees it at once and can undo it with one step. "
            "All operations apply together or none do, so send related changes in one call. base_revision is the "
            "revision from get_window or from your last edit. If the person changed a chapter you touch after that, the "
            "answer is EDIT_CONFLICT and nothing changes: the details hold the newest chapters and revision, so keep "
            "what the person did and decide again. The reply comes when the change is on their screen, so do not "
            "read the window again to check. No file is changed. Operations: rename, move, split, remove, add, replace. "
            "Example arguments: {\"base_revision\":\"k3f9a-12\",\"label\":\"Name the chapters\",\"operations\":[{\"op\":\"rename\","
            "\"id\":\"c1\",\"name\":\"Intro\"},{\"op\":\"move\",\"id\":\"c2\",\"start\":\"00:01:12.000\"}]}",
        .input_schema = schema::object_type(
            {
                {"base_revision", revision_type("The revision this edit is based on."), true},
                {"operations",
                    schema::array_type(edit_operation_schema(), maximum_operations, "Applied in order.", 1),
                    true},
                {"label",
                    schema::string_type(
                        "What this does, in a few words. The person sees it, for example in Undo.", 1, 120),
                    false},
                window_property(),
                {"source", path_property_schema("Choose the window that has this video open."), false},
            },
            "Example: {\"base_revision\":\"k3f9a-12\",\"operations\":[{\"op\":\"rename\",\"id\":\"c1\",\"name\":\"Intro\"}]}"),
        .data_schema = schema::object_type(properties),
        .annotations =
            ToolAnnotations {.title = "Edit chapters", .read_only = false, .destructive = false, .idempotent = false},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            auto parameters =
                Json {{"base_revision", arguments["base_revision"]}, {"operations", arguments["operations"]}};
            if (arguments.contains("label")) {
                parameters["label"] = arguments["label"];
            }
            const Asked asked = ask_window(*context, arguments, "edit", std::move(parameters), stop_token);
            return asked.failure.has_value() ? *asked.failure : tool_success(*asked.data);
        },
    };
}

auto make_undo_edit_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto properties = std::vector<schema::Property> {
        {"undone", schema::string_type("The label of the edit that was undone.", 0, 256), true},
        {"chapters", live_chapters_schema("The chapters after it."), true},
    };
    for (schema::Property& property : shown_properties()) {
        properties.push_back(std::move(property));
    }
    return ToolDefinition {
        .name = "undo_edit",
        .description =
            "Take back your own latest edit in the open window. It works only while that edit is the latest change: "
            "after the person changed something it answers NOTHING_TO_UNDO, and you make a new edit instead. "
            "Example arguments: {}",
        .input_schema = schema::object_type(
            {
                window_property(),
                {"source", path_property_schema("Choose the window that has this video open."), false},
            },
            "No arguments are required when one window is open."),
        .data_schema = schema::object_type(properties),
        .annotations =
            ToolAnnotations {.title = "Undo my edit", .read_only = false, .destructive = false, .idempotent = false},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const Asked asked = ask_window(*context, arguments, "undo", Json::object(), stop_token);
            return asked.failure.has_value() ? *asked.failure : tool_success(*asked.data);
        },
    };
}

auto make_show_chapter_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto properties = std::vector<schema::Property> {{"selected", chapter_id_type(), true}};
    for (schema::Property& property : shown_properties()) {
        properties.push_back(std::move(property));
    }
    return ToolDefinition {
        .name = "show_chapter",
        .description =
            "Show the person one chapter in the open window: it is selected, with the frames on both sides of its start "
            "or end. Use it to point at a cut you are talking about. Edits already show what they changed. "
            "Example arguments: {\"chapter\":\"c3\",\"edge\":\"start\"}",
        .input_schema = schema::object_type(
            {
                {"chapter", chapter_id_type(), true},
                {"edge", schema::enum_type({"start", "end"}, "Which cut to show."), false},
                window_property(),
                {"source", path_property_schema("Choose the window that has this video open."), false},
            },
            "Example: {\"chapter\":\"c3\"}"),
        .data_schema = schema::object_type(properties),
        .annotations =
            ToolAnnotations {.title = "Show a chapter", .read_only = false, .destructive = false, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            auto parameters = Json {{"id", arguments["chapter"]}};
            if (arguments.contains("edge")) {
                parameters["edge"] = arguments["edge"];
            }
            const Asked asked = ask_window(*context, arguments, "select", std::move(parameters), stop_token);
            return asked.failure.has_value() ? *asked.failure : tool_success(*asked.data);
        },
    };
}

auto make_set_window_output_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto properties = std::vector<schema::Property> {{"output", output_schema(), true}};
    for (schema::Property& property : shown_properties()) {
        properties.push_back(std::move(property));
    }
    return ToolDefinition {
        .name = "set_window_output",
        .description =
            "Choose where the open window saves its clips and how it makes them. The person sees the new values. They "
            "count for this window until it closes, and the person's own settings stay as they are. "
            "Example arguments: {\"directory\":\"/Users/me/Videos/event clips\",\"container\":\"mp4\"}",
        .input_schema = schema::object_type(
            {
                {"directory", path_property_schema("Absolute path of the folder for the clips."), false},
                {"container", schema::enum_type({"source", "mp4", "mkv"}, "File type of the clips."), false},
                {"audio", schema::enum_type({"copy", "aac"}, "Keep the audio, or encode it as AAC."), false},
                {"encoder",
                    schema::enum_type({"auto", "x264", "hevc_nvenc", "hevc_videotoolbox"}, "Video encoder."),
                    false},
                {"crf", schema::integer_type("x264 quality, 0 (best) to 51.", 0, 51), false},
                {"cq", schema::integer_type("HEVC NVENC quality, 0 to 51.", 0, 51), false},
                {"preset", schema::string_type("Encoder preset, such as slow or p5.", 1, 32), false},
                {"threads", schema::integer_type("FFmpeg threads; 0 is automatic.", 0, 64), false},
                window_property(),
                {"source", path_property_schema("Choose the window that has this video open."), false},
            },
            "Pass only what should change."),
        .data_schema = schema::object_type(properties),
        .annotations =
            ToolAnnotations {.title = "Set the output", .read_only = false, .destructive = false, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            auto changes = Json::object();
            for (const auto& [name, value] : arguments.items()) {
                if (name != "window" && name != "source") {
                    changes[name] = value;
                }
            }
            if (changes.empty()) {
                return tool_failure(error_code::invalid_argument, "Pass at least one setting to change.", true);
            }
            if (changes.contains("directory")) {
                const PathArgument directory = path_argument(changes["directory"], "directory");
                if (directory.failure.has_value()) {
                    return *directory.failure;
                }
            }
            const Asked asked = ask_window(*context, arguments, "output", std::move(changes), stop_token);
            return asked.failure.has_value() ? *asked.failure : tool_success(*asked.data);
        },
    };
}

auto make_get_frames_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    return ToolDefinition {
        .name = "get_frames",
        .description =
            "Look at pictures from the video. cuts returns the last frame before and the first frame after a cut in the "
            "open window, which shows whether the cut is in the right place. at returns the frame at each time, also for "
            "a video that is not open (pass source). At most 12 frames per call; a cut takes two. Look at the cuts you "
            "are unsure about, not at all of them. Errors: FRAMES_OFF (the person turned this off). "
            "Example arguments: {\"cuts\":[{\"chapter\":\"c2\",\"edge\":\"start\"}]}",
        .input_schema = schema::object_type(
            {
                {"cuts",
                    schema::array_type(schema::object_type({
                                           {"chapter", chapter_id_type(), true},
                                           {"edge", schema::enum_type({"start", "end"}, "Default start."), false},
                                       }),
                        live::maximum_frames / 2,
                        "Cuts of the open window.",
                        1),
                    false},
                {"at",
                    schema::array_type(schema::string_type("Time as HH:MM:SS.mmm.", 1, 32),
                        live::maximum_frames,
                        "Times in the video.",
                        1),
                    false},
                {"source", path_property_schema("The video. Not needed when one window is open."), false},
                {"width", schema::integer_type("Picture width in pixels. Default 480.", 160, 960), false},
                window_property(),
            },
            "Pass cuts, at or both. Example: {\"at\":[\"00:01:12.000\"]}"),
        .data_schema = schema::object_type({
            {"source", schema::string_type("The video.", 1, maximum_path_characters), true},
            {"frames",
                schema::array_type(
                    schema::object_type({
                        {"image", schema::integer_type("Which of the images it is, from 1.", 1, 12), true},
                        {"time", schema::string_type("Time of the frame.", 1, 32), true},
                        {"shows", schema::string_type("What it is.", 1, 256), true},
                    }),
                    live::maximum_frames,
                    "The images that follow, in order."),
                true},
        }),
        .annotations = ToolAnnotations {.title = "Look at frames", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](const Json& arguments, const std::stop_token stop_token)
            -> ToolOutcome { return run_get_frames(*context, arguments, stop_token); },
    };
}

auto register_window_tools(ToolRegistry& registry, const std::shared_ptr<ToolContext>& context) -> void {
    if (!context->windows) {
        context->windows =
            std::make_shared<live::LiveClient>(live::Caller {.id = "mcp-" + random_hex(8), .name = "An agent"});
    }
    if (!context->window_runs) {
        context->window_runs = std::make_shared<WindowRuns>(context->windows,
            context->process_executor,
            [weak = std::weak_ptr<ToolContext> {context}]() -> std::optional<Path> {
                const std::shared_ptr<ToolContext> locked = weak.lock();
                if (!locked) {
                    return std::nullopt;
                }
                const ExportSettings settings = load_base_settings(*locked).settings;
                const ToolDiscoveryResult tools =
                    discover_media_tools(path_from_utf8(settings.ffmpeg_path), path_from_utf8(settings.ffprobe_path));
                return tools.ffprobe.ok() ? std::optional<Path> {tools.ffprobe.selected_path} : std::nullopt;
            });
    }
    registry.add(make_get_window_tool(context));
    registry.add(make_open_in_window_tool(context));
    registry.add(make_edit_chapters_tool(context));
    registry.add(make_undo_edit_tool(context));
    registry.add(make_show_chapter_tool(context));
    registry.add(make_set_window_output_tool(context));
    registry.add(make_get_frames_tool(context));
}

} // namespace vidchopper::mcp
