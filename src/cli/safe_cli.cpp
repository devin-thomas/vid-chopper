#include "cli/safe_cli.hpp"

#include "cli/chapter_source_policy.hpp"
#include "cli/cli_settings.hpp"
#include "core/encoder_model.hpp"
#include "core/path_utils.hpp"
#include "request/chapter_source_selection.hpp"
#include "request/request_resolver.hpp"
#include "services/create_only_export.hpp"
#include "services/export_engine.hpp"
#include "services/probe_service.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <nlohmann/json.hpp>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace vidchopper {

namespace {

using Json = nlohmann::ordered_json;

constexpr auto result_schema_version = 1;

struct SafeOutcome {
    CliExitCode exit_code {CliExitCode::Success};
    Json document;
};

[[nodiscard]] auto absolute_path(const Path& path) -> Path {
    auto error = std::error_code {};
    const Path absolute = std::filesystem::absolute(path, error);
    if (error) {
        return path;
    }
    Path normal = absolute.lexically_normal();
    if (!normal.has_filename() && normal.has_parent_path() && normal != normal.root_path()) {
        normal = normal.parent_path();
    }
    return normal;
}

[[nodiscard]] auto regular_file_exists(const Path& path) -> bool {
    auto error = std::error_code {};
    const bool regular = std::filesystem::is_regular_file(path, error);
    return !error && regular;
}

[[nodiscard]] auto overwrite_preference_name(const OverwriteMode mode) -> std::string_view {
    switch (mode) {
    case OverwriteMode::Ask:
        return "ask";
    case OverwriteMode::Overwrite:
        return "overwrite";
    case OverwriteMode::Skip:
        return "skip";
    }
    return "unknown";
}

[[nodiscard]] auto policy_json(const OverwriteMode inherited) -> Json {
    return Json {
        {"mode", "create_only"},
        {"overwrite", "never"},
        {"source_edits", false},
        {"settings_written", false},
        {"verification", "always"},
        {"inherited_overwrite_preference", overwrite_preference_name(inherited)},
        {"inherited_preference_neutralized", inherited == OverwriteMode::Overwrite},
    };
}

[[nodiscard]] auto error_json(
    std::string code, std::string message, const bool retryable, Json details = Json::object()) -> Json {
    return Json {
        {"code", std::move(code)},
        {"message", std::move(message)},
        {"retryable", retryable},
        {"details", std::move(details)},
    };
}

[[nodiscard]] auto make_outcome(const CliExitCode exit_code, Json data, Json error, Json warnings) -> SafeOutcome {
    auto document = Json {
        {"schema_version", result_schema_version},
        {"ok", exit_code == CliExitCode::Success},
        {"exit_code", static_cast<int>(exit_code)},
    };
    if (!data.is_null()) {
        document["data"] = std::move(data);
    }
    if (!error.is_null()) {
        document["error"] = std::move(error);
    }
    document["warnings"] = std::move(warnings);
    return SafeOutcome {.exit_code = exit_code, .document = std::move(document)};
}

[[nodiscard]] auto fail_outcome(const CliExitCode exit_code,
    std::string code,
    std::string message,
    const bool retryable,
    Json details = Json::object(),
    Json warnings = Json::array()) -> SafeOutcome {
    return make_outcome(
        exit_code, Json {}, error_json(std::move(code), std::move(message), retryable, std::move(details)), warnings);
}

[[nodiscard]] auto diagnostic_code_name(const RequestErrorCode code) -> std::string {
    switch (code) {
    case RequestErrorCode::InvalidArgument:
    case RequestErrorCode::InvalidSettings:
    case RequestErrorCode::BatchPairing:
        return "INVALID_ARGUMENT";
    case RequestErrorCode::InvalidChapterSource:
    case RequestErrorCode::EmbeddedChaptersMissing:
        return "INVALID_CHAPTER_SOURCE";
    case RequestErrorCode::SourceUnavailable:
        return "SOURCE_NOT_FOUND";
    case RequestErrorCode::ProbeFailed:
        return "PROBE_FAILED";
    case RequestErrorCode::OutputPlanRejected:
        return "OUTPUT_PLAN_REJECTED";
    }
    return "INVALID_ARGUMENT";
}

[[nodiscard]] auto diagnostics_failure(const RequestDiagnostics& diagnostics, Json warnings) -> SafeOutcome {
    auto entries = Json::array();
    auto printed_chapter_issue = false;
    for (const RequestDiagnostic& entry : diagnostics.entries) {
        if (entry.code == RequestErrorCode::InvalidChapterSource) {
            if (printed_chapter_issue) {
                continue;
            }
            printed_chapter_issue = true;
        }
        auto item = Json {{"code", diagnostic_code_name(entry.code)}, {"message", entry.message}};
        if (entry.job_index.has_value()) {
            item["job"] = *entry.job_index + 1;
        }
        entries.push_back(std::move(item));
    }
    if (diagnostics.entries.empty()) {
        return fail_outcome(CliExitCode::ValidationError,
            "INVALID_ARGUMENT",
            "The request was rejected.",
            true,
            Json::object(),
            std::move(warnings));
    }
    const RequestDiagnostic& first = diagnostics.entries.front();
    const bool tooling = diagnostics.has_code(RequestErrorCode::ProbeFailed);
    auto details = Json {{"diagnostics", std::move(entries)}};
    return fail_outcome(tooling ? CliExitCode::ToolingError : CliExitCode::ValidationError,
        tooling ? "PROBE_FAILED" : diagnostic_code_name(first.code),
        first.message,
        !tooling,
        std::move(details),
        std::move(warnings));
}

[[nodiscard]] auto collision_json(
    const OutputCollision& collision, const std::vector<ResolvedExportJob>& jobs) -> Json {
    auto item = Json {
        {"path", path_to_utf8(collision.artifact.path)},
        {"artifact", std::string {artifact_kind_name(collision.artifact.kind)}},
        {"reason", std::string {collision_reason_name(collision.reason)}},
        {"detail", collision.detail},
    };
    const bool belongs_to_job = collision.artifact.kind != ArtifactKind::AggregateJson
        && collision.artifact.kind != ArtifactKind::AggregateCsv && collision.artifact.job_index < jobs.size();
    if (belongs_to_job) {
        item["job"] = collision.artifact.job_index + 1;
    }
    if (collision.artifact.chapter_index.has_value()) {
        item["chapter"] = *collision.artifact.chapter_index + 1;
    }
    if (collision.conflicting_path.has_value()) {
        item["conflicting_path"] = path_to_utf8(*collision.conflicting_path);
    }
    return item;
}

[[nodiscard]] auto collisions_json(
    const std::vector<OutputCollision>& collisions, const std::vector<ResolvedExportJob>& jobs) -> Json {
    auto array = Json::array();
    for (const OutputCollision& collision : collisions) {
        array.push_back(collision_json(collision, jobs));
    }
    return array;
}

[[nodiscard]] auto collides(const std::vector<OutputCollision>& collisions, const Path& path) -> bool {
    return std::ranges::any_of(
        collisions, [&path](const OutputCollision& collision) -> bool { return collision.artifact.path == path; });
}

[[nodiscard]] auto rendered_segment_error(const RenderedSegment& segment) -> std::string {
    if (!segment.verification_error.empty()) {
        return segment.verification_error;
    }
    if (!segment.publication_error.empty()) {
        return segment.publication_error;
    }
    if (!segment.process.error_message.empty()) {
        return segment.process.error_message;
    }
    return segment.process.standard_error;
}

[[nodiscard]] auto find_segment(
    const ExportRunResult* run, const size_t job_index, const u16 chapter_index) -> const RenderedSegment* {
    if (run == nullptr || job_index >= run->jobs.size()) {
        return nullptr;
    }
    for (const RenderedSegment& segment : run->jobs[job_index].segments) {
        if (segment.chapter_index == chapter_index) {
            return &segment;
        }
    }
    return nullptr;
}

// The state of one planned clip: "planned" and "collision" before a run;
// "created", "collision", "failed" or "not_created" after one.
[[nodiscard]] auto clip_json(const size_t job_index,
    const PlannedExportSegment& planned,
    const ExportRunResult* run,
    const std::vector<OutputCollision>& collisions,
    const bool include_command) -> Json {
    auto clip = Json {
        {"chapter", planned.chapter_index + 1},
        {"name", planned.chapter.name},
        {"start_ms", planned.chapter.start_ms},
        {"end_ms", planned.chapter.end_ms},
        {"expected_duration_ms", planned.chapter.end_ms - planned.chapter.start_ms},
        {"path", path_to_utf8(planned.output_path)},
    };
    if (include_command) {
        clip["command"] = planned.command;
    }
    if (run == nullptr) {
        clip["state"] = collides(collisions, planned.output_path) ? "collision" : "planned";
        return clip;
    }
    const RenderedSegment* const segment = find_segment(run, job_index, planned.chapter_index);
    if (segment == nullptr) {
        clip["state"] = "not_created";
        return clip;
    }
    switch (segment->publication) {
    case PublicationState::Published:
        clip["state"] = "created";
        break;
    case PublicationState::Collision:
        clip["state"] = "collision";
        break;
    case PublicationState::NotPublished:
    case PublicationState::Failed:
    case PublicationState::NotApplicable:
        clip["state"] = segment->ok() ? "not_created" : "failed";
        break;
    }
    clip["verified"] = segment->duration_verified;
    if (segment->duration_verified) {
        clip["actual_duration_ms"] = segment->actual_duration_ms;
    }
    if (!segment->publication_method.empty()) {
        clip["publication_method"] = segment->publication_method;
    }
    if (!segment->ok()) {
        clip["error"] = rendered_segment_error(*segment);
    }
    return clip;
}

[[nodiscard]] auto settings_json(const ExportSettings& settings) -> Json {
    return Json {
        {"crf", settings.x264_crf},
        {"cq", settings.nvenc_cq},
        {"x264_preset", settings.x264_preset},
        {"nvenc_preset", settings.nvenc_preset},
        {"threads", settings.ffmpeg_threads},
        {"verify_output_durations", settings.verify_output_durations},
        {"stop_on_first_error", settings.stop_on_first_error},
        {"naming_pattern", settings.naming_pattern},
        {"write_json_manifest", settings.write_json_manifest},
        {"write_csv_manifest", settings.write_csv_manifest},
    };
}

[[nodiscard]] auto jobs_json(const std::vector<ResolvedExportJob>& jobs,
    const ExportRunResult* run,
    const std::vector<OutputCollision>& collisions,
    const bool include_commands) -> Json {
    auto array = Json::array();
    for (size_t job_index = 0; job_index < jobs.size(); ++job_index) {
        const ResolvedExportJob& job = jobs[job_index];
        auto item = Json {
            {"job", job_index + 1},
            {"source", path_to_utf8(job.metadata.source_path)},
            {"output_directory", path_to_utf8(job.output_directory)},
            {"encoder", std::string {encoder_kind_name(job.encoder.kind)}},
            {"effective_settings", settings_json(job.settings)},
        };
        if (job.uses_embedded_chapters) {
            item["chapter_source"] = Json {{"kind", "embedded"}};
        } else if (job.chapter_source_path.has_value()) {
            item["chapter_source"] = Json {{"kind", "file"}, {"path", path_to_utf8(*job.chapter_source_path)}};
        }
        auto clips = Json::array();
        for (const PlannedExportSegment& planned : job.segments) {
            clips.push_back(clip_json(job_index, planned, run, collisions, include_commands));
        }
        item["clips"] = std::move(clips);
        if (run != nullptr && job_index < run->jobs.size()) {
            const ExportJobResult& job_result = run->jobs[job_index];
            if (!job_result.error_message.empty()) {
                item["error"] = job_result.error_message;
            }
            if (job_result.stopped_early) {
                item["stopped_early"] = true;
            }
            if (!job_result.cleanup_error.empty()) {
                item["cleanup_note"] = job_result.cleanup_error;
            }
        }
        array.push_back(std::move(item));
    }
    return array;
}

[[nodiscard]] auto artifact_state_name(const ArtifactState state) -> std::string_view {
    switch (state) {
    case ArtifactState::Created:
        return "created";
    case ArtifactState::NotCreated:
        return "not_created";
    case ArtifactState::Collision:
        return "collision";
    case ArtifactState::Failed:
        return "failed";
    }
    return "unknown";
}

// Every file the run intends to create, with its exact path and state. Manifest
// names are exact: they carry the execution id.
[[nodiscard]] auto artifacts_json(const std::vector<PlannedArtifact>& planned,
    const CreateOnlyExportResult* result,
    const std::vector<OutputCollision>& collisions) -> Json {
    auto array = Json::array();
    for (const PlannedArtifact& artifact : planned) {
        auto item = Json {
            {"kind", std::string {artifact_kind_name(artifact.kind)}},
            {"path", path_to_utf8(artifact.path)},
        };
        const bool belongs_to_job =
            artifact.kind != ArtifactKind::AggregateJson && artifact.kind != ArtifactKind::AggregateCsv;
        if (belongs_to_job) {
            item["job"] = artifact.job_index + 1;
        }
        if (artifact.chapter_index.has_value()) {
            item["chapter"] = *artifact.chapter_index + 1;
        }
        if (result == nullptr) {
            item["state"] = collides(collisions, artifact.path) ? "collision" : "planned";
        } else if (artifact.kind == ArtifactKind::Media) {
            const ExportRunResult* const run = &result->run;
            const RenderedSegment* const segment =
                find_segment(run, artifact.job_index, artifact.chapter_index.value_or(0));
            auto state = std::string {"not_created"};
            if (segment != nullptr) {
                if (segment->publication == PublicationState::Published) {
                    state = "created";
                } else if (segment->publication == PublicationState::Collision) {
                    state = "collision";
                } else if (!segment->ok()) {
                    state = "failed";
                }
            }
            item["state"] = state;
        } else {
            const auto outcome = std::ranges::find_if(result->manifests.outcomes,
                [&artifact](const ArtifactOutcome& candidate) -> bool { return candidate.artifact == artifact; });
            if (outcome == result->manifests.outcomes.end()) {
                item["state"] = "not_created";
            } else {
                item["state"] = std::string {artifact_state_name(outcome->state)};
                if (!outcome->method.empty()) {
                    item["publication_method"] = outcome->method;
                }
                if (outcome->state != ArtifactState::Created && !outcome->detail.empty()) {
                    item["detail"] = outcome->detail;
                }
            }
        }
        array.push_back(std::move(item));
    }
    return array;
}

[[nodiscard]] auto summary_json(const Json& artifacts) -> Json {
    auto counts = Json {
        {"artifacts", artifacts.size()},
        {"planned", 0},
        {"created", 0},
        {"collision", 0},
        {"failed", 0},
        {"not_created", 0},
    };
    for (const Json& artifact : artifacts) {
        const std::string state = artifact.value("state", "");
        if (counts.contains(state)) {
            counts[state] = counts[state].get<size_t>() + 1;
        }
    }
    return counts;
}

[[nodiscard]] auto paths_in_state(const Json& artifacts, const std::string_view state, const bool media) -> Json {
    auto paths = Json::array();
    for (const Json& artifact : artifacts) {
        const bool is_media = artifact.value("kind", "") == artifact_kind_name(ArtifactKind::Media);
        if (artifact.value("state", "") == state && is_media == media) {
            paths.push_back(artifact["path"]);
        }
    }
    return paths;
}

// Fields common to every result that reached planning.
[[nodiscard]] auto base_data(
    const std::string_view mode, const std::string& execution_id, const OverwriteMode inherited) -> Json {
    return Json {
        {"mode", std::string {mode}},
        {"execution_id", execution_id},
        {"policy", policy_json(inherited)},
    };
}

[[nodiscard]] auto skipped_json(const std::vector<SkippedSource>& skipped) -> Json {
    auto array = Json::array();
    for (const SkippedSource& source : skipped) {
        array.push_back(Json {{"source", path_to_utf8(source.source_path)}, {"reason", source.reason}});
    }
    return array;
}

[[nodiscard]] auto base_warnings(const OverwriteMode inherited, const std::vector<SkippedSource>& skipped) -> Json {
    auto warnings = Json::array();
    if (inherited == OverwriteMode::Overwrite) {
        warnings.push_back(
            "The stored overwrite preference is 'overwrite'. Safe mode ignores it and never overwrites.");
    }
    for (const SkippedSource& source : skipped) {
        warnings.push_back("Skipped a source without embedded chapters: " + path_to_utf8(source.source_path));
    }
    return warnings;
}

struct ExecutionContext {
    const CliRunRequest& request;
    std::string execution_id;
    OverwriteMode inherited_overwrite {OverwriteMode::Ask};
    std::vector<ResolvedExportJob> jobs;
    std::vector<SkippedSource> skipped;
    CreateOnlyOptions options;
};

[[nodiscard]] auto collision_failure(ExecutionContext& context,
    const std::string_view mode,
    const std::vector<OutputCollision>& collisions,
    const std::vector<std::string>& errors,
    const std::vector<PlannedArtifact>& planned) -> SafeOutcome {
    auto data = base_data(mode, context.execution_id, context.inherited_overwrite);
    data["status"] = collisions.empty() ? "rejected" : "collision";
    data["skipped_sources"] = skipped_json(context.skipped);
    data["jobs"] = jobs_json(context.jobs, nullptr, collisions, mode == "dry_run");
    data["artifacts"] = artifacts_json(planned, nullptr, collisions);
    data["summary"] = summary_json(data["artifacts"]);
    auto details = Json {{"collisions", collisions_json(collisions, context.jobs)}};
    if (!errors.empty()) {
        details["problems"] = errors;
    }
    if (collisions.empty()) {
        const std::string message = errors.empty() ? "The outputs could not be admitted." : errors.front();
        return make_outcome(CliExitCode::ValidationError,
            std::move(data),
            error_json("OUTPUT_NOT_ADMITTED", message, false, std::move(details)),
            base_warnings(context.inherited_overwrite, context.skipped));
    }
    const std::string message = std::format("{} planned output path(s) cannot be created without replacing or "
                                            "overwriting something that exists; nothing was changed. First: {}",
        collisions.size(),
        path_to_utf8(collisions.front().artifact.path));
    return make_outcome(CliExitCode::ValidationError,
        std::move(data),
        error_json("OUTPUT_COLLISION", message, true, std::move(details)),
        base_warnings(context.inherited_overwrite, context.skipped));
}

[[nodiscard]] auto run_dry(ExecutionContext& context) -> SafeOutcome {
    const AdmissionResult preflight = preflight_create_only_export(context.jobs, context.options);
    const std::vector<PlannedArtifact> planned = plan_create_only_artifacts(
        context.jobs, context.execution_id, context.options.aggregate_json_path, context.options.aggregate_csv_path);
    if (!preflight.ok()) {
        return collision_failure(context, "dry_run", preflight.collisions, preflight.errors, planned);
    }
    auto data = base_data("dry_run", context.execution_id, context.inherited_overwrite);
    data["status"] = "planned";
    data["skipped_sources"] = skipped_json(context.skipped);
    data["jobs"] = jobs_json(context.jobs, nullptr, {}, true);
    data["artifacts"] = artifacts_json(planned, nullptr, {});
    data["summary"] = summary_json(data["artifacts"]);
    return make_outcome(
        CliExitCode::Success, std::move(data), Json {}, base_warnings(context.inherited_overwrite, context.skipped));
}

[[nodiscard]] auto run_export(ExecutionContext& context, Json& extra_warnings) -> SafeOutcome {
    const CreateOnlyExportResult result =
        run_create_only_export(ExportEngine {context.request.process_executor}, context.jobs, context.options);
    const std::vector<PlannedArtifact> planned = plan_create_only_artifacts(
        context.jobs, context.execution_id, context.options.aggregate_json_path, context.options.aggregate_csv_path);
    if (!result.admitted) {
        return collision_failure(context, "export", result.admission_collisions, result.admission_errors, planned);
    }

    auto data = base_data("export", context.execution_id, context.inherited_overwrite);
    data["skipped_sources"] = skipped_json(context.skipped);
    data["jobs"] = jobs_json(context.jobs, &result.run, {}, false);
    data["artifacts"] = artifacts_json(planned, &result, {});
    data["media_paths"] = paths_in_state(data["artifacts"], "created", true);
    data["manifest_paths"] = paths_in_state(data["artifacts"], "created", false);
    data["summary"] = summary_json(data["artifacts"]);
    auto warnings = base_warnings(context.inherited_overwrite, context.skipped);
    for (const Json& warning : extra_warnings) {
        warnings.push_back(warning);
    }

    if (result.ok()) {
        data["status"] = "succeeded";
        return make_outcome(CliExitCode::Success, std::move(data), Json {}, std::move(warnings));
    }

    data["status"] = "failed";
    const bool tooling = result.run.exit_code == ExportExitCode::ToolingError;
    const auto verification_failed = std::ranges::any_of(result.run.jobs, [](const ExportJobResult& job) -> bool {
        return std::ranges::any_of(
            job.segments, [](const RenderedSegment& segment) -> bool { return !segment.verification_error.empty(); });
    });
    auto code = std::string {"EXPORT_FAILED"};
    auto message = std::string {"The export did not finish; the files listed as created were kept."};
    auto retryable = false;
    if (tooling) {
        code = "TOOL_UNAVAILABLE";
        message = "FFmpeg or FFprobe could not be used; see the job errors.";
    } else if (!result.late_collisions.empty()) {
        code = "OUTPUT_COLLISION";
        message = "A planned path appeared while the run was working. It was left untouched and not replaced.";
        retryable = true;
    } else if (verification_failed) {
        code = "VERIFICATION_FAILED";
        message = "A rendered clip did not match its planned duration and was not published.";
    } else if (result.run.ok() && !result.manifests.ok()) {
        code = "MANIFEST_WRITE_FAILED";
        message = "The media was created, but a manifest could not be written. The media was kept.";
    }
    auto details = Json {
        {"media_paths", data["media_paths"]},
        {"manifest_paths", data["manifest_paths"]},
        {"late_collisions", collisions_json(result.late_collisions, context.jobs)},
    };
    if (!result.manifests.errors.empty()) {
        details["manifest_errors"] = result.manifests.errors;
    }
    return make_outcome(tooling ? CliExitCode::ToolingError : CliExitCode::ExportFailure,
        std::move(data),
        error_json(std::move(code), std::move(message), retryable, std::move(details)),
        std::move(warnings));
}

[[nodiscard]] auto execute_safe_request(const CliRunRequest& request, const CliArguments& arguments) -> SafeOutcome {
    if (!arguments.execution_id.empty() && !is_valid_execution_id(arguments.execution_id)) {
        return fail_outcome(CliExitCode::ValidationError,
            "INVALID_ARGUMENT",
            "--execution-id may contain only letters, digits and '-', up to 64 characters.",
            true);
    }

    // The stored settings are read, never written: safe mode does not create the
    // settings file or its folder.
    const ConfigPathOptions config_options {
        .explicit_path = arguments.settings_path,
        .portable = arguments.portable_config,
    };
    const CliSettingsPaths settings_paths =
        resolve_cli_settings_paths(request.executable_path, arguments.use_gui_config, config_options);
    if (!settings_paths.valid) {
        return fail_outcome(CliExitCode::ValidationError,
            "INVALID_ARGUMENT",
            "Could not resolve CLI settings: " + settings_paths.error_message,
            false);
    }
    const CliResolvedSettings loaded_settings = load_cli_settings(settings_paths);
    auto base_settings = loaded_settings.export_settings;
    const OverwriteMode inherited_overwrite = base_settings.overwrite_mode;
    // Skip is the neutral value: it never asks, never prompts and never builds a
    // command that overwrites.
    base_settings.overwrite_mode = OverwriteMode::Skip;

    if (arguments.input_paths.empty()) {
        return fail_outcome(CliExitCode::ValidationError,
            "INVALID_ARGUMENT",
            "Expected an input video and one explicit chapter source (a ChapterFile or --embedded).",
            true);
    }

    if (arguments.config_paths.empty() && !arguments.use_embedded_chapters) {
        const Path& source_path = arguments.input_paths.front();
        if (regular_file_exists(source_path)) {
            const ProbeResult probe = ProbeService {request.process_executor}.probe(
                path_from_utf8(apply_cli_flag_overrides(base_settings, arguments).ffprobe_path), source_path);
            if (!probe.ok()) {
                return fail_outcome(CliExitCode::ToolingError, "PROBE_FAILED", probe.error_message, false);
            }
            const std::string guidance = probe.metadata.embedded_chapters.empty()
                ? std::string {no_embedded_chapters_message()}
                : "Embedded chapters were found. Rerun exactly:\n" + embedded_rerun_command(probe.metadata.source_path)
                    + " --non-destructive";
            return fail_outcome(CliExitCode::ValidationError, "INVALID_CHAPTER_SOURCE", guidance, true);
        }
        return fail_outcome(CliExitCode::ValidationError,
            "INVALID_ARGUMENT",
            "Expected an input video and one explicit chapter source (a ChapterFile or --embedded).",
            true);
    }

    auto overrides = cli_settings_overrides(arguments);
    overrides.verify_output_durations = true;
    const auto environment = RequestEnvironment {
        .process_executor = request.process_executor,
        .directory_scanner = request.directory_scanner,
    };
    const auto resolve_options = ResolveOptions {.bounds = unbounded_diagnostics(), .create_only = true};
    auto batch = BatchRequest {
        .source_path = absolute_path(arguments.input_paths.front()),
        .use_embedded_chapters = arguments.use_embedded_chapters,
        .settings = overrides,
    };
    if (!arguments.config_paths.empty()) {
        batch.chapter_source_path = absolute_path(arguments.config_paths.front());
    }
    if (arguments.output_directory.has_value()) {
        batch.output_directory = absolute_path(*arguments.output_directory);
    }

    const BatchExpansion expansion = expand_batch_request(batch, environment, resolve_options);
    if (!expansion.ok()) {
        return diagnostics_failure(expansion.diagnostics, Json::array());
    }
    RequestResolution resolution =
        resolve_export_request(expansion.request, base_settings, environment, resolve_options);
    if (!resolution.ok()) {
        return diagnostics_failure(resolution.diagnostics, base_warnings(inherited_overwrite, resolution.skipped));
    }

    auto context = ExecutionContext {
        .request = request,
        .execution_id = arguments.execution_id.empty() ? generate_execution_id() : arguments.execution_id,
        .inherited_overwrite = inherited_overwrite,
        .jobs = std::move(resolution.jobs),
        .skipped = std::move(resolution.skipped),
    };
    context.options.execution_id = context.execution_id;
    if (arguments.aggregate_json_path.has_value()) {
        context.options.aggregate_json_path = absolute_path(*arguments.aggregate_json_path);
    }
    if (arguments.aggregate_csv_path.has_value()) {
        context.options.aggregate_csv_path = absolute_path(*arguments.aggregate_csv_path);
    }
    // An output may not alias the settings the run read.
    for (const Path& settings_file : {settings_paths.cli_settings_path, settings_paths.gui_settings_path}) {
        if (!settings_file.empty() && regular_file_exists(settings_file)) {
            context.options.extra_protected_inputs.push_back(settings_file);
        }
    }

    if (arguments.dry_run) {
        return run_dry(context);
    }

    auto notes = Json::array();
    context.options.run.message = [&notes](const std::string& message) { notes.push_back(message); };
    if (!arguments.json_output) {
        context.options.run.segment_started = [&request](const size_t job_index,
                                                  const size_t job_count,
                                                  const size_t chapter_index,
                                                  const size_t chapter_count,
                                                  const ResolvedExportJob& job,
                                                  const PlannedExportSegment& segment) {
            request.output << "Exporting Job " << job_index << "/" << job_count << ", Chapter " << chapter_index << "/"
                           << chapter_count << ": " << path_to_utf8(job.metadata.source_path) << " -> "
                           << path_to_utf8(segment.output_path) << "\n";
        };
    }
    return run_export(context, notes);
}

auto print_text(const Json& document, std::ostream& output, std::ostream& error_output) -> void {
    if (document.contains("data")) {
        const Json& data = document["data"];
        const bool dry_run = data.value("mode", "") == "dry_run";
        output << "Safe mode: create-only. Nothing that exists is overwritten, replaced, skipped or renamed, and no "
                  "settings file is written.\n";
        if (dry_run) {
            output << "Dry run: nothing was created.\n";
        }
        output << "Execution id: " << data.value("execution_id", "") << "\n";
        for (const Json& job : data["jobs"]) {
            output << "Job " << job.value("job", 0) << "/" << data["jobs"].size() << ": " << job.value("source", "")
                   << "\n";
            if (job.contains("chapter_source")) {
                const Json& chapter_source = job["chapter_source"];
                output << "  Chapter source: "
                       << (chapter_source.value("kind", "") == "embedded" ? std::string {"embedded chapters"}
                                                                          : chapter_source.value("path", ""))
                       << "\n";
            }
            output << "  Output directory: " << job.value("output_directory", "") << "\n";
            for (const Json& clip : job["clips"]) {
                output << "  Chapter " << clip.value("chapter", 0) << " (" << clip.value("name", "")
                       << "): " << clip.value("path", "") << " [" << clip.value("state", "") << "]\n";
                if (clip.contains("error")) {
                    output << "    " << clip.value("error", "") << "\n";
                }
            }
        }
        for (const Json& artifact : data["artifacts"]) {
            if (artifact.value("kind", "") == artifact_kind_name(ArtifactKind::Media)) {
                continue;
            }
            output << "  " << artifact.value("kind", "") << ": " << artifact.value("path", "") << " ["
                   << artifact.value("state", "") << "]\n";
        }
        const Json& summary = data["summary"];
        output << "Summary: artifacts=" << summary.value("artifacts", 0) << ", planned=" << summary.value("planned", 0)
               << ", created=" << summary.value("created", 0) << ", collisions=" << summary.value("collision", 0)
               << ", failed=" << summary.value("failed", 0) << ", not created=" << summary.value("not_created", 0)
               << "\n";
    }
    for (const Json& warning : document["warnings"]) {
        output << "Note: " << warning.get<std::string>() << "\n";
    }
    if (document.contains("error")) {
        const Json& error = document["error"];
        error_output << "Error " << error.value("code", "") << ": " << error.value("message", "") << "\n";
        const Json& details = error["details"];
        if (details.contains("collisions")) {
            for (const Json& collision : details["collisions"]) {
                error_output << "  Collision (" << collision.value("reason", "") << "): " << collision.value("path", "")
                             << "\n";
            }
        }
        if (details.contains("late_collisions")) {
            for (const Json& collision : details["late_collisions"]) {
                error_output << "  Late collision (" << collision.value("reason", "")
                             << "): " << collision.value("path", "") << "\n";
            }
        }
        if (details.contains("diagnostics")) {
            for (const Json& diagnostic : details["diagnostics"]) {
                error_output << "  " << diagnostic.value("message", "") << "\n";
            }
        }
        if (details.contains("manifest_errors")) {
            for (const Json& manifest_error : details["manifest_errors"]) {
                error_output << "  " << manifest_error.get<std::string>() << "\n";
            }
        }
    }
}

} // namespace

auto report_safe_parse_failure(const CliRunRequest& request, const std::string& message) -> bool {
    const auto has_token = [&request](const std::string_view token) -> bool {
        return std::ranges::find(request.arguments, token) != request.arguments.end();
    };
    if (!has_token("--non-destructive") || !has_token("--json")) {
        return false;
    }
    const SafeOutcome outcome = fail_outcome(CliExitCode::ValidationError, "INVALID_ARGUMENT", message, true);
    request.output << outcome.document.dump(2, ' ', false, Json::error_handler_t::replace) << "\n";
    return true;
}

auto run_safe_cli(const CliRunRequest& request, const CliArguments& arguments) -> CliExitCode {
    const SafeOutcome outcome = execute_safe_request(request, arguments);
    if (arguments.json_output) {
        request.output << outcome.document.dump(2, ' ', false, Json::error_handler_t::replace) << "\n";
    } else {
        print_text(outcome.document, request.output, request.error_output);
    }
    return outcome.exit_code;
}

} // namespace vidchopper
