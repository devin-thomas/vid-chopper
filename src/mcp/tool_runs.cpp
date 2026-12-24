#include "core/encoder_model.hpp"
#include "core/path_utils.hpp"
#include "live/planned_settings.hpp"
#include "mcp/inspection_tools.hpp"
#include "mcp/plan_store.hpp"
#include "mcp/request_arguments.hpp"
#include "mcp/run_json.hpp"
#include "mcp/run_registry.hpp"
#include "mcp/run_tools.hpp"
#include "mcp/window_runs.hpp"
#include "mcp/window_tools.hpp"
#include "services/encoder_capability.hpp"
#include "services/tool_discovery.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace vidchopper::mcp {

namespace {

constexpr auto maximum_listed_artifacts = maximum_listed_segments;
constexpr auto default_list_limit = size_t {20};
constexpr auto maximum_list_limit = size_t {50};
constexpr auto default_segment_limit = size_t {200};
constexpr auto largest_count = i64 {9007199254740991};
// The longest get_export_status may wait. MCP clients time out a request that is pending too long (the TypeScript
// SDK defaults to 60 seconds), so a wait must end well inside that and the client then asks again.
constexpr auto maximum_wait_seconds = i64 {30};

[[nodiscard]] auto run_id_property() -> schema::Property {
    return schema::Property {.name = "run_id",
        .definition = schema::string_type("The run_id returned by start_export.", 1, 64),
        .required = true};
}

[[nodiscard]] auto run_not_found_failure(const std::string_view run_id) -> ToolOutcome {
    return tool_failure(error_code::run_not_found,
        std::format("This server has no export run with the id '{}'.", run_id.substr(0, 80)),
        false,
        "Call list_export_jobs to see this server's runs. Runs belong to one server session: after a restart, check "
        "old output with verify_outputs and the manifest_path of its manifest.");
}

// A run is followed the same way wherever it runs: in this server, or in the open window.
[[nodiscard]] auto status_of(const ToolContext& context,
    const std::string& run_id,
    const std::stop_token stop_token) -> std::optional<RunStatus> {
    return WindowRuns::owns(run_id) && context.window_runs ? context.window_runs->status(run_id, stop_token)
                                                           : context.runs->status(run_id);
}

[[nodiscard]] auto policy_for(const ToolContext& context) -> Json {
    return policy_json(load_base_settings(context));
}

// Discovers FFmpeg once per distinct tool pair (with the real process runner only: a fake executor stands in for
// the tools) and tests each hardware encoder a job asks for by name. Auto resolves to x264 in this server version.
// A named hardware encoder that cannot encode on this machine fails the start visibly instead of changing backend.
[[nodiscard]] auto check_tools_and_encoders(const ToolContext& context,
    const std::vector<ResolvedExportJob>& jobs,
    const std::stop_token stop_token) -> std::optional<ToolOutcome> {
    auto checked = std::set<std::string> {};
    const bool real_tools = is_default_process_executor(context.process_executor);
    for (const ResolvedExportJob& job : jobs) {
        const auto key = std::format("{}|{}|{}",
            job.settings.ffmpeg_path,
            job.settings.ffprobe_path,
            encoder_kind_name(job.settings.encoder_kind));
        if (!checked.insert(key).second) {
            continue;
        }
        auto settings = job.settings;
        if (real_tools) {
            const ToolDiscoveryResult tools = discover_media_tools(path_from_utf8(settings.ffmpeg_path),
                path_from_utf8(settings.ffprobe_path),
                ToolDiscoveryOptions {.executor = context.process_executor});
            if (!tools.ok()) {
                return tool_failure(error_code::tool_unavailable,
                    "ffmpeg or ffprobe is not usable: " + tools.failure_reason.substr(0, 600),
                    false,
                    "Install FFmpeg 6.1 to 9.x or call get_capabilities for details.");
            }
            settings.ffmpeg_path = path_to_utf8(tools.ffmpeg.selected_path);
        }
        const EncoderKind requested = job.settings.encoder_kind;
        if (requested == EncoderKind::X264 || requested == EncoderKind::Auto) {
            continue;
        }
        const EncoderCapabilityResult capability = EncoderCapabilityService {context.process_executor}.test(settings,
            requested,
            EncoderEnvironment {.platform = current_encoder_platform()},
            EncoderCapabilityOptions {.stop_token = stop_token});
        if (!capability.ok()) {
            return tool_failure(error_code::encoder_unavailable,
                std::format("The {} encoder cannot encode here: {}",
                    capability.backend_display_name,
                    capability.rejection_reason.substr(0, 600)),
                false,
                "Start again with settings.encoder set to \"x264\" (or \"auto\"), or call get_capabilities with "
                "check_encoders true.");
        }
    }
    return std::nullopt;
}

[[nodiscard]] auto start_artifact_schema() -> Json {
    return schema::object_type({
        {"kind",
            schema::enum_type({"media", "job_manifest_json", "job_manifest_csv", "aggregate_json", "aggregate_csv"},
                "A clip or a manifest."),
            true},
        {"path", schema::string_type("Exact path that will be created.", 1, maximum_path_characters), true},
        {"job_index", schema::integer_type("Video position in the request.", 0, 1000), false},
    });
}

[[nodiscard]] auto start_input_schema() -> Json {
    auto properties = std::vector<schema::Property> {
        {"plan_id",
            schema::string_type("A plan_id from plan_export. It cannot be combined with any other field but "
                                "in_background.",
                1,
                128),
            false},
    };
    for (schema::Property& property : export_request_properties()) {
        properties.push_back(std::move(property));
    }
    properties.push_back(schema::Property {.name = "in_background",
        .definition = schema::boolean_type("Do not use the open window, even when it shows this video. Default false."),
        .required = false});
    return schema::object_type(properties,
        "Pass exactly one of plan_id, jobs or batch. Examples: {\"plan_id\":\"plan_0123abcd\"} or "
        "{\"jobs\":[{\"source\":\"/Users/me/Videos/event.mp4\",\"chapter_source\":{\"kind\":\"embedded\"}}]}");
}

[[nodiscard]] auto start_data_schema() -> Json {
    return schema::object_type({
        {"run_id", schema::string_type("The id to poll with get_export_status.", 1, 64), true},
        {"run", run_status_schema(), true},
        {"artifacts",
            schema::array_type(start_artifact_schema(), maximum_listed_artifacts, "Every file this run will create."),
            true},
        {"artifacts_omitted",
            schema::integer_type("Clips not listed because the response is bounded.", 0, largest_count),
            true},
        {"policy", policy_schema(), true},
        {"next_step", schema::string_type("What to do now.", 1, 1024), true},
    });
}

[[nodiscard]] auto next_step_text(const RunStatus& status) -> std::string {
    return std::format("The export runs in the background. Call get_export_status with run_id \"{}\" and "
                       "wait_seconds {}: it waits for progress and returns when something changed, so a few calls "
                       "follow the whole export. Repeat until terminal is true, then call get_export_result. Do not "
                       "start the same export again.",
        status.id,
        retry_after_seconds(status).value_or(20));
}

[[nodiscard]] auto same_chapters(const ResolvedExportJob& job, const std::vector<ChapterSegment>& chapters) -> bool {
    return std::ranges::equal(job.segments,
        chapters,
        [](const PlannedExportSegment& planned, const ChapterSegment& open) { return planned.chapter == open; });
}

// Starts the export in the window. The window exports the chapters it shows at this revision, or refuses.
[[nodiscard]] auto start_in_window(const ToolContext& context,
    const live::OpenWindow& window,
    Json output,
    const std::stop_token stop_token) -> ToolOutcome {
    auto warnings = std::vector<std::string> {};
    if (std::string changed = context.windows->changed_since_shown(window, stop_token); !changed.empty()) {
        warnings.push_back(std::move(changed));
    }
    context.windows->attend(window.endpoint);
    const live::Answer answer = context.windows->ask(window.endpoint,
        "export",
        Json {{"revision", window.state["revision"]}, {"output", std::move(output)}},
        stop_token);
    if (!answer.ok()) {
        return window_failure(answer.failure);
    }
    const RunStatus status = context.window_runs->adopt(window, *answer.data);
    auto artifacts = Json::array();
    for (const Json& clip : (*answer.data)["export"].value("clips", Json::array())) {
        artifacts.push_back(Json {{"kind", "media"}, {"path", clip.value("path", std::string {})}, {"job_index", 0}});
    }
    auto data = Json::object();
    data["run_id"] = status.id;
    data["run"] = run_status_json(status);
    data["artifacts"] = std::move(artifacts);
    data["artifacts_omitted"] = 0;
    data["policy"] = policy_for(context);
    data["next_step"] = "The export runs in the open window, where the person sees it. " + next_step_text(status);
    return tool_success(std::move(data), std::move(warnings));
}

// Starts a job as it was requested: what it does not say is as the window has it.
[[nodiscard]] auto start_request_in_window(const ToolContext& context,
    const live::OpenWindow& window,
    const Json& job,
    const std::stop_token stop_token) -> ToolOutcome {
    auto output = Json::object();
    if (job.contains("output_directory")) {
        const PathArgument directory = path_argument(job["output_directory"], "jobs[0].output_directory");
        if (directory.failure.has_value()) {
            return *directory.failure;
        }
        output["directory"] = path_to_utf8(*directory.path);
    }
    // Kept in a variable: items() only refers to the object it is called on.
    const Json settings = job.value("settings", Json::object());
    for (const auto& [name, value] : settings.items()) {
        // The window checks the length of its clips as its own settings say, and get_export_result checks them again.
        if (name != "verify") {
            output[name] = value;
        }
    }
    return start_in_window(context, window, std::move(output), stop_token);
}

struct WindowMatch {
    // The window to export in: it shows this one video with exactly these chapters.
    std::optional<live::OpenWindow> window;
    // A window shows the video with other chapters.
    bool other_chapters {false};
};

[[nodiscard]] auto match_window(const ToolContext& context,
    const std::vector<ResolvedExportJob>& jobs,
    const std::stop_token stop_token) -> WindowMatch {
    auto match = WindowMatch {};
    if (!context.windows || !context.window_runs || jobs.size() != 1) {
        return match;
    }
    for (live::OpenWindow& window : context.windows->windows(stop_token)) {
        if (!window.shows(jobs.front().metadata.source_path)) {
            continue;
        }
        if (same_chapters(jobs.front(), window.chapters())) {
            match.window = std::move(window);
            return match;
        }
        match.other_chapters = true;
    }
    return match;
}

// An export the person does not expect: they look at other chapters of this video.
[[nodiscard]] auto window_differs_failure() -> ToolOutcome {
    return tool_failure(error_code::window_differs,
        "The open window shows this video with other chapters, so the person would get clips they do not see there. "
        "Nothing was created.",
        true,
        "To export what the person sees, which includes what they changed, use chapter_source "
        "{\"kind\":\"window\"}. Only when they want this other list too, start again with in_background true.");
}

[[nodiscard]] auto run_start(
    const ToolContext& context, const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
    RunRegistry& runs = *context.runs;
    auto submission = RunSubmission {};
    auto warnings = std::vector<std::string> {};
    const bool in_background = arguments.value("in_background", false);

    if (arguments.contains("plan_id")) {
        for (const char* const other :
            {"jobs", "batch", "aggregate_json_path", "aggregate_csv_path", "stop_on_first_error"}) {
            if (arguments.contains(other)) {
                return tool_failure(error_code::invalid_argument,
                    std::format("plan_id cannot be combined with '{}'.", other),
                    true,
                    "Start from the plan as it is, or plan again with the changes you want.");
            }
        }
        const auto plan_id = arguments["plan_id"].get<std::string>();
        const std::shared_ptr<const StoredPlan> plan = context.plans->find(plan_id);
        if (!plan) {
            return tool_failure(error_code::plan_not_found,
                "No plan with this id exists on this server. A plan is kept only while the server runs and only the "
                "newest 16 are kept.",
                true,
                "Call plan_export again, or pass jobs directly to start_export.");
        }
        const std::vector<PlanChange> changes = inspect_plan_changes(*plan, false);
        if (!changes.empty()) {
            auto listed = Json::array();
            auto inputs_changed = false;
            for (const PlanChange& change : changes) {
                listed.push_back(change.text);
                inputs_changed = inputs_changed || change.kind == PlanChangeKind::Source
                    || change.kind == PlanChangeKind::ChapterFile;
            }
            return tool_failure(inputs_changed ? error_code::source_changed : error_code::plan_stale,
                std::format("The plan is out of date: {}", changes.front().text),
                true,
                "Call plan_export again and start from the new plan_id. Nothing was created.",
                Json {{"changes", std::move(listed)}});
        }
        if (!in_background && !plan->aggregate_json_path.has_value() && !plan->aggregate_csv_path.has_value()) {
            const WindowMatch match = match_window(context, plan->resolution.jobs, stop_token);
            if (match.window.has_value()) {
                const ResolvedExportJob& job = plan->resolution.jobs.front();
                auto settings = ExportSettings {job.settings};
                // The plan names the encoder. The window's own choice for Auto can be another one.
                settings.encoder_kind = job.encoder.kind;
                return start_in_window(context,
                    *match.window,
                    Json {{"directory", path_to_utf8(job.output_directory)},
                        {"planned", live::planned_settings_json(settings)}},
                    stop_token);
            }
            if (match.other_chapters && plan->from_window) {
                return tool_failure(error_code::plan_stale,
                    "The chapters in the window changed since the plan was made.",
                    true,
                    "Call get_window to see what changed, then plan_export again. Nothing was created.");
            }
            if (match.other_chapters) {
                return window_differs_failure();
            }
        }
        submission.jobs = plan->resolution.jobs;
        submission.identities = plan->resolution.identities;
        submission.aggregate_json_path = plan->aggregate_json_path;
        submission.aggregate_csv_path = plan->aggregate_csv_path;
        submission.plan_id = plan_id;
    } else {
        const bool one_plain_job = arguments.contains("jobs") && arguments["jobs"].size() == 1
            && !arguments.contains("aggregate_json_path") && !arguments.contains("aggregate_csv_path");
        // What the window shows needs no plan of this server: the window has its own folder and settings.
        if (one_plain_job && !in_background && context.window_runs
            && arguments["jobs"][0]["chapter_source"]["kind"] == "window") {
            const live::FoundWindow found = context.windows->find(
                live::WindowChoice {.source = parse_local_path(arguments["jobs"][0]["source"])}, stop_token);
            return found.window.has_value()
                ? start_request_in_window(context, *found.window, arguments["jobs"][0], stop_token)
                : window_failure(found.failure);
        }
        PlanningOutcome outcome = plan_request(context, arguments, stop_token);
        if (outcome.failure.has_value()) {
            return *outcome.failure;
        }
        PlannedRequest& planned = *outcome.planned;
        submission.jobs = std::move(planned.resolution.jobs);
        submission.identities = std::move(planned.resolution.identities);
        submission.aggregate_json_path = planned.aggregate_json_path;
        submission.aggregate_csv_path = planned.aggregate_csv_path;
        warnings = std::move(planned.warnings);
        if (one_plain_job && !in_background) {
            const WindowMatch match = match_window(context, submission.jobs, stop_token);
            if (match.window.has_value()) {
                return start_request_in_window(context, *match.window, arguments["jobs"][0], stop_token);
            }
            if (match.other_chapters) {
                return window_differs_failure();
            }
        }
    }

    if (std::optional<ToolOutcome> unusable = check_tools_and_encoders(context, submission.jobs, stop_token);
        unusable.has_value()) {
        return *unusable;
    }
    if (stop_token.stop_requested()) {
        return tool_failure(error_code::cancelled, "The call was cancelled before the export started.", true);
    }

    const SubmitOutcome submitted = runs.submit(std::move(submission));
    if (!submitted.accepted) {
        const ToolFailure& failure = submitted.failure;
        return tool_failure(failure.code, failure.message, failure.retryable, failure.hint, failure.details);
    }

    const std::optional<RunResult> started = runs.result(submitted.run_id, 0, maximum_listed_artifacts);
    if (!started.has_value()) {
        return tool_failure(error_code::internal_error, "The run was accepted but cannot be read back.", false);
    }
    auto artifacts = Json::array();
    for (const SegmentRecord& segment : started->segments) {
        artifacts.push_back(Json {
            {"kind", "media"}, {"path", path_to_utf8(segment.output_path)}, {"job_index", segment.request_job_index}});
    }
    for (const ArtifactRecord& artifact : started->artifacts) {
        if (artifacts.size() >= maximum_listed_artifacts) {
            break;
        }
        auto entry = Json {{"kind", artifact.kind}, {"path", path_to_utf8(artifact.path)}};
        if (artifact.job_index.has_value()) {
            entry["job_index"] = *artifact.job_index;
        }
        artifacts.push_back(std::move(entry));
    }
    const size_t artifacts_total = started->segments_total + started->artifacts.size();

    auto data = Json::object();
    data["run_id"] = started->status.id;
    data["run"] = run_status_json(started->status);
    data["artifacts_omitted"] = artifacts_total - artifacts.size();
    data["artifacts"] = std::move(artifacts);
    data["policy"] = policy_for(context);
    data["next_step"] = next_step_text(started->status);
    return tool_success(std::move(data), std::move(warnings));
}

[[nodiscard]] auto capacity_schema() -> Json {
    return schema::object_type({
        {"concurrent_limit", schema::integer_type("Exports that run at once.", 1, 1000), true},
        {"running", schema::integer_type("Exports running now.", 0, 1000), true},
        {"waiting_limit", schema::integer_type("Exports that may wait for a slot.", 0, 100000), true},
        {"waiting", schema::integer_type("Exports waiting now.", 0, 100000), true},
        {"retained_limit", schema::integer_type("Exports this server keeps, finished or not.", 1, 100000), true},
        {"retained", schema::integer_type("Exports kept now.", 0, 100000), true},
    });
}

[[nodiscard]] auto capacity_json(const RunRegistry& runs) -> Json {
    const RunRegistry::Occupancy occupancy = runs.occupancy();
    return Json {{"concurrent_limit", runs.limits().active},
        {"running", occupancy.running},
        {"waiting_limit", runs.limits().waiting},
        {"waiting", occupancy.waiting},
        {"retained_limit", runs.limits().retained},
        {"retained", occupancy.retained}};
}

} // namespace

auto make_start_export_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    return ToolDefinition {
        .name = "start_export",
        .description =
            "Start cutting videos into chapter clips in the background and return at once with a run_id. Pass plan_id "
            "from plan_export, or pass jobs or batch exactly as for plan_export. Nothing is overwritten or deleted: "
            "every clip and manifest is a new file. When the open VidChopper window shows this one video with the same "
            "chapters, the export runs there and the person sees it; chapter_source {\"kind\":\"window\"} exports what the "
            "window shows. With other chapters than the window shows it fails with WINDOW_DIFFERS and creates nothing. The export keeps running after this call returns, so do not wait "
            "for it here. Next: call get_export_status with the run_id and wait_seconds 20 (it waits for progress, so "
            "do not call it back to back without wait_seconds) until terminal is true, then call get_export_result for "
            "the exact paths. A run in state queued waits for a free slot and starts by itself. Errors: OUTPUT_COLLISION (a "
            "clip, manifest or aggregate path exists or another export reserved it: choose a different "
            "output_directory unless the user named that exact folder, in which case report the paths and stop; "
            "never delete), PLAN_STALE or SOURCE_CHANGED (inputs changed since the plan: call "
            "plan_export again), PLAN_NOT_FOUND, QUEUE_FULL (try again later), ENCODER_UNAVAILABLE, "
            "TOOL_UNAVAILABLE. Do not start the same export twice. Example arguments: {\"plan_id\":\"plan_0123abcd\"}",
        .input_schema = start_input_schema(),
        .data_schema = start_data_schema(),
        .annotations =
            ToolAnnotations {.title = "Start export", .read_only = false, .destructive = false, .idempotent = false},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const bool has_plan = arguments.contains("plan_id");
            const bool has_jobs = arguments.contains("jobs");
            const bool has_batch = arguments.contains("batch");
            if (static_cast<int>(has_plan) + static_cast<int>(has_jobs) + static_cast<int>(has_batch) != 1) {
                return tool_failure(error_code::invalid_argument,
                    "Pass exactly one of plan_id, jobs or batch.",
                    true,
                    "Use plan_id after plan_export, or jobs or batch to start directly.");
            }
            return run_start(*context, arguments, stop_token);
        },
    };
}

auto make_list_export_jobs_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            {"state",
                schema::enum_type({"queued", "running", "cancelling", "succeeded", "failed", "cancelled"},
                    "Only list runs in this state."),
                false},
            {"limit",
                schema::integer_type("How many runs to return, newest first. Default 20.", 1, maximum_list_limit),
                false},
            {"cursor",
                schema::string_type("next_cursor from the previous call, to get the following page.", 1, 24),
                false},
        },
        "No arguments are required. Example: {\"state\":\"running\"}");
    auto data = schema::object_type({
        {"runs", schema::array_type(run_status_schema(), maximum_list_limit, "Runs, newest first."), true},
        {"total_matching", schema::integer_type("Runs that match the filter.", 0, 100000), true},
        {"next_cursor", schema::string_type("Pass as cursor to continue. Absent on the last page.", 1, 24), false},
        {"capacity", capacity_schema(), true},
    });
    return ToolDefinition {
        .name = "list_export_jobs",
        .description =
            "List the export runs of this server session, newest first, with their state and progress. Use it to "
            "find a run you started earlier or to see what is queued. Optional filter: state. Runs from an earlier "
            "server session do not appear. Pass next_cursor as cursor for the next page. Example arguments: {}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "List export runs", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            auto filter = std::optional<RunState> {};
            if (arguments.contains("state")) {
                filter = parse_run_state(arguments["state"].get<std::string>());
            }
            const auto limit = arguments.contains("limit") ? arguments["limit"].get<size_t>() : default_list_limit;
            const std::string cursor = arguments.value("cursor", std::string {});
            const std::optional<ListedRuns> listed = context->runs->list(filter, cursor, limit);
            if (!listed.has_value()) {
                return tool_failure(error_code::invalid_argument,
                    "The cursor is not valid.",
                    true,
                    "Use the next_cursor value exactly as returned, or leave cursor out to start from the newest run.");
            }
            auto runs = Json::array();
            auto in_window = size_t {0};
            // Exports in the window come first, and only on the first page.
            for (const RunStatus& status : cursor.empty() && context->window_runs
                    ? context->window_runs->list(stop_token)
                    : std::vector<RunStatus> {}) {
                if ((!filter.has_value() || status.state == *filter) && runs.size() < maximum_list_limit) {
                    runs.push_back(run_status_json(status));
                    ++in_window;
                }
            }
            for (const RunStatus& status : listed->runs) {
                if (runs.size() < maximum_list_limit) {
                    runs.push_back(run_status_json(status));
                }
            }
            auto data = Json::object();
            data["runs"] = std::move(runs);
            data["total_matching"] = listed->total_matching + in_window;
            if (!listed->next_cursor.empty()) {
                data["next_cursor"] = listed->next_cursor;
            }
            data["capacity"] = capacity_json(*context->runs);
            return tool_success(std::move(data));
        },
    };
}

auto make_get_export_status_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            run_id_property(),
            {"wait_seconds",
                schema::integer_type("Wait up to this many seconds for something to change (the state changes, "
                                     "progress moves by a quarter, or the run ends) before answering. "
                                     "Default 0 answers at once.",
                    0,
                    maximum_wait_seconds),
                false},
        },
        "Example: {\"run_id\":\"run_0123456789abcdef\",\"wait_seconds\":20}");
    auto data = run_status_schema();
    return ToolDefinition {
        .name = "get_export_status",
        .description =
            "Follow one export run: its state, progress percent, clips done, the clip being encoded and recent "
            "events. Always pass wait_seconds (up to 30): the call then waits until the run changes or the time is up, "
            "so a few calls follow a long export. Without wait_seconds it answers at once, and calling it again "
            "straight away only repeats the same answer. While terminal is false, call it again with wait_seconds set "
            "to the reply's retry_after_seconds; stop when terminal is true (succeeded, failed and cancelled are "
            "final) and call get_export_result. percent comes from the planned clip lengths; 100 does not mean "
            "success, state does. A queued run shows its queue_position and starts by itself. "
            "Example arguments: {\"run_id\":\"run_0123456789abcdef\",\"wait_seconds\":20}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Get export status", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const auto run_id = arguments["run_id"].get<std::string>();
            std::optional<RunStatus> status = status_of(*context, run_id, stop_token);
            if (!status.has_value()) {
                return run_not_found_failure(run_id);
            }
            const auto wait = arguments.contains("wait_seconds") ? arguments["wait_seconds"].get<i64>() : i64 {0};
            if (wait > 0 && !status->terminal) {
                status = status->in_window
                    ? context->window_runs->wait(run_id, std::chrono::seconds {wait}, stop_token)
                    : context->runs->wait_for_progress(run_id, *status, std::chrono::seconds {wait}, stop_token);
                if (!status.has_value()) {
                    return run_not_found_failure(run_id);
                }
            }
            return tool_success(run_status_json(*status));
        },
    };
}

auto make_cancel_export_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type({run_id_property()}, "Example: {\"run_id\":\"run_0123456789abcdef\"}");
    auto data = schema::object_type({
        {"run", run_status_schema(), true},
        {"cancel_accepted",
            schema::boolean_type("True when this call stopped or cancelled the run. False when it had already ended or "
                                 "was already stopping."),
            true},
        {"message", schema::string_type("What happened.", 1, 512), true},
    });
    return ToolDefinition {
        .name = "cancel_export",
        .description =
            "Stop an export run. A queued run is cancelled at once and writes nothing. A running run stops ffmpeg; "
            "it moves to cancelling and then to cancelled (poll get_export_status). Clips that were already finished "
            "stay in place; the clip being encoded is discarded. Safe to repeat: a run that already ended is "
            "returned as it is, and its true final state wins over the cancel. Only this server's runs can be "
            "cancelled. Example arguments: {\"run_id\":\"run_0123456789abcdef\"}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations =
            ToolAnnotations {.title = "Cancel export", .read_only = false, .destructive = false, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const auto run_id = arguments["run_id"].get<std::string>();
            const std::optional<CancelOutcome> cancelled = WindowRuns::owns(run_id) && context->window_runs
                ? context->window_runs->cancel(run_id, stop_token)
                : context->runs->cancel(run_id);
            if (!cancelled.has_value()) {
                return run_not_found_failure(run_id);
            }
            auto data = Json::object();
            data["run"] = run_status_json(cancelled->status);
            data["cancel_accepted"] = cancelled->changed;
            data["message"] = cancelled->message;
            return tool_success(std::move(data));
        },
    };
}

auto make_get_export_result_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            run_id_property(),
            {"segment_offset",
                schema::integer_type("Skip this many clips, for a long run. Default 0.", 0, 100000),
                false},
            {"segment_limit",
                schema::integer_type("Clips to return. Default 200, at most 600.", 1, maximum_listed_segments),
                false},
        },
        "Example: {\"run_id\":\"run_0123456789abcdef\"}");
    auto data = schema::object_type({
        {"run", run_status_schema(), true},
        {"terminal", schema::boolean_type("True when this is the final result. False means a partial snapshot."), true},
        {"outcome", schema::string_type("The result in one sentence.", 1, 1024), true},
        {"jobs",
            schema::array_type(
                run_job_schema(), maximum_listed_segments, "One entry per video, up to a listing bound."),
            true},
        {"jobs_total", schema::integer_type("Videos in the run.", 0, largest_count), true},
        {"segments",
            schema::array_type(run_segment_schema(), maximum_listed_segments, "The clips, in order, with exact paths."),
            true},
        {"segments_total", schema::integer_type("Clips in the run.", 0, largest_count), true},
        {"segment_offset", schema::integer_type("Where this page starts.", 0, largest_count), true},
        {"next_segment_offset",
            schema::integer_type(
                "Pass as segment_offset for the next page. Absent when this is the last.", 1, largest_count),
            false},
        {"manifests",
            schema::array_type(
                run_artifact_schema(), maximum_listed_segments, "The manifests the run wrote, with their exact names."),
            true},
        {"manifests_total", schema::integer_type("Manifests the run writes.", 0, largest_count), true},
        {"collisions",
            schema::array_type(collision_schema(), maximum_listed_collisions, "Paths someone else took mid-run."),
            true},
        {"errors", schema::array_type(run_error_schema(), maximum_run_errors, "What went wrong."), true},
        {"errors_omitted", schema::integer_type("Problems beyond those listed.", 0, largest_count), true},
        {"verification", verification_summary_schema(), true},
    });
    return ToolDefinition {
        .name = "get_export_result",
        .description =
            "Read the result of an export run: every clip with its exact output path and state, the manifests with "
            "their exact file names, any collisions, errors and the verification of each finished clip (the file "
            "on disk was probed again and its length compared with the plan). Call it when get_export_status shows "
            "terminal true. If the run is still going it returns a partial snapshot with terminal false. The "
            "result of a finished run never changes. state succeeded means every clip exists and matches the plan; "
            "failed and cancelled keep the clips that were finished. Never assume manifest names: read them here. "
            "Example arguments: {\"run_id\":\"run_0123456789abcdef\"}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Get export result", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const auto run_id = arguments["run_id"].get<std::string>();
            const auto offset =
                arguments.contains("segment_offset") ? arguments["segment_offset"].get<size_t>() : size_t {0};
            const auto limit =
                arguments.contains("segment_limit") ? arguments["segment_limit"].get<size_t>() : default_segment_limit;
            const std::optional<RunResult> result = WindowRuns::owns(run_id) && context->window_runs
                ? context->window_runs->result(run_id, offset, limit, stop_token)
                : context->runs->result(run_id, offset, limit);
            if (!result.has_value()) {
                return run_not_found_failure(run_id);
            }
            auto data = Json::object();
            data["run"] = run_status_json(result->status);
            data["terminal"] = result->status.terminal;
            data["outcome"] = result->status.terminal
                ? run_summary(result->status)
                : std::format("The run is still {}; this is a partial snapshot. {}",
                      run_state_name(result->status.state),
                      run_summary(result->status));
            auto jobs = Json::array();
            for (const JobRecord& job : result->jobs) {
                if (jobs.size() < maximum_listed_segments) {
                    jobs.push_back(run_job_json(job));
                }
            }
            data["jobs_total"] = result->jobs.size();
            data["jobs"] = std::move(jobs);
            auto segments = Json::array();
            for (const SegmentRecord& segment : result->segments) {
                segments.push_back(run_segment_json(segment));
            }
            data["segments"] = std::move(segments);
            data["segments_total"] = result->segments_total;
            data["segment_offset"] = result->segment_offset;
            const size_t next = result->segment_offset + result->segments.size();
            if (next < result->segments_total && !result->segments.empty()) {
                data["next_segment_offset"] = next;
            }
            auto manifests = Json::array();
            for (const ArtifactRecord& artifact : result->artifacts) {
                if (manifests.size() < maximum_listed_segments) {
                    manifests.push_back(run_artifact_json(artifact));
                }
            }
            data["manifests_total"] = result->artifacts.size();
            data["manifests"] = std::move(manifests);
            data["collisions"] = collisions_json(result->collisions);
            auto errors = Json::array();
            for (const RunErrorEntry& error : result->errors) {
                errors.push_back(run_error_json(error));
            }
            data["errors"] = std::move(errors);
            data["errors_omitted"] = result->status.error_count > result->errors.size()
                ? result->status.error_count - result->errors.size()
                : size_t {0};
            data["verification"] = verification_summary_json(result->verification);
            return tool_success(std::move(data));
        },
    };
}

auto register_run_tools(ToolRegistry& registry, const std::shared_ptr<ToolContext>& context) -> void {
    context->registry = &registry;
    if (!context->plans) {
        context->plans = std::make_shared<PlanStore>();
    }
    if (!context->runs) {
        context->runs = std::make_shared<RunRegistry>(RunLimits {}, context->process_executor);
    }
    registry.add(make_start_export_tool(context));
    registry.add(make_list_export_jobs_tool(context));
    registry.add(make_get_export_status_tool(context));
    registry.add(make_cancel_export_tool(context));
    registry.add(make_get_export_result_tool(context));
    registry.add(make_verify_outputs_tool(context));
}

auto register_all_tools(ToolRegistry& registry, const std::shared_ptr<ToolContext>& context) -> void {
    register_inspection_tools(registry, context);
    register_window_tools(registry, context);
    register_run_tools(registry, context);
}

} // namespace vidchopper::mcp
