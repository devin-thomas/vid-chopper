#include "services/export_engine.hpp"

#include "core/path_utils.hpp"
#include "services/probe_service.hpp"
#include "services/safe_filesystem.hpp"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace vidchopper {

namespace {

inline constexpr auto duration_tolerance_ms = u64 {1000};

auto record_failure(ExportRunResult& result, const ProcessExitState state) -> void {
    if (state == ProcessExitState::FailedStart) {
        result.exit_code = ExportExitCode::ToolingError;
    } else if (result.exit_code == ExportExitCode::Success) {
        result.exit_code = ExportExitCode::ExportFailure;
    }
    if (state == ProcessExitState::Cancelled) {
        result.cancelled = true;
    }
}

[[nodiscard]] auto make_process_request(const std::vector<std::string>& command,
    const ExportRunOptions& options,
    std::function<void(std::string_view)> progress_output,
    const Path& executable) -> ProcessRequest {
    return ProcessRequest {
        .executable = executable.empty() ? path_from_utf8(command.front()) : executable,
        .arguments = {command.begin() + 1, command.end()},
        .timeout = options.process_timeout,
        .stdout_limit_bytes = options.stdout_limit_bytes,
        .stderr_limit_bytes = options.stderr_limit_bytes,
        .stop_token = options.stop_token,
        .standard_output_chunk = std::move(progress_output),
        .standard_error_chunk = options.process_output,
    };
}

// FFmpeg's own line, "File '<output>' already exists. Exiting.", after which it exits with 0. The same words in a title
// or a file name are printed too, but indented or after "Input #0", never at the start of a line that begins "File '".
[[nodiscard]] auto ffmpeg_refused_existing_output(std::string_view standard_error) -> bool {
    while (!standard_error.empty()) {
        const size_t newline = standard_error.find('\n');
        const std::string_view line = standard_error.substr(0, newline);
        if (line.starts_with("File '") && line.find("' already exists") != std::string_view::npos) {
            return true;
        }
        standard_error.remove_prefix(newline == std::string_view::npos ? standard_error.size() : newline + 1);
    }
    return false;
}

[[nodiscard]] auto bounded_detail(const ProcessResult& process, const size_t limit) -> std::string {
    std::string detail = process.error_message.empty() ? process.standard_error : process.error_message;
    if (detail.size() > limit) {
        detail.resize(limit);
        detail += "... [truncated]";
    }
    return detail;
}

auto add_failure_context(ProcessResult& process,
    const ResolvedExportJob& job,
    const PlannedExportSegment& segment,
    const size_t detail_limit) -> void {
    const std::string detail = bounded_detail(process, detail_limit);
    process.error_message = std::format("ffmpeg executable '{}' failed for source '{}', chapter {}, output '{}' ({}, "
                                        "exit code {})",
        path_to_utf8(path_from_utf8(segment.command.front())),
        path_to_utf8(job.metadata.source_path),
        segment.chapter_index + 1,
        path_to_utf8(segment.output_path),
        process_exit_state_name(process.state),
        process.exit_code);
    if (!detail.empty()) {
        process.error_message += ": " + detail;
    }
}

[[nodiscard]] auto parse_progress_microseconds(const std::string_view line) -> std::optional<u64> {
    constexpr auto out_time_us = std::string_view {"out_time_us="};
    constexpr auto out_time_ms = std::string_view {"out_time_ms="};
    auto value = std::string_view {};
    if (line.starts_with(out_time_us)) {
        value = line.substr(out_time_us.size());
    } else if (line.starts_with(out_time_ms)) {
        // FFmpeg's historical out_time_ms field is also expressed in microseconds.
        value = line.substr(out_time_ms.size());
    } else {
        return std::nullopt;
    }

    auto parsed = u64 {0};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (error != std::errc {} || end != value.data() + value.size()) {
        return std::nullopt;
    }
    return parsed;
}

class ProgressParser final {
public:
    explicit ProgressParser(std::function<void(u64)> callback)
        : callback_ {std::move(callback)} {
    }

    auto consume(const std::string_view chunk) -> void {
        buffer_.append(chunk);
        while (true) {
            const size_t newline = buffer_.find('\n');
            if (newline == std::string::npos) {
                return;
            }

            auto line = std::string_view {buffer_.data(), newline};
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            if (const std::optional<u64> microseconds = parse_progress_microseconds(line); microseconds.has_value()) {
                callback_(*microseconds / 1000);
            }
            buffer_.erase(0, newline + 1);
        }
    }

private:
    std::string buffer_;
    std::function<void(u64)> callback_;
};

[[nodiscard]] auto total_duration(const std::vector<ResolvedExportJob>& jobs) -> u64 {
    auto total = u64 {0};
    for (const ResolvedExportJob& job : jobs) {
        for (const PlannedExportSegment& segment : job.segments) {
            total += segment.chapter.end_ms - segment.chapter.start_ms;
        }
    }
    return total;
}

auto report_progress(const ExportRunOptions& options, const u64 completed_ms, const u64 total_ms) -> void {
    const auto bounded = (std::min)(completed_ms, total_ms);
    if (options.media_time_changed) {
        options.media_time_changed(bounded, total_ms);
    }
    if (!options.progress_changed) {
        return;
    }
    const int percent = total_ms == 0 ? 100 : static_cast<int>((bounded * 100) / total_ms);
    options.progress_changed(percent);
}

struct DurationVerification {
    bool success {true};
    bool verified {false};
    u64 actual_duration_ms {0};
    ProcessResult process;
    std::string error_message;
};

// Probes `media_path` (the final output, or its staged copy before publication) against the planned segment.
[[nodiscard]] auto verify_duration(const ResolvedExportJob& job,
    const PlannedExportSegment& segment,
    const Path& media_path,
    const ProcessExecutor& executor,
    const std::stop_token stop_token,
    const Path& ffprobe_executable) -> DurationVerification {
    if (!job.settings.verify_output_durations) {
        return {};
    }

    ProbeResult probe = ProbeService {executor, ProbeOptions {.local_files_only = job.create_only}}.probe(
        ffprobe_executable, media_path, stop_token);
    if (!probe.ok()) {
        return DurationVerification {
            .success = false,
            .process = std::move(probe.process),
            .error_message = std::format(
                "Duration verification failed for '{}': {}", path_to_utf8(segment.output_path), probe.error_message),
        };
    }

    const u64 expected = segment.chapter.end_ms - segment.chapter.start_ms;
    const u64 actual = probe.metadata.duration_ms;
    const u64 delta = expected > actual ? expected - actual : actual - expected;
    if (delta > duration_tolerance_ms) {
        return DurationVerification {
            .success = false,
            .verified = true,
            .actual_duration_ms = actual,
            .process = std::move(probe.process),
            .error_message = std::format("Duration verification failed for '{}': expected {} ms, observed {} ms.",
                path_to_utf8(segment.output_path),
                expected,
                actual),
        };
    }

    return DurationVerification {
        .verified = true,
        .actual_duration_ms = actual,
        .process = std::move(probe.process),
    };
}

// ---- Create-only publication ------------------------------------------------------------------------------

struct CreateOnlyContext {
    const ExportRunOptions& options;
    const ProcessExecutor& executor;
    const Path& ffmpeg_executable;
    const Path& ffprobe_executable;
    const OutputReservationSet& reservations;
};

// Policy check plus coverage: every segment output must be reserved by the caller.
[[nodiscard]] auto create_only_job_error(
    const ResolvedExportJob& job, const OutputReservationSet& reservations) -> std::string {
    if (std::string error = create_only_policy_error(job); !error.empty()) {
        return error;
    }
    for (const PlannedExportSegment& segment : job.segments) {
        if (!reservations.covers(segment.output_path)) {
            return std::format("The planned output '{}' is not reserved.", path_to_utf8(segment.output_path));
        }
    }
    return {};
}

struct CreateOnlySegment {
    RenderedSegment rendered;
    ProcessExitState verification_state {ProcessExitState::Success};
    bool succeeded {false};
};

// Renders one segment into the job's private staging directory and publishes it with a no-replace operation.
// Staged files are removed unless they were published; removal problems accumulate in `cleanup_error`.
[[nodiscard]] auto render_create_only_segment(const CreateOnlyContext& context,
    const ResolvedExportJob& job,
    const PlannedExportSegment& segment,
    const Path& staging_directory,
    std::function<void(std::string_view)> progress_output,
    std::string& cleanup_error) -> CreateOnlySegment {
    const Path staged = staging_directory
        / (std::to_string(segment.chapter_index + 1) + "-" + random_hex(6)
            + path_to_utf8(segment.output_path.extension()));
    auto command = segment.command;
    command.back() = path_to_utf8(staged);

    auto outcome = CreateOnlySegment {};
    ProcessResult process = context.executor(
        make_process_request(command, context.options, std::move(progress_output), context.ffmpeg_executable));
    if (process.ok() && ffmpeg_refused_existing_output(process.standard_error)) {
        process.error_message = std::format("ffmpeg did not write '{}' because the file already exists (exit code {}).",
            path_to_utf8(staged),
            process.exit_code);
        process.state = ProcessExitState::NonzeroExit;
    }

    auto verification = DurationVerification {};
    outcome.succeeded = process.ok();
    if (outcome.succeeded) {
        verification = verify_duration(
            job, segment, staged, context.executor, context.options.stop_token, context.ffprobe_executable);
        outcome.succeeded = verification.success;
        outcome.verification_state = verification.process.state;
    } else {
        add_failure_context(process, job, segment, context.options.stderr_limit_bytes);
    }

    outcome.rendered = RenderedSegment {
        .source_path = job.metadata.source_path,
        .chapter_index = segment.chapter_index,
        .chapter_name = segment.chapter.name,
        .output_path = segment.output_path,
        .process = std::move(process),
        .duration_verified = verification.verified,
        .actual_duration_ms = verification.actual_duration_ms,
        .verification_error = std::move(verification.error_message),
        .publication = PublicationState::NotPublished,
    };

    if (outcome.succeeded) {
        const Path target = context.reservations.resolved_path(segment.output_path);
        const PublishResult published = publish_no_replace(staged, target);
        outcome.rendered.publication_method = published.method;
        switch (published.status) {
        case PublishStatus::Published:
            outcome.rendered.publication = PublicationState::Published;
            if (!published.staged_name_removed) {
                cleanup_error += published.detail + " ";
            }
            return outcome;
        case PublishStatus::TargetExists:
            outcome.rendered.publication = PublicationState::Collision;
            outcome.rendered.publication_error = std::format(
                "'{}' appeared before publication and was left unchanged. The finished render was discarded.",
                path_to_utf8(segment.output_path));
            outcome.rendered.collision = OutputCollision {
                .artifact =
                    PlannedArtifact {
                        .path = segment.output_path,
                        .kind = ArtifactKind::Media,
                        .chapter_index = segment.chapter_index,
                    },
                .reason = CollisionReason::LatePublication,
                .detail = outcome.rendered.publication_error,
            };
            break;
        case PublishStatus::Unsupported:
        case PublishStatus::Failed:
            outcome.rendered.publication = PublicationState::Failed;
            outcome.rendered.publication_error = std::format(
                "Could not publish '{}' without replacing: {}", path_to_utf8(segment.output_path), published.detail);
            break;
        }
        outcome.succeeded = false;
    }

    // Only a file inside the directory this run created exclusively.
    if (const std::string remove_error = remove_owned_file(staged, EntryIdentity {}); !remove_error.empty()) {
        cleanup_error += remove_error + " ";
    }
    return outcome;
}

} // namespace

auto RenderedSegment::ok() const noexcept -> bool {
    return process.ok() && verification_error.empty() && publication_error.empty();
}

auto ExportJobResult::ok() const noexcept -> bool {
    if (!error_message.empty() || stopped_early) {
        return false;
    }
    for (const RenderedSegment& segment : segments) {
        if (!segment.ok()) {
            return false;
        }
    }
    return true;
}

auto ExportRunResult::ok() const noexcept -> bool {
    return exit_code == ExportExitCode::Success && !cancelled;
}

auto create_only_policy_error(const ResolvedExportJob& job) -> std::string {
    if (!job.create_only) {
        return "The job was not planned for the create-only policy.";
    }
    if (!job.settings.extra_ffmpeg_args.empty()) {
        return "The create-only policy does not accept extra FFmpeg arguments.";
    }
    if (job.segments.empty()) {
        return "Export job has no planned segments.";
    }
    for (const PlannedExportSegment& segment : job.segments) {
        const std::vector<std::string>& command = segment.command;
        if (command.size() < 4 || command[1] != "-n") {
            return "A create-only command must refuse existing outputs with -n.";
        }
        if (std::ranges::find(command, "-y") != command.end()) {
            return "A create-only command must never contain -y.";
        }
        const auto input = std::ranges::find(command, "-i");
        const auto whitelist = std::ranges::find(command, "-protocol_whitelist");
        if (input == command.end() || whitelist == command.end() || whitelist + 1 == command.end()
            || *(whitelist + 1) != "file" || whitelist > input) {
            return "A create-only command must restrict FFmpeg to the local file protocol before its input.";
        }
        if (command.back() != path_to_utf8(segment.output_path)) {
            return "A create-only command must end with the planned output path.";
        }
        if (segment.output_path.extension().empty()) {
            return std::format("The planned output '{}' has no extension.", path_to_utf8(segment.output_path));
        }
    }
    return {};
}

ExportEngine::ExportEngine(ProcessExecutor executor)
    : executor_ {std::move(executor)}
    , tool_resolver_ {ToolDiscoveryOptions {.executor = executor_}}
    , validate_tools_ {is_default_process_executor(executor_)} {
}

auto ExportEngine::run(
    const std::vector<ResolvedExportJob>& jobs, const ExportRunOptions& options) const -> ExportRunResult {
    auto result = ExportRunResult {};
    result.jobs.reserve(jobs.size());
    const u64 batch_duration_ms = total_duration(jobs);
    auto completed_duration_ms = u64 {0};
    result.execution_id = options.execution_id;
    const bool create_only = options.publication == PublicationPolicy::CreateOnly;
    if (create_only && (options.execution_id.empty() || options.reservations == nullptr)) {
        // Fail closed: create-only publication without an execution id or admitted reservations would be unguarded.
        for (const ResolvedExportJob& job : jobs) {
            result.jobs.push_back(ExportJobResult {
                .source_path = job.metadata.source_path,
                .error_message = "A create-only run needs an execution id and reserved outputs.",
            });
        }
        result.exit_code = ExportExitCode::ExportFailure;
        return result;
    }
    report_progress(options, 0, batch_duration_ms);

    for (const ResolvedExportJob& job : jobs) {
        const bool stop_on_first_error = job.settings.stop_on_first_error;
        auto job_result = ExportJobResult {.source_path = job.metadata.source_path};
        job_result.segments.reserve(job.segments.size());

        if (job.segments.empty()) {
            job_result.error_message = "Export job has no planned segments.";
            result.exit_code = ExportExitCode::ExportFailure;
            result.jobs.push_back(std::move(job_result));
            if (stop_on_first_error) {
                result.stopped_early = result.jobs.size() < jobs.size();
                break;
            }
            continue;
        }

        for (const PlannedExportSegment& segment : job.segments) {
            if (segment.command.empty()) {
                job_result.error_message = "Export job contains an empty planned command.";
                result.exit_code = ExportExitCode::ExportFailure;
                break;
            }
        }
        if (!job_result.error_message.empty()) {
            result.jobs.push_back(std::move(job_result));
            if (stop_on_first_error) {
                result.stopped_early = result.jobs.size() < jobs.size();
                break;
            }
            continue;
        }

        Path ffmpeg_executable = path_from_utf8(job.settings.ffmpeg_path);
        Path ffprobe_executable = path_from_utf8(job.settings.ffprobe_path);
        if (validate_tools_) {
            const ToolDiscoveryResult tools = tool_resolver_.resolve_pair(ffmpeg_executable, ffprobe_executable);
            if (!tools.ok()) {
                job_result.error_message = "Media tool discovery failed: " + tools.failure_reason;
                result.exit_code = ExportExitCode::ToolingError;
                result.jobs.push_back(std::move(job_result));
                if (stop_on_first_error) {
                    result.stopped_early = result.jobs.size() < jobs.size();
                    break;
                }
                continue;
            }
            ffmpeg_executable = tools.ffmpeg.selected_path;
            ffprobe_executable = tools.ffprobe.selected_path;
            if (options.message) {
                for (const std::string& warning : tools.warnings) {
                    options.message(warning);
                }
            }
        }

        auto directory_error = std::error_code {};
        std::filesystem::create_directories(job.output_directory, directory_error);
        if (directory_error) {
            job_result.error_message = "Failed to create output directory: " + directory_error.message();
            if (result.exit_code == ExportExitCode::Success) {
                result.exit_code = ExportExitCode::ExportFailure;
            }
            result.jobs.push_back(std::move(job_result));
            if (stop_on_first_error) {
                result.stopped_early = true;
                break;
            }
            continue;
        }

        auto staging_directory = Path {};
        auto staging_identity = EntryIdentity {};
        if (create_only) {
            auto create_only_error = create_only_job_error(job, *options.reservations);
            if (create_only_error.empty()) {
                staging_directory = options.reservations->resolved_path(job.segments.front().output_path).parent_path()
                    / (".vidchopper-stage-" + options.execution_id + "-" + std::to_string(result.jobs.size() + 1) + "-"
                        + random_hex(4));
                const CreateResult created = create_directory_exclusive(staging_directory);
                if (created.status != CreateStatus::Created) {
                    create_only_error = std::format(
                        "Could not create private staging '{}': {}", path_to_utf8(staging_directory), created.detail);
                }
                staging_identity = created.identity;
            }
            if (!create_only_error.empty()) {
                job_result.error_message = std::move(create_only_error);
                result.exit_code = ExportExitCode::ExportFailure;
                result.jobs.push_back(std::move(job_result));
                if (stop_on_first_error) {
                    result.stopped_early = result.jobs.size() < jobs.size();
                    break;
                }
                continue;
            }
        }

        for (auto index = size_t {0}; index < job.segments.size(); ++index) {
            const PlannedExportSegment& segment = job.segments[index];
            const u64 segment_duration_ms = segment.chapter.end_ms - segment.chapter.start_ms;
            if (options.segment_started) {
                options.segment_started(
                    result.jobs.size() + 1, jobs.size(), index + 1, job.segments.size(), job, segment);
            }

            if (options.stop_token.stop_requested()) {
                auto cancelled = RenderedSegment {
                    .source_path = job.metadata.source_path,
                    .chapter_index = segment.chapter_index,
                    .chapter_name = segment.chapter.name,
                    .output_path = segment.output_path,
                    .process =
                        ProcessResult {
                            .state = ProcessExitState::Cancelled,
                            .error_message = "Export cancellation was requested.",
                        },
                };
                job_result.segments.push_back(std::move(cancelled));
                if (options.segment_finished) {
                    options.segment_finished(job_result.segments.back());
                }
                record_failure(result, ProcessExitState::Cancelled);
                job_result.stopped_early = index + 1 < job.segments.size();
                result.stopped_early = job_result.stopped_early || result.jobs.size() + 1 < jobs.size();
                break;
            }

            if (create_only) {
                auto create_only_parser = ProgressParser {
                    [&options, &completed_duration_ms, batch_duration_ms, segment_duration_ms](const u64 elapsed_ms) {
                        report_progress(options,
                            completed_duration_ms + (std::min)(elapsed_ms, segment_duration_ms),
                            batch_duration_ms);
                    }};
                CreateOnlySegment produced = render_create_only_segment(
                    CreateOnlyContext {
                        options, executor_, ffmpeg_executable, ffprobe_executable, *options.reservations},
                    job,
                    segment,
                    staging_directory,
                    [&create_only_parser](const std::string_view chunk) { create_only_parser.consume(chunk); },
                    job_result.cleanup_error);
                if (!produced.succeeded) {
                    record_failure(result,
                        produced.rendered.process.ok() ? produced.verification_state : produced.rendered.process.state);
                }
                job_result.segments.push_back(std::move(produced.rendered));
                if (options.segment_finished) {
                    options.segment_finished(job_result.segments.back());
                }
                completed_duration_ms += segment_duration_ms;
                report_progress(options, completed_duration_ms, batch_duration_ms);

                const bool was_cancelled = job_result.segments.back().process.state == ProcessExitState::Cancelled
                    || produced.verification_state == ProcessExitState::Cancelled;
                if (was_cancelled || (!produced.succeeded && stop_on_first_error)) {
                    result.cancelled = result.cancelled || was_cancelled;
                    job_result.stopped_early = index + 1 < job.segments.size();
                    result.stopped_early = job_result.stopped_early || result.jobs.size() + 1 < jobs.size();
                    break;
                }
                continue;
            }

            auto path_error = std::error_code {};
            const bool output_exists = std::filesystem::exists(segment.output_path, path_error);
            if (path_error) {
                job_result.error_message = "Could not inspect planned output '" + path_to_utf8(segment.output_path)
                    + "': " + path_error.message();
                result.exit_code = ExportExitCode::ExportFailure;
                break;
            }
            if (output_exists && job.settings.overwrite_mode == OverwriteMode::Skip) {
                auto skipped = RenderedSegment {
                    .source_path = job.metadata.source_path,
                    .chapter_index = segment.chapter_index,
                    .chapter_name = segment.chapter.name,
                    .output_path = segment.output_path,
                    .process = ProcessResult {.state = ProcessExitState::Success},
                    .skipped = true,
                };
                if (options.message) {
                    options.message("Skipping existing output: " + path_to_utf8(segment.output_path));
                }
                job_result.segments.push_back(std::move(skipped));
                if (options.segment_finished) {
                    options.segment_finished(job_result.segments.back());
                }
                completed_duration_ms += segment_duration_ms;
                report_progress(options, completed_duration_ms, batch_duration_ms);
                continue;
            }
            auto confirmed_overwrite = false;
            if (output_exists && job.settings.overwrite_mode == OverwriteMode::Ask) {
                if (options.confirm_overwrite) {
                    confirmed_overwrite = options.confirm_overwrite(segment.output_path);
                }
                if (!confirmed_overwrite && options.confirm_overwrite) {
                    auto declined = RenderedSegment {
                        .source_path = job.metadata.source_path,
                        .chapter_index = segment.chapter_index,
                        .chapter_name = segment.chapter.name,
                        .output_path = segment.output_path,
                        .process = ProcessResult {.state = ProcessExitState::Success},
                        .skipped = true,
                    };
                    if (options.message) {
                        options.message("Leaving existing output: " + path_to_utf8(segment.output_path));
                    }
                    job_result.segments.push_back(std::move(declined));
                    if (options.segment_finished) {
                        options.segment_finished(job_result.segments.back());
                    }
                    completed_duration_ms += segment_duration_ms;
                    report_progress(options, completed_duration_ms, batch_duration_ms);
                    continue;
                }
                if (!confirmed_overwrite) {
                    auto refused = RenderedSegment {
                        .source_path = job.metadata.source_path,
                        .chapter_index = segment.chapter_index,
                        .chapter_name = segment.chapter.name,
                        .output_path = segment.output_path,
                        .process =
                            ProcessResult {
                                .state = ProcessExitState::NonzeroExit,
                                .error_message = std::format(
                                    "Existing output '{}' was not written because overwrite mode is Ask. Choose Skip "
                                    "to leave it or Overwrite to replace it.",
                                    path_to_utf8(segment.output_path)),
                            },
                    };
                    record_failure(result, ProcessExitState::NonzeroExit);
                    if (options.message) {
                        options.message(refused.process.error_message);
                    }
                    job_result.segments.push_back(std::move(refused));
                    if (options.segment_finished) {
                        options.segment_finished(job_result.segments.back());
                    }
                    completed_duration_ms += segment_duration_ms;
                    report_progress(options, completed_duration_ms, batch_duration_ms);
                    if (stop_on_first_error) {
                        job_result.stopped_early = index + 1 < job.segments.size();
                        result.stopped_early = job_result.stopped_early || result.jobs.size() + 1 < jobs.size();
                        break;
                    }
                    continue;
                }
            }
            if (output_exists && options.message) {
                options.message(
                    "Existing output will use the configured overwrite policy: " + path_to_utf8(segment.output_path));
            }

            auto parser = ProgressParser {[&options, &completed_duration_ms, batch_duration_ms, segment_duration_ms](
                                              const u64 elapsed_ms) {
                report_progress(
                    options, completed_duration_ms + (std::min)(elapsed_ms, segment_duration_ms), batch_duration_ms);
            }};
            auto command = segment.command;
            if (confirmed_overwrite && command.size() > 1 && command[1] == "-n") {
                command[1] = "-y";
            }
            ProcessResult process = executor_(make_process_request(
                command,
                options,
                [&parser](const std::string_view chunk) { parser.consume(chunk); },
                ffmpeg_executable));
            if (process.ok() && ffmpeg_refused_existing_output(process.standard_error)) {
                process.error_message =
                    std::format("ffmpeg did not write '{}' because the file already exists (exit code {}).",
                        path_to_utf8(segment.output_path),
                        process.exit_code);
                process.state = ProcessExitState::NonzeroExit;
            }
            bool succeeded = process.ok();
            auto verification = DurationVerification {};
            if (succeeded) {
                verification = verify_duration(
                    job, segment, segment.output_path, executor_, options.stop_token, ffprobe_executable);
                succeeded = verification.success;
                if (!succeeded) {
                    record_failure(result, verification.process.state);
                }
            } else {
                record_failure(result, process.state);
                add_failure_context(process, job, segment, options.stderr_limit_bytes);
            }

            job_result.segments.push_back(RenderedSegment {
                .source_path = job.metadata.source_path,
                .chapter_index = segment.chapter_index,
                .chapter_name = segment.chapter.name,
                .output_path = segment.output_path,
                .process = std::move(process),
                .duration_verified = verification.verified,
                .actual_duration_ms = verification.actual_duration_ms,
                .verification_error = std::move(verification.error_message),
                .overwrote_existing =
                    output_exists && (job.settings.overwrite_mode == OverwriteMode::Overwrite || confirmed_overwrite),
            });
            if (options.segment_finished) {
                options.segment_finished(job_result.segments.back());
            }

            completed_duration_ms += segment_duration_ms;
            report_progress(options, completed_duration_ms, batch_duration_ms);

            const bool cancelled = job_result.segments.back().process.state == ProcessExitState::Cancelled
                || verification.process.state == ProcessExitState::Cancelled;
            if (cancelled) {
                result.cancelled = true;
                job_result.stopped_early = index + 1 < job.segments.size();
                result.stopped_early = job_result.stopped_early || result.jobs.size() + 1 < jobs.size();
                break;
            }
            if (!succeeded && stop_on_first_error) {
                job_result.stopped_early = index + 1 < job.segments.size();
                result.stopped_early = job_result.stopped_early || result.jobs.size() + 1 < jobs.size();
                break;
            }
        }

        if (create_only) {
            // The staging directory is empty unless a removal failed; rmdir never removes contents.
            if (const std::string staging_error = remove_owned_directory(staging_directory, staging_identity);
                !staging_error.empty()) {
                job_result.cleanup_error += staging_error;
            }
        }

        const bool stopped = result.cancelled || (stop_on_first_error && !job_result.ok());
        result.jobs.push_back(std::move(job_result));
        if (stopped) {
            break;
        }
    }

    if (!result.cancelled) {
        report_progress(options, batch_duration_ms, batch_duration_ms);
    }
    return result;
}

} // namespace vidchopper
