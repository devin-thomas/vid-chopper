#pragma once

#include "core/models.hpp"
#include "services/output_reservation.hpp"
#include "services/process_runner.hpp"
#include "services/tool_discovery.hpp"

#include <chrono>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

enum class ExportExitCode : u8 {
    Success = 0,
    ExportFailure = 2,
    ToolingError = 3,
};

struct PlannedExportSegment {
    ChapterSegment chapter;
    u16 chapter_index {0};
    Path output_path;
    std::vector<std::string> command;

    [[nodiscard]] auto operator==(const PlannedExportSegment&) const -> bool = default;
};

// How finished renders reach their final names.
enum class PublicationPolicy : u8 {
    // The job's OverwriteMode decides: Ask, Overwrite and Skip behave as they always have (GUI, ordinary CLI).
    LegacyOverwriteMode = 0,
    // Render into private staging beside the destination and publish with a no-replace operation. Nothing that
    // exists is ever replaced, skipped or renamed; a collision is reported.
    CreateOnly = 1,
};

enum class PublicationState : u8 {
    NotApplicable = 0,
    Published = 1,
    // Something appeared at the final path before publication. It was left untouched.
    Collision = 2,
    // The render or its verification failed; nothing was published.
    NotPublished = 3,
    // The finished render could not be published (unsupported filesystem or an operating-system error).
    Failed = 4,
};

struct ResolvedExportJob {
    VideoMetadata metadata;
    std::optional<Path> chapter_source_path;
    bool uses_embedded_chapters {false};
    Path output_directory;
    ExportSettings settings;
    EncoderEnvironment environment;
    EncoderSelection encoder_selection;
    ResolvedEncoder encoder;
    std::vector<PlannedExportSegment> segments;
    // Planned under the create-only policy: `-n`, local files only, no extra FFmpeg arguments.
    bool create_only {false};

    [[nodiscard]] auto operator==(const ResolvedExportJob&) const -> bool = default;
};

struct RenderedSegment {
    Path source_path;
    u16 chapter_index {0};
    std::string chapter_name;
    Path output_path;
    ProcessResult process;
    bool duration_verified {false};
    u64 actual_duration_ms {0};
    std::string verification_error;
    bool skipped {false};
    bool overwrote_existing {false};
    PublicationState publication {PublicationState::NotApplicable};
    // The native operation that published the file, for example "renameat2(RENAME_NOREPLACE)".
    std::string publication_method;
    std::string publication_error;
    std::optional<OutputCollision> collision;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

struct ExportJobResult {
    Path source_path;
    std::vector<RenderedSegment> segments;
    std::string error_message;
    bool stopped_early {false};
    // Staging that could not be removed. Informational: it never changes ok().
    std::string cleanup_error;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

struct ExportRunOptions {
    std::chrono::milliseconds process_timeout {std::chrono::hours {24}};
    size_t stdout_limit_bytes {1024 * 1024};
    size_t stderr_limit_bytes {4096};
    std::stop_token stop_token;
    std::function<void(int)> progress_changed;
    // The same progress in media time (done, total), for a caller that shows more than whole percents.
    std::function<void(u64, u64)> media_time_changed;
    std::function<void(std::string_view)> process_output;
    std::function<void(size_t, size_t, size_t, size_t, const ResolvedExportJob&, const PlannedExportSegment&)>
        segment_started;
    std::function<void(const RenderedSegment&)> segment_finished;
    std::function<void(const std::string&)> message;
    // Empty means Ask cannot prompt. Existing files then fail instead of being reported as exported.
    std::function<bool(const Path&)> confirm_overwrite;
    PublicationPolicy publication {PublicationPolicy::LegacyOverwriteMode};
    // CreateOnly only: names this run's private staging. Must be unique per run.
    std::string execution_id;
    // CreateOnly only: reservations covering every segment output. The caller keeps them alive for the run.
    const OutputReservationSet* reservations {nullptr};
};

struct ExportRunResult {
    std::vector<ExportJobResult> jobs;
    ExportExitCode exit_code {ExportExitCode::Success};
    bool stopped_early {false};
    bool cancelled {false};
    std::string execution_id;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

// Empty when every command of `job` is what the create-only policy allows: planned with create_only, `-n` and never
// `-y`, local files only, ending in the planned output, no extra FFmpeg arguments. Otherwise the reason.
[[nodiscard]] auto create_only_policy_error(const ResolvedExportJob& job) -> std::string;

class ExportEngine final {
public:
    explicit ExportEngine(ProcessExecutor executor = run_process);

    [[nodiscard]] auto run(
        const std::vector<ResolvedExportJob>& jobs, const ExportRunOptions& options = {}) const -> ExportRunResult;

private:
    ProcessExecutor executor_;
    MediaToolResolver tool_resolver_;
    bool validate_tools_ {false};
};

} // namespace vidchopper
