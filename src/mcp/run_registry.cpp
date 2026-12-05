#include "mcp/run_registry.hpp"

#include "core/encoder_model.hpp"
#include "core/path_utils.hpp"
#include "mcp/run_verification.hpp"
#include "services/export_engine.hpp"
#include "services/safe_filesystem.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <format>
#include <limits>
#include <thread>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto maximum_current_segments = size_t {8};

enum class Phase : u8 {
    Queued = 0,
    Encoding = 1,
    Verifying = 2,
    Finished = 3,
};

[[nodiscard]] auto phase_name(const Phase phase) noexcept -> std::string_view {
    switch (phase) {
    case Phase::Queued:
        return "queued";
    case Phase::Encoding:
        return "encoding";
    case Phase::Verifying:
        return "verifying";
    case Phase::Finished:
        return "finished";
    }
    return "finished";
}

[[nodiscard]] auto bounded(std::string text, const size_t limit = maximum_run_detail_bytes) -> std::string {
    if (text.size() > limit) {
        text.resize(limit);
        text += "...";
    }
    return text;
}

[[nodiscard]] auto iso_time(const std::chrono::system_clock::time_point time) -> std::string {
    return std::format("{:%Y-%m-%dT%H:%M:%SZ}", std::chrono::floor<std::chrono::seconds>(time));
}

[[nodiscard]] auto artifact_kind_text(const ArtifactKind kind) -> std::string {
    switch (kind) {
    case ArtifactKind::Media:
        return "media";
    case ArtifactKind::JobManifestJson:
        return "job_manifest_json";
    case ArtifactKind::JobManifestCsv:
        return "job_manifest_csv";
    case ArtifactKind::AggregateJson:
        return "aggregate_json";
    case ArtifactKind::AggregateCsv:
        return "aggregate_csv";
    case ArtifactKind::ChapterFile:
        return "chapter_file";
    }
    return "media";
}

[[nodiscard]] auto artifact_state_text(const ArtifactState state) -> std::string {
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
    return "failed";
}

[[nodiscard]] auto make_run_id() -> std::string {
    return "run_" + random_hex(8);
}

} // namespace

auto run_state_name(const RunState state) noexcept -> std::string_view {
    switch (state) {
    case RunState::Queued:
        return "queued";
    case RunState::Running:
        return "running";
    case RunState::Cancelling:
        return "cancelling";
    case RunState::Succeeded:
        return "succeeded";
    case RunState::Failed:
        return "failed";
    case RunState::Cancelled:
        return "cancelled";
    }
    return "failed";
}

auto parse_run_state(const std::string_view name) noexcept -> std::optional<RunState> {
    for (const RunState state : {RunState::Queued,
             RunState::Running,
             RunState::Cancelling,
             RunState::Succeeded,
             RunState::Failed,
             RunState::Cancelled}) {
        if (run_state_name(state) == name) {
            return state;
        }
    }
    return std::nullopt;
}

auto is_terminal(const RunState state) noexcept -> bool {
    return state == RunState::Succeeded || state == RunState::Failed || state == RunState::Cancelled;
}

auto segment_state_name(const SegmentState state) noexcept -> std::string_view {
    switch (state) {
    case SegmentState::NotStarted:
        return "not_started";
    case SegmentState::Running:
        return "running";
    case SegmentState::Published:
        return "published";
    case SegmentState::Failed:
        return "failed";
    case SegmentState::Cancelled:
        return "cancelled";
    case SegmentState::Collision:
        return "collision";
    }
    return "failed";
}

// Everything the registry knows about one run. Fields below "guarded" change only under the registry mutex; the
// jobs are never modified after construction, so the worker reads them without it.
struct RunRegistry::Run {
    std::string id;
    u64 sequence {0};
    std::string execution_id;
    std::string plan_id;
    std::vector<ResolvedExportJob> jobs;
    std::vector<ResolvedJobIdentity> identities;
    std::vector<JobRecord> job_records;
    std::vector<size_t> job_first_segment;
    u64 planned_duration_ms {0};
    std::chrono::system_clock::time_point created_wall;

    // Guarded.
    std::vector<SegmentRecord> segments;
    std::vector<ArtifactRecord> artifacts;
    RunState state {RunState::Queued};
    Phase phase {Phase::Queued};
    bool cancel_requested {false};
    std::optional<std::chrono::system_clock::time_point> started_wall;
    std::optional<std::chrono::system_clock::time_point> finished_wall;
    std::chrono::steady_clock::time_point started_steady;
    std::chrono::steady_clock::time_point finished_steady;
    int percent {0};
    size_t current_job {0};
    std::vector<std::string> messages;
    std::vector<RunErrorEntry> errors;
    size_t error_total {0};
    std::vector<PlanCollision> collisions;
    VerificationSummary verification;
    bool thread_done {false};

    // Owned by the worker once the run starts; the registry touches it only while the run is queued or finished.
    AdmittedExport admitted;
    std::stop_source stop;
    std::jthread thread;

    auto note(std::string text) -> void {
        messages.push_back(bounded(std::move(text), 300));
        if (messages.size() > maximum_run_messages) {
            messages.erase(messages.begin());
        }
    }

    auto add_error(std::string code, std::string text) -> void {
        ++error_total;
        if (errors.size() < maximum_run_errors) {
            errors.push_back(RunErrorEntry {.code = std::move(code), .message = bounded(std::move(text))});
        }
    }

    [[nodiscard]] auto segment_at(const size_t job_index, const size_t chapter_index) -> SegmentRecord* {
        if (job_index >= job_first_segment.size()) {
            return nullptr;
        }
        const size_t end =
            job_index + 1 < job_first_segment.size() ? job_first_segment[job_index + 1] : segments.size();
        const size_t position = job_first_segment[job_index] + chapter_index;
        return position < end ? &segments[position] : nullptr;
    }
};

namespace {

[[nodiscard]] auto counters_of(const std::vector<SegmentRecord>& segments) -> SegmentCounters {
    auto counters = SegmentCounters {.requested = segments.size()};
    for (const SegmentRecord& segment : segments) {
        switch (segment.state) {
        case SegmentState::NotStarted:
            ++counters.not_started;
            break;
        case SegmentState::Running:
            ++counters.running;
            break;
        case SegmentState::Published:
            ++counters.published;
            break;
        case SegmentState::Failed:
        case SegmentState::Collision:
            ++counters.failed;
            break;
        case SegmentState::Cancelled:
            ++counters.cancelled;
            break;
        }
    }
    return counters;
}

// Maps the engine's account of one segment onto the registry's record of it.
auto apply_rendered(SegmentRecord& segment, const RenderedSegment& rendered) -> void {
    segment.publication_method = rendered.publication_method;
    segment.engine_verified = rendered.duration_verified;
    segment.engine_duration_ms = rendered.actual_duration_ms;
    if (rendered.process.state == ProcessExitState::Cancelled) {
        segment.state = SegmentState::Cancelled;
        segment.detail = "Stopped because the run was cancelled.";
    } else if (rendered.publication == PublicationState::Published) {
        segment.state = SegmentState::Published;
        segment.detail.clear();
    } else if (rendered.publication == PublicationState::Collision) {
        segment.state = SegmentState::Collision;
        segment.detail = bounded(rendered.publication_error);
    } else if (rendered.publication == PublicationState::Failed) {
        segment.state = SegmentState::Failed;
        segment.detail = bounded(rendered.publication_error);
    } else if (!rendered.verification_error.empty()) {
        segment.state = SegmentState::Failed;
        segment.detail = bounded(rendered.verification_error);
    } else {
        segment.state = SegmentState::Failed;
        segment.detail =
            bounded(rendered.process.error_message.empty() ? std::string {"ffmpeg did not produce the clip."}
                                                           : rendered.process.error_message);
    }
}

[[nodiscard]] auto rejection(const std::string_view code,
    std::string message,
    const bool retryable,
    std::string hint,
    Json details = Json {}) -> SubmitOutcome {
    return SubmitOutcome {
        .accepted = false,
        .failure = ToolFailure {.code = std::string {code},
            .message = std::move(message),
            .retryable = retryable,
            .hint = std::move(hint),
            .details = std::move(details)},
    };
}

} // namespace

RunRegistry::RunRegistry(const RunLimits limits, ProcessExecutor executor)
    : limits_ {limits}
    , executor_ {std::move(executor)} {
    limits_.active = std::clamp(limits_.active, minimum_active_runs, maximum_active_runs);
    limits_.retained = (std::max)(limits_.retained, size_t {1});
}

RunRegistry::~RunRegistry() {
    shutdown();
}

auto RunRegistry::find_locked(const std::string_view run_id) const -> std::shared_ptr<Run> {
    const auto match =
        std::ranges::find_if(runs_, [run_id](const std::shared_ptr<Run>& run) -> bool { return run->id == run_id; });
    return match == runs_.end() ? nullptr : *match;
}

auto RunRegistry::status_locked(const Run& run) const -> RunStatus {
    auto status = RunStatus {
        .id = run.id,
        .sequence = run.sequence,
        .execution_id = run.execution_id,
        .plan_id = run.plan_id,
        .state = run.state,
        .terminal = is_terminal(run.state),
        .phase = std::string {phase_name(run.phase)},
        .cancel_requested = run.cancel_requested,
        .created_at = iso_time(run.created_wall),
        .counters = counters_of(run.segments),
        .percent = run.percent,
        .planned_duration_ms = run.planned_duration_ms,
        .jobs = run.jobs.size(),
        .messages = run.messages,
        .error_count = run.error_total,
    };
    if (run.started_wall.has_value()) {
        status.started_at = iso_time(*run.started_wall);
        const auto end = status.terminal ? run.finished_steady : std::chrono::steady_clock::now();
        status.elapsed_ms = static_cast<u64>((
            std::max<i64>)(0, std::chrono::duration_cast<std::chrono::milliseconds>(end - run.started_steady).count()));
    }
    if (run.finished_wall.has_value()) {
        status.finished_at = iso_time(*run.finished_wall);
    }
    if (run.state == RunState::Queued) {
        const auto position = std::ranges::find_if(
            waiting_, [&run](const std::shared_ptr<Run>& waiting) -> bool { return waiting.get() == &run; });
        if (position != waiting_.end()) {
            status.queue_position = static_cast<size_t>(position - waiting_.begin()) + 1;
        }
    }
    for (const SegmentRecord& segment : run.segments) {
        if (segment.state == SegmentState::Running && status.current.size() < maximum_current_segments) {
            status.current.push_back(CurrentSegment {
                .request_job_index = segment.request_job_index,
                .chapter_index = segment.chapter_index,
                .name = segment.name,
            });
        }
    }
    if (!run.errors.empty()) {
        status.first_error = run.errors.front();
    }
    return status;
}

auto RunRegistry::submit(RunSubmission submission) -> SubmitOutcome {
    auto clips = size_t {0};
    auto planned_duration = u64 {0};
    for (const ResolvedExportJob& job : submission.jobs) {
        clips += job.segments.size();
        for (const PlannedExportSegment& segment : job.segments) {
            planned_duration += segment.chapter.end_ms - segment.chapter.start_ms;
        }
    }
    if (submission.jobs.empty() || clips == 0) {
        return rejection(error_code::invalid_argument,
            "The export has no clips to create.",
            true,
            "Give at least one job with at least one chapter.");
    }
    {
        const std::lock_guard<std::mutex> lock {mutex_};
        if (closing_) {
            return rejection(error_code::shutting_down,
                "The server is shutting down and accepts no new exports.",
                false,
                "Start a new server session to export.");
        }
        if (runs_.size() + admitting_ >= limits_.retained) {
            return rejection(error_code::run_limit_reached,
                std::format(
                    "This server keeps at most {} exports, finished or not, and that many exist.", limits_.retained),
                false,
                "Finished exports are kept so their results stay readable. Restart the VidChopper server to start "
                "more.");
        }
        if (active_ + waiting_.size() + admitting_ >= limits_.active + limits_.waiting) {
            return rejection(error_code::queue_full,
                std::format("{} exports are running and {} are waiting; the queue is full.", active_, waiting_.size()),
                true,
                "Wait for a running export to finish (poll get_export_status), then start this one again.");
        }
        ++admitting_;
    }
    const auto release_slot = [this]() -> void {
        const std::lock_guard<std::mutex> lock {mutex_};
        --admitting_;
    };

    AdmissionResult admission = admit_create_only_export(submission.jobs,
        CreateOnlyOptions {
            .aggregate_json_path = submission.aggregate_json_path,
            .aggregate_csv_path = submission.aggregate_csv_path,
        });
    if (!admission.ok()) {
        release_slot();
        if (!admission.collisions.empty()) {
            const ToolOutcome failed =
                collision_failure(to_plan_collisions(admission.collisions, submission.identities));
            return SubmitOutcome {.accepted = false, .failure = failed.failure};
        }
        return rejection(error_code::invalid_argument,
            "The export cannot run under the non-destructive policy: "
                + (admission.errors.empty() ? std::string {"admission failed"} : admission.errors.front()),
            false,
            "Plan the export again with plan_export.");
    }

    auto run = std::make_shared<Run>();
    run->plan_id = std::move(submission.plan_id);
    run->jobs = std::move(submission.jobs);
    run->identities = std::move(submission.identities);
    run->execution_id = admission.admitted->execution_id;
    run->planned_duration_ms = planned_duration;
    run->created_wall = std::chrono::system_clock::now();
    for (size_t job_index = 0; job_index < run->jobs.size(); ++job_index) {
        const ResolvedExportJob& job = run->jobs[job_index];
        const size_t request_index =
            job_index < run->identities.size() ? run->identities[job_index].job_index : job_index;
        run->job_first_segment.push_back(run->segments.size());
        run->job_records.push_back(JobRecord {
            .job_index = job_index,
            .request_job_index = request_index,
            .source_path = job.metadata.source_path,
            .source_duration_ms = job.metadata.duration_ms,
            .output_directory = job.output_directory,
            .encoder = job.encoder.display_name,
            .encoder_kind = std::string {encoder_kind_name(job.encoder.kind)},
            .encoder_fallback = job.encoder.used_fallback,
            .clips = job.segments.size(),
        });
        for (const PlannedExportSegment& segment : job.segments) {
            run->segments.push_back(SegmentRecord {
                .job_index = job_index,
                .request_job_index = request_index,
                .chapter_index = segment.chapter_index,
                .name = segment.chapter.name,
                .start_ms = segment.chapter.start_ms,
                .end_ms = segment.chapter.end_ms,
                .output_path = segment.output_path,
            });
        }
    }
    for (const PlannedArtifact& artifact : admission.admitted->artifacts) {
        if (artifact.kind == ArtifactKind::Media) {
            continue;
        }
        const bool of_job =
            artifact.kind == ArtifactKind::JobManifestJson || artifact.kind == ArtifactKind::JobManifestCsv;
        auto record = ArtifactRecord {.kind = artifact_kind_text(artifact.kind), .path = artifact.path};
        if (of_job) {
            record.job_index = artifact.job_index < run->job_records.size()
                ? run->job_records[artifact.job_index].request_job_index
                : artifact.job_index;
        }
        run->artifacts.push_back(std::move(record));
    }
    run->admitted = std::move(*admission.admitted);

    auto accepted_id = std::string {};
    auto late = AdmittedExport {};
    auto shutting_down = false;
    {
        const std::lock_guard<std::mutex> lock {mutex_};
        --admitting_;
        if (closing_) {
            shutting_down = true;
            late = std::move(run->admitted);
        } else {
            do {
                run->id = make_run_id();
            } while (find_locked(run->id) != nullptr);
            run->sequence = next_sequence_++;
            run->note(std::format("Accepted: {} clips reserved.", clips));
            runs_.push_back(run);
            waiting_.push_back(run);
            accepted_id = run->id;
            pump_locked();
        }
    }
    if (shutting_down) {
        late.reservations.release();
        return rejection(error_code::shutting_down,
            "The server is shutting down and accepts no new exports.",
            false,
            "Start a new server session to export.");
    }
    changed_.notify_all();
    return SubmitOutcome {.accepted = true, .run_id = std::move(accepted_id)};
}

auto RunRegistry::pump_locked() -> void {
    while (active_ < limits_.active && !waiting_.empty()) {
        const std::shared_ptr<Run> run = waiting_.front();
        waiting_.erase(waiting_.begin());
        run->state = RunState::Running;
        run->phase = Phase::Encoding;
        run->started_wall = std::chrono::system_clock::now();
        run->started_steady = std::chrono::steady_clock::now();
        run->note("Started.");
        ++active_;
        try {
            run->thread = std::jthread {[this, run]() -> void { execute(run); }};
        } catch (const std::exception& error) {
            --active_;
            run->state = RunState::Failed;
            run->phase = Phase::Finished;
            run->finished_wall = std::chrono::system_clock::now();
            run->finished_steady = std::chrono::steady_clock::now();
            run->thread_done = true;
            run->add_error("INTERNAL_ERROR", std::string {"Could not start a worker thread: "} + error.what());
        }
    }
}

auto RunRegistry::execute(const std::shared_ptr<Run>& run) -> void {
    auto result = CreateOnlyExportResult {};
    auto internal_failure = std::string {};
    try {
        const auto engine = ExportEngine {executor_};
        auto options = ExportRunOptions {};
        options.stop_token = run->stop.get_token();
        options.progress_changed = [this, run](const int percent) -> void {
            {
                const std::lock_guard<std::mutex> lock {mutex_};
                run->percent = std::clamp((std::max)(run->percent, percent), 0, 100);
            }
            changed_.notify_all();
        };
        options.segment_started = [this, run](const size_t job_number,
                                      const size_t,
                                      const size_t segment_number,
                                      const size_t,
                                      const ResolvedExportJob&,
                                      const PlannedExportSegment&) -> void {
            {
                const std::lock_guard<std::mutex> lock {mutex_};
                run->current_job = job_number - 1;
                if (SegmentRecord* const segment = run->segment_at(job_number - 1, segment_number - 1);
                    segment != nullptr) {
                    segment->state = SegmentState::Running;
                }
            }
            changed_.notify_all();
        };
        options.segment_finished = [this, run](const RenderedSegment& rendered) -> void {
            {
                const std::lock_guard<std::mutex> lock {mutex_};
                if (SegmentRecord* const segment = run->segment_at(run->current_job, rendered.chapter_index);
                    segment != nullptr) {
                    apply_rendered(*segment, rendered);
                }
            }
            changed_.notify_all();
        };
        options.message = [this, run](const std::string& text) -> void {
            const std::lock_guard<std::mutex> lock {mutex_};
            run->note(text);
        };
        result = execute_admitted_export(engine, run->jobs, run->admitted, std::move(options));
    } catch (const std::exception& error) {
        internal_failure = std::string {"The export stopped unexpectedly: "} + error.what();
    } catch (...) {
        internal_failure = "The export stopped unexpectedly.";
    }
    finish(run, std::move(result), std::move(internal_failure));
}

auto RunRegistry::finish(
    const std::shared_ptr<Run>& run, CreateOnlyExportResult result, std::string internal_failure) -> void {
    struct Pending {
        size_t segment_position {0};
        MediaCheck check;
        Path ffprobe;
    };
    auto pending = std::vector<Pending> {};
    {
        const std::lock_guard<std::mutex> lock {mutex_};
        // The engine's complete account is authoritative over the live callbacks.
        for (size_t job_index = 0; job_index < result.run.jobs.size() && job_index < run->job_records.size();
             ++job_index) {
            const ExportJobResult& job_result = result.run.jobs[job_index];
            JobRecord& record = run->job_records[job_index];
            record.error = bounded(job_result.error_message);
            record.stopped_early = job_result.stopped_early;
            record.cleanup_error = bounded(job_result.cleanup_error);
            for (const RenderedSegment& rendered : job_result.segments) {
                if (SegmentRecord* const segment = run->segment_at(job_index, rendered.chapter_index);
                    segment != nullptr) {
                    apply_rendered(*segment, rendered);
                }
            }
        }
        for (SegmentRecord& segment : run->segments) {
            if (segment.state == SegmentState::Running) {
                segment.state = SegmentState::Cancelled;
                segment.detail = "Stopped before it finished.";
            }
        }
        run->phase = Phase::Verifying;
        const size_t segment_count = run->segments.size();
        for (size_t position = 0; position < segment_count; ++position) {
            const SegmentRecord& segment = run->segments[position];
            if (segment.state != SegmentState::Published) {
                continue;
            }
            pending.push_back(Pending {
                .segment_position = position,
                .check =
                    MediaCheck {
                        .path = segment.output_path,
                        .expected_duration_ms = segment.end_ms - segment.start_ms,
                    },
                .ffprobe = path_from_utf8(run->jobs[segment.job_index].settings.ffprobe_path),
            });
        }
    }

    // Probing files takes real time, so it happens outside the lock. A cancelled run skips what is left.
    auto verdicts = std::vector<MediaVerdict> {};
    verdicts.reserve(pending.size());
    for (const Pending& item : pending) {
        verdicts.push_back(verify_media_file(item.check, item.ffprobe, executor_, run->stop.get_token()));
    }

    const std::lock_guard<std::mutex> lock {mutex_};
    for (size_t index = 0; index < pending.size(); ++index) {
        SegmentRecord& segment = run->segments[pending[index].segment_position];
        const MediaVerdict& verdict = verdicts[index];
        segment.verification = SegmentVerification {
            .checked = verdict.checked,
            .passed = verdict.passed,
            .actual_duration_ms = verdict.actual_duration_ms,
            .detail = bounded(verdict.detail),
        };
        if (!verdict.checked) {
            ++run->verification.not_checked;
        } else if (verdict.passed) {
            ++run->verification.checked;
            ++run->verification.passed;
        } else {
            ++run->verification.checked;
            ++run->verification.failed;
        }
    }

    const bool cancelled = run->cancel_requested || result.run.cancelled;
    const SegmentCounters counters = counters_of(run->segments);
    const bool all_published = counters.published == counters.requested;
    const bool all_verified = run->verification.failed == 0 && run->verification.not_checked == 0;
    const bool engine_ok = internal_failure.empty() && result.admitted && result.run.ok() && result.manifests.ok()
        && result.late_collisions.empty();
    auto final_state = RunState::Failed;
    if (cancelled) {
        final_state = RunState::Cancelled;
    } else if (engine_ok && all_published && all_verified) {
        final_state = RunState::Succeeded;
    }

    if (!internal_failure.empty()) {
        run->add_error("INTERNAL_ERROR", internal_failure);
    }
    for (const JobRecord& job : run->job_records) {
        if (!job.error.empty()) {
            run->add_error(result.run.exit_code == ExportExitCode::ToolingError ? "TOOL_UNAVAILABLE" : "EXPORT_FAILED",
                std::format("{}: {}", path_to_utf8(job.source_path), job.error));
        }
        if (!job.cleanup_error.empty()) {
            run->note("Cleanup note: " + job.cleanup_error);
        }
    }
    for (const SegmentRecord& segment : run->segments) {
        const auto label = std::format("{} (chapter {})", path_to_utf8(segment.output_path), segment.chapter_index + 1);
        if (segment.state == SegmentState::Collision) {
            run->add_error("OUTPUT_COLLISION", std::format("{}: {}", label, segment.detail));
        } else if (segment.state == SegmentState::Failed) {
            run->add_error(segment.detail.find("Duration verification") != std::string::npos ? "VERIFICATION_FAILED"
                                                                                             : "EXPORT_FAILED",
                std::format("{}: {}", label, segment.detail));
        } else if (segment.state == SegmentState::Published && segment.verification.checked
            && !segment.verification.passed) {
            run->add_error("VERIFICATION_FAILED", std::format("{}: {}", label, segment.verification.detail));
        }
    }
    for (const ArtifactOutcome& outcome : result.manifests.outcomes) {
        const auto match = std::ranges::find_if(run->artifacts, [&outcome](const ArtifactRecord& artifact) -> bool {
            return artifact.path == outcome.artifact.path && artifact.kind == artifact_kind_text(outcome.artifact.kind);
        });
        if (match == run->artifacts.end()) {
            continue;
        }
        match->state = artifact_state_text(outcome.state);
        match->method = outcome.method;
        match->detail = bounded(outcome.detail);
        if (outcome.state != ArtifactState::Created) {
            run->add_error(outcome.state == ArtifactState::Collision ? "OUTPUT_COLLISION" : "MANIFEST_WRITE_FAILED",
                std::format("{}: {}", path_to_utf8(outcome.artifact.path), outcome.detail));
        }
    }
    for (ArtifactRecord& artifact : run->artifacts) {
        if (artifact.state == "pending") {
            artifact.state = "not_created";
        }
    }
    run->collisions = to_plan_collisions(result.late_collisions, run->identities);
    if (final_state == RunState::Failed && run->error_total == 0) {
        run->add_error("EXPORT_FAILED", "The export did not complete; see the clips and manifests for what was made.");
    }

    run->state = final_state;
    run->phase = Phase::Finished;
    run->finished_wall = std::chrono::system_clock::now();
    run->finished_steady = std::chrono::steady_clock::now();
    if (final_state == RunState::Succeeded) {
        run->percent = 100;
    }
    run->note(std::format("Finished: {}. {} of {} clips published.",
        run_state_name(final_state),
        counters.published,
        counters.requested));
    --active_;
    run->thread_done = true;
    pump_locked();
    changed_.notify_all();
}

auto RunRegistry::status(const std::string_view run_id) const -> std::optional<RunStatus> {
    const std::lock_guard<std::mutex> lock {mutex_};
    const std::shared_ptr<Run> run = find_locked(run_id);
    if (!run) {
        return std::nullopt;
    }
    return status_locked(*run);
}

auto RunRegistry::list(const std::optional<RunState> filter,
    const std::string_view cursor,
    const size_t limit) const -> std::optional<ListedRuns> {
    auto before = (std::numeric_limits<u64>::max)();
    if (!cursor.empty()) {
        if (!cursor.starts_with('c') || cursor.size() < 2 || cursor.size() > 19) {
            return std::nullopt;
        }
        before = 0;
        for (const char digit : cursor.substr(1)) {
            if (digit < '0' || digit > '9') {
                return std::nullopt;
            }
            before = before * 10 + static_cast<u64>(digit - '0');
        }
    }
    const std::lock_guard<std::mutex> lock {mutex_};
    auto listed = ListedRuns {};
    auto last_sequence = u64 {0};
    for (auto position = runs_.rbegin(); position != runs_.rend(); ++position) {
        const Run& run = **position;
        if (filter.has_value() && run.state != *filter) {
            continue;
        }
        ++listed.total_matching;
        if (run.sequence >= before) {
            continue;
        }
        if (listed.runs.size() < limit) {
            listed.runs.push_back(status_locked(run));
            last_sequence = run.sequence;
        }
    }
    // The cursor continues below the last run returned, so runs started later never disturb a listing in progress.
    const auto remaining_after = std::ranges::count_if(runs_, [&](const std::shared_ptr<Run>& run) -> bool {
        return run->sequence < last_sequence && (!filter.has_value() || run->state == *filter);
    });
    if (!listed.runs.empty() && remaining_after > 0) {
        listed.next_cursor = "c" + std::to_string(last_sequence);
    }
    return listed;
}

auto RunRegistry::cancel(const std::string_view run_id) -> std::optional<CancelOutcome> {
    auto released = AdmittedExport {};
    auto outcome = CancelOutcome {};
    {
        const std::lock_guard<std::mutex> lock {mutex_};
        const std::shared_ptr<Run> run = find_locked(run_id);
        if (!run) {
            return std::nullopt;
        }
        switch (run->state) {
        case RunState::Queued:
            std::erase(waiting_, run);
            run->state = RunState::Cancelled;
            run->phase = Phase::Finished;
            run->cancel_requested = true;
            run->finished_wall = std::chrono::system_clock::now();
            run->finished_steady = std::chrono::steady_clock::now();
            for (ArtifactRecord& artifact : run->artifacts) {
                artifact.state = "not_created";
            }
            run->note("Cancelled before it started. Nothing was written and its reserved paths were released.");
            released = std::move(run->admitted);
            outcome.changed = true;
            outcome.message = "The run was waiting. It is cancelled and nothing was written.";
            break;
        case RunState::Running:
            run->state = RunState::Cancelling;
            run->cancel_requested = true;
            run->stop.request_stop();
            run->note("Cancellation requested. The running ffmpeg process is being stopped.");
            outcome.changed = true;
            outcome.message = "Cancellation was requested. The run ends as cancelled once ffmpeg has stopped; clips "
                              "that were already finished stay.";
            break;
        case RunState::Cancelling:
            outcome.message = "Cancellation was already requested; the run is stopping.";
            break;
        case RunState::Succeeded:
        case RunState::Failed:
        case RunState::Cancelled:
            outcome.message =
                std::format("The run had already finished ({}); nothing was changed.", run_state_name(run->state));
            break;
        }
        outcome.status = status_locked(*run);
    }
    released.reservations.release();
    changed_.notify_all();
    return outcome;
}

auto RunRegistry::result(const std::string_view run_id,
    const size_t segment_offset,
    const size_t segment_limit) const -> std::optional<RunResult> {
    const std::lock_guard<std::mutex> lock {mutex_};
    const std::shared_ptr<Run> run = find_locked(run_id);
    if (!run) {
        return std::nullopt;
    }
    auto result = RunResult {
        .status = status_locked(*run),
        .jobs = run->job_records,
        .segments_total = run->segments.size(),
        .segment_offset = segment_offset,
        .artifacts = run->artifacts,
        .collisions = run->collisions,
        .errors = run->errors,
        .verification = run->verification,
    };
    for (size_t position = segment_offset; position < run->segments.size() && result.segments.size() < segment_limit;
         ++position) {
        result.segments.push_back(run->segments[position]);
    }
    return result;
}

auto RunRegistry::verification_subject(const std::string_view run_id) const -> std::optional<RunVerificationSubject> {
    const std::lock_guard<std::mutex> lock {mutex_};
    const std::shared_ptr<Run> run = find_locked(run_id);
    if (!run) {
        return std::nullopt;
    }
    auto subject = RunVerificationSubject {.status = status_locked(*run)};
    if (!run->jobs.empty()) {
        subject.ffprobe_executable = path_from_utf8(run->jobs.front().settings.ffprobe_path);
    }
    for (const SegmentRecord& segment : run->segments) {
        subject.clips.push_back(RunVerificationSubject::Clip {
            .request_job_index = segment.request_job_index,
            .chapter_index = segment.chapter_index,
            .name = segment.name,
            .path = segment.output_path,
            .expected_duration_ms = segment.end_ms - segment.start_ms,
            .state = segment.state,
        });
    }
    return subject;
}

auto RunRegistry::occupancy() const -> Occupancy {
    const std::lock_guard<std::mutex> lock {mutex_};
    return Occupancy {.running = active_, .waiting = waiting_.size(), .retained = runs_.size()};
}

auto RunRegistry::wait_for_progress(const std::string_view run_id,
    const RunStatus& baseline,
    const std::chrono::milliseconds timeout,
    const std::stop_token stop_token) const -> std::optional<RunStatus> {
    // A call that returns on every clip would make a long export take dozens of calls. It returns when the state
    // changes (including the end) or a quarter of the work has been done since the baseline; otherwise it waits out
    // the time it was given.
    constexpr auto progress_step = 25;
    std::unique_lock<std::mutex> lock {mutex_};
    const std::shared_ptr<Run> run = find_locked(run_id);
    if (!run) {
        return std::nullopt;
    }
    const auto worth_reporting = [&]() -> bool {
        return closing_ || is_terminal(run->state) || run->state != baseline.state
            || run->percent >= baseline.percent + progress_step;
    };
    changed_.wait_for(lock, stop_token, timeout, worth_reporting);
    return status_locked(*run);
}

auto RunRegistry::wait_until_terminal(
    const std::string_view run_id, const std::chrono::milliseconds timeout) const -> bool {
    std::unique_lock<std::mutex> lock {mutex_};
    return changed_.wait_for(lock, timeout, [&]() -> bool {
        const std::shared_ptr<Run> run = find_locked(run_id);
        return run && is_terminal(run->state);
    });
}

auto RunRegistry::shutdown() -> void {
    const std::lock_guard<std::mutex> serial {shutdown_mutex_};
    auto released = std::vector<AdmittedExport> {};
    auto threads = std::vector<std::jthread> {};
    {
        const std::lock_guard<std::mutex> lock {mutex_};
        closing_ = true;
        for (const std::shared_ptr<Run>& run : waiting_) {
            run->state = RunState::Cancelled;
            run->phase = Phase::Finished;
            run->cancel_requested = true;
            run->finished_wall = std::chrono::system_clock::now();
            run->finished_steady = std::chrono::steady_clock::now();
            for (ArtifactRecord& artifact : run->artifacts) {
                artifact.state = "not_created";
            }
            run->note("Cancelled because the server is shutting down. Nothing was written.");
            released.push_back(std::move(run->admitted));
        }
        waiting_.clear();
        for (const std::shared_ptr<Run>& run : runs_) {
            if (run->state == RunState::Running) {
                run->state = RunState::Cancelling;
                run->cancel_requested = true;
                run->note("Cancellation requested because the server is shutting down.");
            }
            if (run->state == RunState::Cancelling) {
                run->stop.request_stop();
            }
            if (run->thread.joinable()) {
                threads.push_back(std::move(run->thread));
            }
        }
    }
    for (AdmittedExport& admitted : released) {
        admitted.reservations.release();
    }
    changed_.notify_all();
    // Joining waits for every child process to be stopped and reaped: the engine does not return before then.
    threads.clear();
}

} // namespace vidchopper::mcp
