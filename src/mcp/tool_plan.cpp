#include "core/encoder_model.hpp"
#include "core/path_utils.hpp"
#include "mcp/inspection_tools.hpp"
#include "mcp/plan_store.hpp"
#include "mcp/request_arguments.hpp"
#include "request/chapter_config.hpp"

#include <filesystem>
#include <format>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace vidchopper::mcp {

namespace {

[[nodiscard]] auto kind_name(const ChapterSourceKind kind) -> std::string {
    switch (kind) {
    case ChapterSourceKind::Inline:
        return "inline";
    case ChapterSourceKind::File:
        return "file";
    case ChapterSourceKind::Embedded:
        return "embedded";
    }
    return "embedded";
}

[[nodiscard]] auto plan_input_schema() -> Json {
    auto properties = export_request_properties();
    properties.push_back({"include_commands",
        schema::boolean_type("Also list the exact ffmpeg arguments for every clip. Default false."),
        false});
    return schema::object_type(properties,
        "Pass exactly one of jobs or batch. Example: {\"jobs\":[{\"source\":\"/Users/me/Videos/event.mp4\","
        "\"chapter_source\":{\"kind\":\"embedded\"}}]}");
}

[[nodiscard]] auto segment_schema() -> Json {
    return schema::object_type({
        {"index", schema::integer_type("Zero-based chapter position.", 0, 1000), true},
        {"name", schema::string_type("Chapter title.", 0, 1024), true},
        {"start", schema::string_type("Start as HH:MM:SS.mmm.", 0, 32), true},
        {"end", schema::string_type("End as HH:MM:SS.mmm.", 0, 32), true},
        {"duration_ms", schema::integer_type("Clip length.", 0, 9007199254740991), true},
        {"output_path",
            schema::string_type("Exact path of the clip that would be created.", 1, maximum_path_characters),
            true},
        {"command",
            schema::array_type(schema::string_type("One ffmpeg argument.", 0, 8192),
                maximum_command_arguments,
                "The exact ffmpeg arguments."),
            false},
    });
}

[[nodiscard]] auto plan_data_schema() -> Json {
    auto job = schema::object_type({
        {"index", schema::integer_type("Position of this job in the request.", 0, 1000), true},
        {"source",
            schema::object_type({
                {"path", schema::string_type("The video.", 1, maximum_path_characters), true},
                {"size_bytes", schema::integer_type("File size.", 0, 9007199254740991), true},
                {"modified", schema::string_type("Opaque modification stamp.", 1, 32), true},
                {"duration_ms", schema::integer_type("Video duration.", 1, 9007199254740991), true},
                {"frame_rate", frame_rate_schema(), true},
            }),
            true},
        {"chapter_source",
            schema::object_type({
                {"kind", schema::enum_type({"inline", "file", "embedded"}, "Where the chapters came from."), true},
                {"path", schema::string_type("The ChapterFile, for kind file.", 1, maximum_path_characters), false},
                {"document_digest",
                    schema::string_type("Change-detection hash of the chapters document.", 0, 64),
                    false},
            }),
            true},
        {"output_directory", schema::string_type("Folder the clips would go in.", 1, maximum_path_characters), true},
        {"creates_output_directory",
            schema::boolean_type("True when that folder does not exist yet and would be created."),
            true},
        {"settings", effective_settings_schema(), true},
        {"encoder",
            schema::object_type({
                {"requested",
                    schema::enum_type({"auto", "x264", "hevc_nvenc", "hevc_videotoolbox"}, "The encoder asked for."),
                    true},
                {"planned",
                    schema::enum_type({"x264", "hevc_nvenc", "hevc_videotoolbox"}, "The encoder this plan uses."),
                    true},
                {"display_name", schema::string_type("Human name of the planned encoder.", 0, 64), true},
                {"codec", schema::string_type("ffmpeg video codec name.", 0, 64), true},
                {"quality_name", schema::string_type("CRF, CQ or Quality.", 0, 32), true},
                {"quality_value", schema::integer_type("The quality value in use.", 0, 255), true},
                {"preset", schema::string_type("The preset in use.", 0, 64), true},
                {"used_fallback",
                    schema::boolean_type("True when the planned encoder replaced the requested one."),
                    true},
                {"reason", schema::string_type("Why a fallback happened.", 0, 1024), true},
            }),
            true},
        {"chapter_count", schema::integer_type("Clips this job would create.", 1, 255), true},
        {"segments", schema::array_type(segment_schema(), maximum_chapters, "The clips, in order."), true},
        {"segments_omitted",
            schema::integer_type("Clips not listed because the response is bounded.", 0, 1000000),
            true},
    });

    return schema::object_type({
        {"plan_id",
            schema::string_type(
                "Opaque id of this plan. Valid while this server runs, until 16 newer plans push it out.", 1, 128),
            true},
        {"policy", policy_schema(), true},
        {"jobs",
            schema::array_type(std::move(job), maximum_listed_segments, "The planned jobs, up to a listing bound."),
            true},
        {"jobs_omitted",
            schema::integer_type(
                "Jobs not listed because the response is bounded; the plan holds every one.", 0, 9007199254740991),
            true},
        {"skipped",
            schema::array_type(
                schema::object_type({
                    {"job_index", schema::integer_type("Position in the request.", 0, 1000), true},
                    {"source", schema::string_type("The video that was left out.", 1, maximum_path_characters), true},
                    {"reason", schema::string_type("Why it was left out.", 1, 256), true},
                }),
                maximum_jobs_per_plan,
                "Videos left out because they have no embedded chapters."),
            true},
        {"totals",
            schema::object_type({
                {"jobs", schema::integer_type("Planned jobs.", 1, 1000), true},
                {"clips", schema::integer_type("Clips across all jobs.", 1, 100000), true},
            }),
            true},
        {"manifests",
            schema::object_type({
                {"json", schema::boolean_type("Whether a JSON manifest is written for each job."), true},
                {"csv", schema::boolean_type("Whether a CSV manifest is written for each job."), true},
                {"aggregate_json_path",
                    schema::string_type("Requested combined JSON manifest path.", 1, maximum_path_characters),
                    false},
                {"aggregate_csv_path",
                    schema::string_type("Requested combined CSV manifest path.", 1, maximum_path_characters),
                    false},
                {"note", schema::string_type("How manifest names are decided.", 0, 512), true},
            }),
            true},
    });
}

[[nodiscard]] auto encoder_json(const ResolvedExportJob& job) -> Json {
    auto encoder = Json::object();
    encoder["requested"] = std::string {encoder_kind_name(job.encoder.requested_kind)};
    encoder["planned"] = std::string {encoder_kind_name(job.encoder.kind)};
    encoder["display_name"] = job.encoder.display_name;
    encoder["codec"] = job.encoder.video_codec;
    encoder["quality_name"] = job.encoder.quality_name;
    encoder["quality_value"] = job.encoder.quality_value;
    encoder["preset"] = job.encoder.preset;
    encoder["used_fallback"] = job.encoder.used_fallback;
    encoder["reason"] = job.encoder.selection_reason;
    return encoder;
}

[[nodiscard]] auto job_json(const ResolvedExportJob& job,
    const ResolvedJobIdentity& identity,
    const bool include_commands,
    size_t& listed_budget) -> Json {
    auto json = Json::object();
    json["index"] = identity.job_index;

    auto source = Json::object();
    source["path"] = path_to_utf8(identity.source.path);
    source["size_bytes"] = identity.source.size_bytes;
    source["modified"] = std::to_string(identity.source.modified_ticks);
    source["duration_ms"] = identity.source.duration_ms;
    source["frame_rate"] = frame_rate_json(identity.source.frame_rate);
    json["source"] = std::move(source);

    auto chapter_source = Json::object();
    chapter_source["kind"] = kind_name(identity.chapter_source.kind);
    if (identity.chapter_source.path.has_value()) {
        chapter_source["path"] = path_to_utf8(*identity.chapter_source.path);
    }
    if (!identity.chapter_source.document_digest.empty()) {
        chapter_source["document_digest"] = identity.chapter_source.document_digest;
    }
    json["chapter_source"] = std::move(chapter_source);

    auto error = std::error_code {};
    json["output_directory"] = path_to_utf8(job.output_directory);
    json["creates_output_directory"] = !std::filesystem::exists(job.output_directory, error);
    json["settings"] = effective_settings_json(job.settings);
    json["encoder"] = encoder_json(job);
    json["chapter_count"] = job.segments.size();

    auto segments = Json::array();
    auto listed = size_t {0};
    for (const PlannedExportSegment& segment : job.segments) {
        if (listed_budget == 0) {
            break;
        }
        auto entry = Json::object();
        entry["index"] = segment.chapter_index;
        entry["name"] = segment.chapter.name;
        entry["start"] = timestamp_text(segment.chapter.start_ms);
        entry["end"] = timestamp_text(segment.chapter.end_ms);
        entry["duration_ms"] = segment.chapter.end_ms - segment.chapter.start_ms;
        entry["output_path"] = path_to_utf8(segment.output_path);
        if (include_commands && segment.command.size() <= maximum_command_arguments) {
            entry["command"] = segment.command;
        }
        segments.push_back(std::move(entry));
        ++listed;
        --listed_budget;
    }
    json["segments"] = std::move(segments);
    json["segments_omitted"] = job.segments.size() - listed;
    return json;
}

} // namespace

auto make_plan_export_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    return ToolDefinition {
        .name = "plan_export",
        .description =
            "Preview cutting one or more videos into chapter clips WITHOUT creating any file or folder. Returns the "
            "exact clip paths, the settings and encoder in force and a plan_id. If any clip path already exists, or "
            "would replace an input, it fails with OUTPUT_COLLISION and lists the paths: pick another "
            "output_directory and plan again, unless the user named that exact folder (then tell the user which paths "
            "are taken and stop); never delete or overwrite. Pass jobs (one entry per video: source plus "
            "chapter_source) or batch (a video or folder of videos paired with ChapterFiles or embedded chapters). "
            "To run it, pass the plan_id to start_export. "
            "Example arguments: {\"jobs\":[{\"source\":\"/Users/me/Videos/event.mp4\",\"chapter_source\":"
            "{\"kind\":\"embedded\"},\"settings\":{\"crf\":20}}]}",
        .input_schema = plan_input_schema(),
        .data_schema = plan_data_schema(),
        .annotations = ToolAnnotations {.title = "Plan export", .read_only = true, .idempotent = false},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            PlanningOutcome outcome = plan_request(*context, arguments, stop_token);
            if (outcome.failure.has_value()) {
                return *outcome.failure;
            }
            PlannedRequest& planned = *outcome.planned;
            const RequestResolution& resolution = planned.resolution;
            const std::optional<Path>& aggregate_json = planned.aggregate_json_path;
            const std::optional<Path>& aggregate_csv = planned.aggregate_csv_path;
            const BaseSettings& base = planned.base;
            auto warnings = std::move(planned.warnings);

            auto data = Json::object();
            auto jobs = Json::array();
            auto listed_budget = maximum_listed_segments;
            auto total_clips = size_t {0};
            auto skipped_json = Json::array();
            for (auto index = size_t {0}; index < resolution.jobs.size(); ++index) {
                if (jobs.size() < maximum_listed_segments) {
                    jobs.push_back(job_json(resolution.jobs[index],
                        resolution.identities[index],
                        arguments.value("include_commands", false),
                        listed_budget));
                }
                total_clips += resolution.jobs[index].segments.size();
            }
            data["jobs_omitted"] = resolution.jobs.size() - jobs.size();
            for (const SkippedSource& skipped : resolution.skipped) {
                auto entry = Json::object();
                entry["job_index"] = skipped.job_index;
                entry["source"] = path_to_utf8(skipped.source_path);
                entry["reason"] = skipped.reason;
                skipped_json.push_back(std::move(entry));
            }

            const ExportSettings& first_settings = resolution.jobs.front().settings;
            auto manifests = Json::object();
            manifests["json"] = first_settings.write_json_manifest;
            manifests["csv"] = first_settings.write_csv_manifest;
            if (aggregate_json.has_value()) {
                manifests["aggregate_json_path"] = path_to_utf8(*aggregate_json);
            }
            if (aggregate_csv.has_value()) {
                manifests["aggregate_csv_path"] = path_to_utf8(*aggregate_csv);
            }
            manifests["note"] =
                "Each job gets its own manifest named vidchopper-manifest-<run id>-<job number>.json (and .csv) in its "
                "output folder, where <run id> is chosen when the export starts. Names never repeat, so a manifest "
                "cannot collide; the exact paths are returned with the run result. Requested aggregate paths must not "
                "exist yet.";

            auto stored = StoredPlan {
                .request = std::move(planned.request),
                .resolution = resolution,
                .aggregate_json_path = aggregate_json,
                .aggregate_csv_path = aggregate_csv,
                .settings_path = base.paths.cli_settings_path,
                .settings_stamp = stamp_of(base.paths.cli_settings_path),
                .from_window = planned.from_window,
            };
            data["plan_id"] = context->plans->add(std::move(stored));
            data["policy"] = policy_json(base);
            data["jobs"] = std::move(jobs);
            data["skipped"] = std::move(skipped_json);
            data["totals"] = Json {{"jobs", resolution.jobs.size()}, {"clips", total_clips}};
            data["manifests"] = std::move(manifests);
            return tool_success(std::move(data), std::move(warnings));
        },
    };
}

} // namespace vidchopper::mcp
