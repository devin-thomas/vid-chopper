#include "mcp/request_arguments.hpp"

#include "mcp/window_tools.hpp"

#include "core/path_utils.hpp"
#include "mcp/plan_store.hpp"
#include "request/chapter_config.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace vidchopper::mcp {

namespace {

[[nodiscard]] auto job_schema() -> Json {
    return schema::object_type(
        {
            {"source",
                path_property_schema("Absolute path of the local video to cut. Example: /Users/me/Videos/event.mp4"),
                true},
            {"chapter_source", chapter_source_schema(), true},
            {"output_directory",
                path_property_schema(
                    "Optional absolute folder for this video's clips. It may be new. Default: a "
                    "'<video name>_chapters' folder beside the video. Example: /Users/me/Videos/event_clips"),
                false},
            {"settings", settings_overrides_schema(), false},
        },
        "One video and where its chapters come from.");
}

[[nodiscard]] auto batch_schema() -> Json {
    return schema::object_type(
        {
            {"source", path_property_schema("Absolute path of one video, or of a folder of videos."), true},
            {"chapter_files",
                path_property_schema(
                    "Absolute path of one ChapterFile, or of a folder of ChapterFiles whose names "
                    "match the videos (event.mp4 pairs with event.json). Omit when use_embedded_chapters is true."),
                false},
            {"use_embedded_chapters",
                schema::boolean_type("Use the chapters stored inside each video instead of ChapterFiles."),
                false},
            {"output_directory", path_property_schema("Optional absolute folder for the clips."), false},
            {"settings", settings_overrides_schema(), false},
        },
        "Pairs a video or a folder of videos with ChapterFiles or embedded chapters. Example: "
        "{\"source\":\"/Users/me/Videos/event.mp4\",\"chapter_files\":\"/Users/me/Videos/event.json\"}");
}

// The first characters of a name for a message, cut on a UTF-8 boundary.
[[nodiscard]] auto shortened(std::string text) -> std::string {
    constexpr auto limit = size_t {60};
    if (text.size() <= limit) {
        return text;
    }
    auto cut = limit;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0U) == 0x80U) {
        --cut;
    }
    text.resize(cut);
    return text + "...";
}

struct BuiltRequest {
    std::optional<ExportRequest> request;
    std::optional<ToolOutcome> failure;
};

[[nodiscard]] auto build_jobs(const Json& jobs, const bool stop_on_first_error) -> BuiltRequest {
    auto request = ExportRequest {};
    request.jobs.reserve(jobs.size());
    for (auto index = size_t {0}; index < jobs.size(); ++index) {
        const Json& entry = jobs[index];
        const std::string prefix = std::format("jobs[{}]", index);
        const PathArgument source = existing_file_argument(entry["source"], prefix + ".source");
        if (source.failure.has_value()) {
            return BuiltRequest {.failure = source.failure};
        }

        auto job = JobRequest {.source_path = *source.path};
        const Json& chapter_source = entry["chapter_source"];
        const auto kind = chapter_source["kind"].get<std::string>();
        if (kind == "inline") {
            job.chapter_source = InlineChapterSource {
                .document = chapter_document_json(chapter_source).dump(),
                .format = ChapterFileFormat::Json,
            };
        } else if (kind == "file") {
            const PathArgument file = existing_file_argument(chapter_source["path"], prefix + ".chapter_source.path");
            if (file.failure.has_value()) {
                return BuiltRequest {.failure = file.failure};
            }
            if (const std::optional<std::string> problem = chapter_file_problem(*file.path); problem.has_value()) {
                return BuiltRequest {
                    .failure = tool_failure(
                        error_code::invalid_chapter_source, *problem, true, "Pass a smaller regular ChapterFile.")};
            }
            job.chapter_source = FileChapterSource {.path = *file.path};
        } else {
            job.chapter_source = EmbeddedChapterSource {};
        }

        if (entry.contains("output_directory")) {
            const PathArgument directory = path_argument(entry["output_directory"], prefix + ".output_directory");
            if (directory.failure.has_value()) {
                return BuiltRequest {.failure = directory.failure};
            }
            job.output_directory = *directory.path;
        }
        if (entry.contains("settings")) {
            job.settings = settings_overrides_from_json(entry["settings"]);
        }
        job.settings.stop_on_first_error = stop_on_first_error;
        request.jobs.push_back(std::move(job));
    }
    return BuiltRequest {.request = std::move(request)};
}

[[nodiscard]] auto build_batch(const Json& batch,
    const bool stop_on_first_error,
    const RequestEnvironment& environment,
    const ResolveOptions& options) -> BuiltRequest {
    const PathArgument source = path_argument(batch["source"], "batch.source");
    if (source.failure.has_value()) {
        return BuiltRequest {.failure = source.failure};
    }
    auto error = std::error_code {};
    if (!std::filesystem::is_regular_file(*source.path, error) && !std::filesystem::is_directory(*source.path, error)) {
        return BuiltRequest {.failure = tool_failure(error_code::source_not_found,
                                 std::format("batch.source does not exist: {}", path_to_utf8(*source.path)),
                                 true,
                                 "Check the path of the video or folder of videos.")};
    }

    auto request = BatchRequest {.source_path = *source.path};
    request.use_embedded_chapters = batch.value("use_embedded_chapters", false);
    if (batch.contains("chapter_files")) {
        const PathArgument files = path_argument(batch["chapter_files"], "batch.chapter_files");
        if (files.failure.has_value()) {
            return BuiltRequest {.failure = files.failure};
        }
        request.chapter_source_path = *files.path;
    }
    if (batch.contains("output_directory")) {
        const PathArgument directory = path_argument(batch["output_directory"], "batch.output_directory");
        if (directory.failure.has_value()) {
            return BuiltRequest {.failure = directory.failure};
        }
        request.output_directory = *directory.path;
    }
    if (batch.contains("settings")) {
        request.settings = settings_overrides_from_json(batch["settings"]);
    }
    request.settings.stop_on_first_error = stop_on_first_error;

    BatchExpansion expansion = expand_batch_request(request, environment, options);
    if (!expansion.ok()) {
        return BuiltRequest {.failure = failure_from_diagnostics(expansion.diagnostics)};
    }
    for (const JobRequest& job : expansion.request.jobs) {
        if (const auto* const file = std::get_if<FileChapterSource>(&job.chapter_source); file != nullptr) {
            if (const std::optional<std::string> problem = chapter_file_problem(file->path); problem.has_value()) {
                return BuiltRequest {
                    .failure = tool_failure(
                        error_code::invalid_chapter_source, *problem, true, "Pass smaller regular ChapterFiles.")};
            }
        }
    }
    return BuiltRequest {.request = std::move(expansion.request)};
}

// A name the platform would refuse is found when the plan is made, with the clip that causes it, instead of as an
// FFmpeg failure later. Lengths are the platform's own: bytes on macOS and Linux (NAME_MAX 255, PATH_MAX 1024 or
// 4096) and UTF-16 units on Windows (255 per name, 32767 per extended path), which is what Path::native() counts.
[[nodiscard]] auto path_limit_problem(const Path& path) -> std::optional<std::string> {
    if (path.native().size() > maximum_path_characters) {
        return std::format(
            "the full path is {} long and the platform allows {}", path.native().size(), maximum_path_characters);
    }
    for (const Path& component : path) {
        if (component.native().size() > maximum_name_component_units) {
            return std::format("the name '{}' is {} long and the platform allows {} per file or folder name",
                shortened(path_to_utf8(component)),
                component.native().size(),
                maximum_name_component_units);
        }
    }
    return std::nullopt;
}

[[nodiscard]] auto output_path_failure(const RequestResolution& resolution) -> std::optional<ToolOutcome> {
    constexpr auto maximum_listed = size_t {50};
    auto problems = Json::array();
    auto total = size_t {0};
    auto first_message = std::string {};
    for (size_t job_index = 0; job_index < resolution.jobs.size(); ++job_index) {
        const ResolvedExportJob& job = resolution.jobs[job_index];
        const size_t request_index =
            job_index < resolution.identities.size() ? resolution.identities[job_index].job_index : job_index;
        for (const PlannedExportSegment& segment : job.segments) {
            const std::optional<std::string> problem = path_limit_problem(segment.output_path);
            if (!problem.has_value()) {
                continue;
            }
            if (total++ == 0) {
                first_message = std::format("Chapter {} '{}' of job {} cannot be written: {}.",
                    segment.chapter_index + 1,
                    shortened(segment.chapter.name),
                    request_index + 1,
                    *problem);
            }
            if (problems.size() < maximum_listed) {
                problems.push_back(Json {{"job_index", request_index},
                    {"chapter_index", segment.chapter_index},
                    {"name", shortened(segment.chapter.name)},
                    {"path", path_to_utf8(segment.output_path)},
                    {"problem", *problem}});
            }
        }
    }
    if (total == 0) {
        return std::nullopt;
    }
    auto details = Json::object();
    details["problems"] = std::move(problems);
    details["problem_count"] = total;
    return tool_failure(error_code::output_path_too_long,
        first_message,
        true,
        "Shorten that chapter title, give the chapter a shorter outputName, or use a shorter output folder or "
        "namingPattern, then plan again. Nothing was created.",
        std::move(details));
}

} // namespace

auto export_request_properties() -> std::vector<schema::Property> {
    return {
        {"jobs",
            schema::array_type(job_schema(), maximum_jobs_per_plan, "One entry per video. Use this OR batch.", 1),
            false},
        {"batch", batch_schema(), false},
        {"aggregate_json_path",
            path_property_schema(
                "Optional absolute path for one combined JSON manifest of all jobs. Must not exist yet."),
            false},
        {"aggregate_csv_path",
            path_property_schema(
                "Optional absolute path for one combined CSV manifest of all jobs. Must not exist yet."),
            false},
        {"stop_on_first_error",
            schema::boolean_type("Stop the export at the first failed clip. Default false."),
            false},
    };
}

auto plan_request(
    const ToolContext& context, const Json& arguments, const std::stop_token stop_token) -> PlanningOutcome {
    const bool has_jobs = arguments.contains("jobs");
    const bool has_batch = arguments.contains("batch");
    if (has_jobs == has_batch) {
        return PlanningOutcome {.failure = tool_failure(error_code::invalid_argument,
                                    "Pass exactly one of jobs or batch.",
                                    true,
                                    "Use jobs for explicit video and chapter pairs, or batch for a folder pairing.")};
    }

    auto planned = PlannedRequest {.base = load_base_settings(context)};
    const auto environment = RequestEnvironment {
        .process_executor = context.process_executor,
        .directory_scanner = context.directory_scanner,
        .stop_token = stop_token,
    };
    const auto options =
        ResolveOptions {.bounds = DiagnosticBounds {}, .strict_local_paths = true, .create_only = true};
    const bool stop_on_first_error = arguments.value("stop_on_first_error", false);

    Json jobs = arguments.value("jobs", Json::array());
    planned.from_window = jobs.size() == 1 && jobs[0]["chapter_source"]["kind"] == "window";
    for (Json& job : jobs) {
        if (std::optional<ToolOutcome> failure =
                resolve_window_chapters(context, job["source"], job["chapter_source"], planned.warnings, stop_token);
            failure.has_value()) {
            return PlanningOutcome {.failure = std::move(failure)};
        }
    }
    BuiltRequest built = has_jobs ? build_jobs(jobs, stop_on_first_error)
                                  : build_batch(arguments["batch"], stop_on_first_error, environment, options);
    if (built.failure.has_value()) {
        return PlanningOutcome {.failure = std::move(built.failure)};
    }
    planned.request = std::move(*built.request);
    for (const auto& [field, target] :
        {std::pair<std::string_view, std::optional<Path>*> {"aggregate_json_path", &planned.aggregate_json_path},
            std::pair<std::string_view, std::optional<Path>*> {"aggregate_csv_path", &planned.aggregate_csv_path}}) {
        if (!arguments.contains(std::string {field})) {
            continue;
        }
        const PathArgument aggregate = path_argument(arguments[std::string {field}], field);
        if (aggregate.failure.has_value()) {
            return PlanningOutcome {.failure = aggregate.failure};
        }
        *target = *aggregate.path;
    }

    planned.resolution = resolve_export_request(planned.request, planned.base.settings, environment, options);
    if (stop_token.stop_requested()) {
        return PlanningOutcome {.failure = tool_failure(error_code::cancelled, "The call was cancelled.", true)};
    }
    if (!planned.resolution.ok()) {
        return PlanningOutcome {.failure = failure_from_diagnostics(planned.resolution.diagnostics)};
    }

    if (std::optional<ToolOutcome> too_long = output_path_failure(planned.resolution); too_long.has_value()) {
        return PlanningOutcome {.failure = std::move(too_long)};
    }

    const PlanPreflight preflight = find_plan_collisions(planned.resolution.jobs,
        planned.resolution.identities,
        planned.aggregate_json_path,
        planned.aggregate_csv_path);
    if (!preflight.errors.empty()) {
        return PlanningOutcome {.failure = tool_failure(error_code::internal_error,
                                    "The plan cannot run under the non-destructive policy: " + preflight.errors.front(),
                                    false,
                                    "Report this to the VidChopper maintainers.")};
    }
    if (!preflight.collisions.empty()) {
        return PlanningOutcome {.failure = collision_failure(preflight.collisions)};
    }

    if (!planned.base.problem.empty()) {
        planned.warnings.push_back(planned.base.problem);
    }
    for (const SkippedSource& skipped : planned.resolution.skipped) {
        planned.warnings.push_back(std::format("Skipped {}: {}.", path_to_utf8(skipped.source_path), skipped.reason));
    }
    const bool hardware_requested = std::ranges::any_of(planned.resolution.jobs,
        [](const ResolvedExportJob& job) -> bool { return job.settings.encoder_kind != EncoderKind::X264; });
    if (hardware_requested) {
        planned.warnings.emplace_back(
            "Auto uses x264 here. A hardware encoder you ask for by name is tested when the export starts, and "
            "start_export fails with ENCODER_UNAVAILABLE if it cannot encode.");
    }
    return PlanningOutcome {.planned = std::move(planned)};
}

} // namespace vidchopper::mcp
