#include "mcp/run_json.hpp"

#include "core/path_utils.hpp"
#include "mcp/json_schema.hpp"
#include "mcp/tool_context.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto largest_count = i64 {9007199254740991};

[[nodiscard]] auto state_values() -> std::vector<std::string> {
    return {"queued", "running", "cancelling", "succeeded", "failed", "cancelled"};
}

[[nodiscard]] auto segment_state_values() -> std::vector<std::string> {
    return {"not_started", "running", "published", "failed", "cancelled", "collision"};
}

} // namespace

auto run_status_schema() -> Json {
    return schema::object_type(
        {
            {"run_id", schema::string_type("The id to pass to the other export tools.", 1, 64), true},
            {"state",
                schema::enum_type(state_values(),
                    "queued (waiting), running, cancelling, then one of succeeded, failed or cancelled."),
                true},
            {"terminal", schema::boolean_type("True once the run has ended; its result will not change."), true},
            {"phase",
                schema::enum_type({"queued", "encoding", "verifying", "finished"}, "What the run is doing now."),
                true},
            {"summary", schema::string_type("One sentence describing the run right now.", 0, 1024), true},
            {"percent",
                schema::integer_type("Progress from the planned clip durations. 100 does not mean success.", 0, 100),
                true},
            {"clips",
                schema::object_type({
                    {"requested", schema::integer_type("Clips the run was asked to create.", 0, largest_count), true},
                    {"published", schema::integer_type("Clips created and in place.", 0, largest_count), true},
                    {"failed", schema::integer_type("Clips that failed or collided.", 0, largest_count), true},
                    {"cancelled", schema::integer_type("Clips stopped by cancellation.", 0, largest_count), true},
                    {"not_started", schema::integer_type("Clips never started.", 0, largest_count), true},
                    {"running", schema::integer_type("Clips being encoded now.", 0, largest_count), true},
                }),
                true},
            {"planned_duration_ms", schema::integer_type("Total length of all planned clips.", 0, largest_count), true},
            {"jobs", schema::integer_type("Videos in this run.", 0, 1000), true},
            {"current",
                schema::array_type(
                    schema::object_type({
                        {"job_index", schema::integer_type("Video position in the request.", 0, 1000), true},
                        {"chapter_index", schema::integer_type("Zero-based chapter.", 0, 1000), true},
                        {"name", schema::string_type("Chapter title.", 0, 1024), true},
                    }),
                    8,
                    "The clips being encoded now."),
                true},
            {"queue_position", schema::integer_type("1 is next to start. Only while queued.", 1, 100000), false},
            {"cancel_requested", schema::boolean_type("True once cancel_export took effect."), true},
            {"created_at", schema::string_type("When the run was accepted (UTC).", 1, 32), true},
            {"started_at", schema::string_type("When it started running (UTC).", 1, 32), false},
            {"finished_at", schema::string_type("When it ended (UTC).", 1, 32), false},
            {"elapsed_ms", schema::integer_type("Running time so far, or in total.", 0, largest_count), true},
            {"execution_id",
                schema::string_type("Names this run's manifests: vidchopper-manifest-<execution_id>-<job>.json", 1, 64),
                true},
            {"plan_id", schema::string_type("The plan this run was started from.", 1, 128), false},
            {"in_window",
                schema::boolean_type(
                    "True when the export runs in the open VidChopper window. The person sees it there, and it "
                    "goes on when this session ends."),
                true},
            {"retry_after_seconds",
                schema::integer_type("Call get_export_status again with wait_seconds set to this. Absent when the run "
                                     "is finished.",
                    1,
                    30),
                false},
            {"messages",
                schema::array_type(schema::string_type("A recent event.", 0, 512), 20, "Recent events, newest last."),
                true},
            {"error", run_error_schema(), false},
            {"error_count",
                schema::integer_type("Problems recorded; get_export_result lists them.", 0, largest_count),
                true},
        },
        "The state of one export run.");
}

namespace {

[[nodiscard]] auto run_state_sentence(const RunStatus& status) -> std::string;

} // namespace

auto run_summary(const RunStatus& status) -> std::string {
    auto text = run_state_sentence(status);
    if (const std::optional<int> retry = retry_after_seconds(status); retry.has_value()) {
        text += std::format(" Call get_export_status again with wait_seconds {}.", *retry);
    }
    return text;
}

namespace {

[[nodiscard]] auto run_state_sentence(const RunStatus& status) -> std::string {
    const SegmentCounters& clips = status.counters;
    switch (status.state) {
    case RunState::Queued:
        return std::format("Waiting in the queue at position {}. It starts by itself when a slot is free.",
            status.queue_position.value_or(1));
    case RunState::Running:
        return std::format("{} {} of {} clips done ({}%).",
            status.phase == "verifying" ? "Checking the finished clips:" : "Encoding:",
            clips.published,
            clips.requested,
            status.percent);
    case RunState::Cancelling:
        return "Stopping: cancellation was requested. The run ends as cancelled once ffmpeg has stopped.";
    case RunState::Succeeded:
        return std::format("All {} clips were created and checked.", clips.requested);
    case RunState::Failed: {
        auto text =
            std::format("{} of {} clips were created and {} failed.", clips.published, clips.requested, clips.failed);
        if (status.first_error.has_value()) {
            text += " First problem: " + status.first_error->message.substr(0, 300);
        }
        return text;
    }
    case RunState::Cancelled:
        return std::format("Cancelled. {} of {} clips had been created; those stay.", clips.published, clips.requested);
    }
    return {};
}

} // namespace

auto retry_after_seconds(const RunStatus& status) -> std::optional<int> {
    switch (status.state) {
    case RunState::Queued:
        return 20;
    case RunState::Running: {
        const auto scaled = static_cast<i64>(status.planned_duration_ms / 1000 / 10);
        return static_cast<int>(std::clamp<i64>(scaled, 10, 30));
    }
    case RunState::Cancelling:
        return 5;
    case RunState::Succeeded:
    case RunState::Failed:
    case RunState::Cancelled:
        return std::nullopt;
    }
    return std::nullopt;
}

auto run_status_json(const RunStatus& status) -> Json {
    auto json = Json::object();
    json["run_id"] = status.id;
    json["state"] = std::string {run_state_name(status.state)};
    json["terminal"] = status.terminal;
    json["phase"] = status.phase;
    json["summary"] = run_summary(status);
    json["percent"] = status.percent;
    json["clips"] = Json {{"requested", status.counters.requested},
        {"published", status.counters.published},
        {"failed", status.counters.failed},
        {"cancelled", status.counters.cancelled},
        {"not_started", status.counters.not_started},
        {"running", status.counters.running}};
    json["planned_duration_ms"] = status.planned_duration_ms;
    json["jobs"] = status.jobs;
    auto current = Json::array();
    for (const CurrentSegment& segment : status.current) {
        current.push_back(Json {{"job_index", segment.request_job_index},
            {"chapter_index", segment.chapter_index},
            {"name", segment.name}});
    }
    json["current"] = std::move(current);
    if (status.queue_position.has_value()) {
        json["queue_position"] = *status.queue_position;
    }
    json["cancel_requested"] = status.cancel_requested;
    json["created_at"] = status.created_at;
    if (!status.started_at.empty()) {
        json["started_at"] = status.started_at;
    }
    if (!status.finished_at.empty()) {
        json["finished_at"] = status.finished_at;
    }
    json["elapsed_ms"] = status.elapsed_ms;
    json["execution_id"] = status.execution_id;
    json["in_window"] = status.in_window;
    if (!status.plan_id.empty()) {
        json["plan_id"] = status.plan_id;
    }
    if (const std::optional<int> retry = retry_after_seconds(status); retry.has_value()) {
        json["retry_after_seconds"] = *retry;
    }
    json["messages"] = status.messages;
    if (status.first_error.has_value()) {
        json["error"] = run_error_json(*status.first_error);
    }
    json["error_count"] = status.error_count;
    return json;
}

auto run_job_schema() -> Json {
    return schema::object_type({
        {"job_index", schema::integer_type("Video position in the request.", 0, 1000), true},
        {"source", schema::string_type("The video.", 1, maximum_path_characters), true},
        {"source_duration_ms", schema::integer_type("Video length.", 0, largest_count), true},
        {"output_directory", schema::string_type("Folder the clips go in.", 1, maximum_path_characters), true},
        {"encoder",
            schema::object_type({
                {"display_name", schema::string_type("Human name of the encoder used.", 0, 64), true},
                {"kind", schema::string_type("x264, hevc_nvenc or hevc_videotoolbox.", 0, 32), true},
                {"used_fallback", schema::boolean_type("True when it replaced the encoder asked for."), true},
            }),
            true},
        {"clips", schema::integer_type("Clips planned for this video.", 0, 1000), true},
        {"stopped_early", schema::boolean_type("True when later clips were not started."), true},
        {"error", schema::string_type("Why this video could not be processed, when it could not.", 0, 1024), false},
        {"cleanup_note", schema::string_type("Private staging that could not be tidied.", 0, 1024), false},
    });
}

auto run_job_json(const JobRecord& job) -> Json {
    auto json = Json::object();
    json["job_index"] = job.request_job_index;
    json["source"] = path_to_utf8(job.source_path);
    json["source_duration_ms"] = job.source_duration_ms;
    json["output_directory"] = path_to_utf8(job.output_directory);
    json["encoder"] =
        Json {{"display_name", job.encoder}, {"kind", job.encoder_kind}, {"used_fallback", job.encoder_fallback}};
    json["clips"] = job.clips;
    json["stopped_early"] = job.stopped_early;
    if (!job.error.empty()) {
        json["error"] = job.error;
    }
    if (!job.cleanup_error.empty()) {
        json["cleanup_note"] = job.cleanup_error;
    }
    return json;
}

auto run_segment_schema() -> Json {
    return schema::object_type({
        {"job_index", schema::integer_type("Video position in the request.", 0, 1000), true},
        {"chapter_index", schema::integer_type("Zero-based chapter.", 0, 1000), true},
        {"name", schema::string_type("Chapter title.", 0, 1024), true},
        {"state",
            schema::enum_type(segment_state_values(),
                "published means the clip exists. collision means someone else's file appeared there first and was "
                "left untouched."),
            true},
        {"output_path", schema::string_type("Exact path of the clip.", 1, maximum_path_characters), true},
        {"start", schema::string_type("Start as HH:MM:SS.mmm.", 0, 32), true},
        {"end", schema::string_type("End as HH:MM:SS.mmm.", 0, 32), true},
        {"expected_duration_ms", schema::integer_type("Planned clip length.", 0, largest_count), true},
        {"detail", schema::string_type("Why a clip failed, or was stopped.", 0, 1024), false},
        {"publication_method",
            schema::string_type("How the clip was put in place without replacing anything.", 0, 128),
            false},
        {"verification",
            schema::object_type({
                {"checked", schema::boolean_type("True when the file on disk was probed after the run."), true},
                {"passed", schema::boolean_type("True when its length matches the plan."), true},
                {"actual_duration_ms", schema::integer_type("Measured length.", 0, largest_count), true},
                {"detail", schema::string_type("What was wrong, or why it was not checked.", 0, 1024), false},
            }),
            true},
    });
}

auto run_segment_json(const SegmentRecord& segment) -> Json {
    auto json = Json::object();
    json["job_index"] = segment.request_job_index;
    json["chapter_index"] = segment.chapter_index;
    json["name"] = segment.name;
    json["state"] = std::string {segment_state_name(segment.state)};
    json["output_path"] = path_to_utf8(segment.output_path);
    json["start"] = timestamp_text(segment.start_ms);
    json["end"] = timestamp_text(segment.end_ms);
    json["expected_duration_ms"] = segment.end_ms - segment.start_ms;
    if (!segment.detail.empty()) {
        json["detail"] = segment.detail;
    }
    if (!segment.publication_method.empty()) {
        json["publication_method"] = segment.publication_method;
    }
    auto verification = Json::object();
    verification["checked"] = segment.verification.checked;
    verification["passed"] = segment.verification.passed;
    verification["actual_duration_ms"] = segment.verification.actual_duration_ms;
    if (!segment.verification.detail.empty()) {
        verification["detail"] = segment.verification.detail;
    }
    json["verification"] = std::move(verification);
    return json;
}

auto run_artifact_schema() -> Json {
    return schema::object_type({
        {"kind",
            schema::enum_type({"job_manifest_json", "job_manifest_csv", "aggregate_json", "aggregate_csv"},
                "Which manifest this is."),
            true},
        {"path", schema::string_type("Exact path of the manifest.", 1, maximum_path_characters), true},
        {"job_index", schema::integer_type("Video position in the request, for a per-video manifest.", 0, 1000), false},
        {"state",
            schema::enum_type({"pending", "created", "not_created", "collision", "failed"}, "Whether it was written."),
            true},
        {"method", schema::string_type("How it was put in place without replacing anything.", 0, 128), false},
        {"detail", schema::string_type("Why it was not written.", 0, 1024), false},
    });
}

auto run_artifact_json(const ArtifactRecord& artifact) -> Json {
    auto json = Json::object();
    json["kind"] = artifact.kind;
    json["path"] = path_to_utf8(artifact.path);
    if (artifact.job_index.has_value()) {
        json["job_index"] = *artifact.job_index;
    }
    json["state"] = artifact.state;
    if (!artifact.method.empty()) {
        json["method"] = artifact.method;
    }
    if (!artifact.detail.empty()) {
        json["detail"] = artifact.detail;
    }
    return json;
}

auto run_error_schema() -> Json {
    return schema::object_type({
        {"code",
            schema::string_type("EXPORT_FAILED, VERIFICATION_FAILED, OUTPUT_COLLISION, MANIFEST_WRITE_FAILED, "
                                "TOOL_UNAVAILABLE or INTERNAL_ERROR.",
                1,
                64),
            true},
        {"message", schema::string_type("What went wrong.", 0, 1024), true},
    });
}

auto run_error_json(const RunErrorEntry& error) -> Json {
    return Json {{"code", error.code}, {"message", error.message}};
}

auto verification_summary_schema() -> Json {
    return schema::object_type({
        {"checked", schema::integer_type("Published clips probed after the run.", 0, largest_count), true},
        {"passed", schema::integer_type("Clips whose length matches the plan.", 0, largest_count), true},
        {"failed", schema::integer_type("Clips that do not match.", 0, largest_count), true},
        {"not_checked", schema::integer_type("Clips that could not be checked.", 0, largest_count), true},
    });
}

auto verification_summary_json(const VerificationSummary& summary) -> Json {
    return Json {{"checked", summary.checked},
        {"passed", summary.passed},
        {"failed", summary.failed},
        {"not_checked", summary.not_checked}};
}

auto collision_schema() -> Json {
    return schema::object_type({
        {"path", schema::string_type("The path that was taken.", 1, maximum_path_characters), true},
        {"reason",
            schema::string_type("Why: target-exists, reserved-by-other-run, late-publication and so on.", 1, 64),
            true},
        {"detail", schema::string_type("What happened.", 0, 1024), false},
        {"job_index", schema::integer_type("Video position in the request.", 0, 1000), false},
        {"chapter_index", schema::integer_type("Zero-based chapter.", 0, 1000), false},
    });
}

} // namespace vidchopper::mcp
