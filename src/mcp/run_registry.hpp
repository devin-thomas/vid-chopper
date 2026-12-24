#pragma once

#include "core/types.hpp"
#include "mcp/plan_store.hpp"
#include "mcp/tool_registry.hpp"
#include "request/request_resolver.hpp"
#include "services/create_only_export.hpp"
#include "services/process_runner.hpp"

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// The in-memory registry and scheduler of ExportRuns (ADR 0006). One registry lives in one MCP server process.
//
// A run is one admitted export: every path it will create is reserved before it is accepted, then it waits in a
// bounded FIFO queue until one of a configurable number of workers is free. Each run executes on its own thread
// and keeps the engine's sequential per-Job, per-segment order; independent runs overlap. Run state follows this
// diagram, and nothing else:
//
//   queued -> running, queued -> cancelled
//   running -> cancelling, running -> succeeded, running -> failed
//   cancelling -> cancelled
//
// Progress is derived from work the engine reports and is never a second state. The registry keeps every run, with
// its immutable terminal result, for the life of the process: nothing is evicted, and a full registry refuses new
// runs with a structured error. Nothing survives a restart.
namespace vidchopper::mcp {

// SPEC section 5 and ADR 0006: default two active runs, configurable from 1 to 8, and a bounded FIFO queue of 16.
inline constexpr auto default_active_runs = size_t {2};
inline constexpr auto minimum_active_runs = size_t {1};
inline constexpr auto maximum_active_runs = size_t {8};
inline constexpr auto default_waiting_runs = size_t {16};
// SPEC section 5: terminal runs are kept for the process lifetime and never evicted, so the registry has a stated
// capacity and a structured error (RUN_LIMIT_REACHED) at that capacity. 256 runs is this implementation's choice.
inline constexpr auto maximum_retained_runs = size_t {256};
inline constexpr auto maximum_run_messages = size_t {20};
inline constexpr auto maximum_run_errors = size_t {50};
inline constexpr auto maximum_run_detail_bytes = size_t {600};
// The allowed difference between a clip's planned and measured duration, as the engine uses it.
inline constexpr auto duration_tolerance_ms = u64 {1000};

struct RunLimits {
    // Runs executing at once.
    size_t active {default_active_runs};
    // Admitted runs waiting for a worker. Beyond this, a start fails with QUEUE_FULL.
    size_t waiting {default_waiting_runs};
    // Runs kept in the registry, running or finished. Beyond this, a start fails with RUN_LIMIT_REACHED.
    size_t retained {maximum_retained_runs};
};

enum class RunState : u8 {
    Queued = 0,
    Running = 1,
    Cancelling = 2,
    Succeeded = 3,
    Failed = 4,
    Cancelled = 5,
};

[[nodiscard]] auto run_state_name(RunState state) noexcept -> std::string_view;
[[nodiscard]] auto parse_run_state(std::string_view name) noexcept -> std::optional<RunState>;
[[nodiscard]] auto is_terminal(RunState state) noexcept -> bool;

enum class SegmentState : u8 {
    NotStarted = 0,
    Running = 1,
    Published = 2,
    Failed = 3,
    Cancelled = 4,
    // The path was taken by someone else before publication. Their file was left untouched.
    Collision = 5,
};

[[nodiscard]] auto segment_state_name(SegmentState state) noexcept -> std::string_view;

// The registry's own check of a published clip, made after the run with a fresh probe of the file on disk.
struct SegmentVerification {
    bool checked {false};
    bool passed {false};
    u64 actual_duration_ms {0};
    std::string detail;
};

struct SegmentRecord {
    // Position within the run's jobs, and the job's position in the original request.
    size_t job_index {0};
    size_t request_job_index {0};
    u16 chapter_index {0};
    std::string name;
    u64 start_ms {0};
    u64 end_ms {0};
    Path output_path;
    SegmentState state {SegmentState::NotStarted};
    std::string detail;
    std::string publication_method;
    // The engine's own duration check, when the settings enable it.
    bool engine_verified {false};
    u64 engine_duration_ms {0};
    SegmentVerification verification;
};

struct JobRecord {
    size_t job_index {0};
    size_t request_job_index {0};
    Path source_path;
    u64 source_duration_ms {0};
    Path output_directory;
    std::string encoder;
    std::string encoder_kind;
    bool encoder_fallback {false};
    size_t clips {0};
    std::string error;
    bool stopped_early {false};
    std::string cleanup_error;
};

struct ArtifactRecord {
    // "media", "job_manifest_json", "job_manifest_csv", "aggregate_json", "aggregate_csv"
    std::string kind;
    Path path;
    std::optional<size_t> job_index;
    // "pending", "created", "not_created", "collision" or "failed"
    std::string state {"pending"};
    std::string method;
    std::string detail;
};

struct RunErrorEntry {
    // A stable code: EXPORT_FAILED, VERIFICATION_FAILED, OUTPUT_COLLISION, MANIFEST_WRITE_FAILED, TOOL_UNAVAILABLE
    // or INTERNAL_ERROR.
    std::string code;
    std::string message;
};

struct SegmentCounters {
    size_t requested {0};
    size_t published {0};
    size_t failed {0};
    size_t cancelled {0};
    size_t not_started {0};
    size_t running {0};
};

struct CurrentSegment {
    size_t request_job_index {0};
    u16 chapter_index {0};
    std::string name;
};

struct RunStatus {
    std::string id;
    u64 sequence {0};
    std::string execution_id;
    std::string plan_id;
    // The export runs in the open window, where the person sees it, and not in this server.
    bool in_window {false};
    RunState state {RunState::Queued};
    bool terminal {false};
    // "queued", "encoding", "verifying" or "finished"
    std::string phase;
    bool cancel_requested {false};
    std::string created_at;
    std::string started_at;
    std::string finished_at;
    u64 elapsed_ms {0};
    // 1 is next to run. Set only while queued.
    std::optional<size_t> queue_position;
    SegmentCounters counters;
    // 0 to 100, never decreasing. 100 does not mean success.
    int percent {0};
    u64 planned_duration_ms {0};
    size_t jobs {0};
    std::vector<CurrentSegment> current;
    std::vector<std::string> messages;
    std::optional<RunErrorEntry> first_error;
    size_t error_count {0};
};

struct VerificationSummary {
    // Published clips that were probed again, and how they came out.
    size_t checked {0};
    size_t passed {0};
    size_t failed {0};
    size_t not_checked {0};
};

struct RunResult {
    RunStatus status;
    std::vector<JobRecord> jobs;
    // The requested page of all segments, in job then chapter order.
    std::vector<SegmentRecord> segments;
    size_t segments_total {0};
    size_t segment_offset {0};
    std::vector<ArtifactRecord> artifacts;
    std::vector<PlanCollision> collisions;
    std::vector<RunErrorEntry> errors;
    VerificationSummary verification;
};

struct ListedRuns {
    std::vector<RunStatus> runs;
    // Pass as the cursor to list the next page, or empty when there is none.
    std::string next_cursor;
    size_t total_matching {0};
};

// What a caller submits: resolved jobs from a plan or a direct request.
struct RunSubmission {
    std::vector<ResolvedExportJob> jobs;
    std::vector<ResolvedJobIdentity> identities;
    std::optional<Path> aggregate_json_path;
    std::optional<Path> aggregate_csv_path;
    // The plan the run was started from, when it was.
    std::string plan_id;
};

struct SubmitOutcome {
    bool accepted {false};
    std::string run_id;
    // Valid when not accepted.
    ToolFailure failure;
};

struct CancelOutcome {
    RunStatus status;
    // True when this call changed the run (queued -> cancelled, or running -> cancelling).
    bool changed {false};
    std::string message;
};

// What verify_outputs needs from a run: the published clips with their planned durations, and the probe tool.
struct RunVerificationSubject {
    RunStatus status;
    struct Clip {
        size_t request_job_index {0};
        u16 chapter_index {0};
        std::string name;
        Path path;
        u64 expected_duration_ms {0};
        SegmentState state {SegmentState::NotStarted};
    };
    std::vector<Clip> clips;
    Path ffprobe_executable;
};

class RunRegistry final {
public:
    RunRegistry(RunLimits limits, ProcessExecutor executor);
    ~RunRegistry();

    RunRegistry(const RunRegistry&) = delete;
    auto operator=(const RunRegistry&) -> RunRegistry& = delete;

    [[nodiscard]] auto limits() const noexcept -> const RunLimits& {
        return limits_;
    }

    // Checks capacity, reserves every output path (all or none) and queues the run. Creates no media. A rejection
    // changes nothing on disk or in the registry.
    [[nodiscard]] auto submit(RunSubmission submission) -> SubmitOutcome;

    [[nodiscard]] auto status(std::string_view run_id) const -> std::optional<RunStatus>;
    [[nodiscard]] auto list(
        std::optional<RunState> filter, std::string_view cursor, size_t limit) const -> std::optional<ListedRuns>;
    // Idempotent: a terminal run is returned as it is. Returns nothing for an unknown id.
    [[nodiscard]] auto cancel(std::string_view run_id) -> std::optional<CancelOutcome>;
    [[nodiscard]] auto result(
        std::string_view run_id, size_t segment_offset, size_t segment_limit) const -> std::optional<RunResult>;
    [[nodiscard]] auto verification_subject(std::string_view run_id) const -> std::optional<RunVerificationSubject>;

    // Counts for get_capabilities.
    struct Occupancy {
        size_t running {0};
        size_t waiting {0};
        size_t retained {0};
    };
    [[nodiscard]] auto occupancy() const -> Occupancy;

    // Long poll: waits until the run differs from `baseline` in a way worth reporting (its state, or progress up by
    // at least 25 points), it is terminal, the server is shutting down, the timeout
    // passes or `stop_token` is stopped, then returns the current status. Returns at once when the run is terminal.
    [[nodiscard]] auto wait_for_progress(std::string_view run_id,
        const RunStatus& baseline,
        std::chrono::milliseconds timeout,
        std::stop_token stop_token) const -> std::optional<RunStatus>;

    // Waits until the run is terminal or the timeout passes. For tests and shutdown.
    [[nodiscard]] auto wait_until_terminal(std::string_view run_id, std::chrono::milliseconds timeout) const -> bool;

    // Stops admission, cancels every queued and running run, waits until their children are reaped and their
    // workers have ended, and keeps whatever clips were completed. Safe to call from any thread and more than
    // once; a second caller waits for the first to finish.
    auto shutdown() -> void;

private:
    struct Run;

    auto pump_locked() -> void;
    auto execute(const std::shared_ptr<Run>& run) -> void;
    auto finish(const std::shared_ptr<Run>& run, CreateOnlyExportResult result, std::string internal_failure) -> void;
    [[nodiscard]] auto find_locked(std::string_view run_id) const -> std::shared_ptr<Run>;
    [[nodiscard]] auto status_locked(const Run& run) const -> RunStatus;

    RunLimits limits_;
    ProcessExecutor executor_;
    mutable std::mutex mutex_;
    mutable std::condition_variable_any changed_;
    std::mutex shutdown_mutex_;
    std::vector<std::shared_ptr<Run>> runs_;
    std::vector<std::shared_ptr<Run>> waiting_;
    size_t active_ {0};
    size_t admitting_ {0};
    u64 next_sequence_ {1};
    bool closing_ {false};
};

} // namespace vidchopper::mcp
