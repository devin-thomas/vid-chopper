#include "request/request_resolver.hpp"

#include "core/path_utils.hpp"
#include "request/chapter_config.hpp"
#include "request/chapter_source_selection.hpp"
#include "request/settings_resolution.hpp"
#include "services/export_planner.hpp"
#include "services/probe_service.hpp"

#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace vidchopper {

namespace {

constexpr auto inline_origin = std::string_view {"inline chapters"};

struct FileStamp {
    u64 size_bytes {0};
    i64 modified_ticks {0};
};

[[nodiscard]] auto file_stamp(const Path& path) -> FileStamp {
    auto stamp = FileStamp {};
    auto error = std::error_code {};
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (!error) {
        stamp.size_bytes = static_cast<u64>(size);
    }
    const std::filesystem::file_time_type modified = std::filesystem::last_write_time(path, error);
    if (!error) {
        stamp.modified_ticks = static_cast<i64>(modified.time_since_epoch().count());
    }
    return stamp;
}

[[nodiscard]] auto is_regular_file_path(const Path& path) -> bool {
    auto error = std::error_code {};
    const bool regular = std::filesystem::is_regular_file(path, error);
    return !error && regular;
}

auto report(RequestDiagnostics& diagnostics,
    const DiagnosticBounds& bounds,
    const RequestErrorCode code,
    std::string message,
    const std::optional<size_t> job_index = std::nullopt) -> void {
    add_diagnostic(
        diagnostics, RequestDiagnostic {.code = code, .message = std::move(message), .job_index = job_index}, bounds);
}

auto check_path(RequestDiagnostics& diagnostics,
    const DiagnosticBounds& bounds,
    const std::string_view label,
    const Path& path,
    const bool must_be_file,
    const std::optional<size_t> job_index) -> void {
    if (path.empty() || !path.is_absolute()) {
        report(diagnostics,
            bounds,
            RequestErrorCode::InvalidArgument,
            std::format("{} must be an absolute local path: {}", label, path_to_utf8(path)),
            job_index);
        return;
    }
    if (must_be_file && !is_regular_file_path(path)) {
        report(diagnostics,
            bounds,
            RequestErrorCode::SourceUnavailable,
            std::format("{} is not an existing regular file: {}", label, path_to_utf8(path)),
            job_index);
    }
}

auto check_job_request(const JobRequest& job,
    const size_t job_index,
    const ResolveOptions& options,
    RequestDiagnostics& diagnostics) -> void {
    const DiagnosticBounds& bounds = options.bounds;
    for (const std::string& problem : validate_settings_overrides(job.settings)) {
        report(diagnostics,
            bounds,
            RequestErrorCode::InvalidSettings,
            std::format("jobs[{}].settings: {}", job_index, problem),
            job_index);
    }

    if (const auto* const inline_source = std::get_if<InlineChapterSource>(&job.chapter_source);
        inline_source != nullptr && inline_source->document.empty()) {
        report(diagnostics,
            bounds,
            RequestErrorCode::InvalidChapterSource,
            std::format("jobs[{}].chapter_source: inline chapters must not be empty.", job_index),
            job_index);
    }

    if (!options.strict_local_paths) {
        return;
    }

    check_path(diagnostics, bounds, std::format("jobs[{}].source", job_index), job.source_path, true, job_index);
    if (const auto* const file_source = std::get_if<FileChapterSource>(&job.chapter_source); file_source != nullptr) {
        check_path(
            diagnostics, bounds, std::format("jobs[{}].chapter_source", job_index), file_source->path, true, job_index);
    }
    if (job.output_directory.has_value()) {
        check_path(diagnostics,
            bounds,
            std::format("jobs[{}].output_directory", job_index),
            *job.output_directory,
            false,
            job_index);
    }
}

[[nodiscard]] auto chapter_source_identity(
    const ChapterSourceRequest& chapter_source, std::string document_digest) -> ResolvedChapterSourceIdentity {
    auto identity = ResolvedChapterSourceIdentity {
        .kind = chapter_source_kind(chapter_source),
        .document_digest = std::move(document_digest),
    };
    if (const auto* const file_source = std::get_if<FileChapterSource>(&chapter_source); file_source != nullptr) {
        const FileStamp stamp = file_stamp(file_source->path);
        identity.path = file_source->path;
        identity.size_bytes = stamp.size_bytes;
        identity.modified_ticks = stamp.modified_ticks;
    }
    return identity;
}

auto copy_chapter_diagnostics(const ChapterConfigLoadResult& config,
    const size_t job_index,
    const DiagnosticBounds& bounds,
    RequestDiagnostics& diagnostics) -> void {
    for (RequestDiagnostic entry : config.diagnostics.entries) {
        entry.job_index = job_index;
        add_diagnostic(diagnostics, std::move(entry), bounds);
    }
    diagnostics.omitted_count += config.diagnostics.omitted_count;
}

} // namespace

auto RequestResolution::ok() const noexcept -> bool {
    return diagnostics.empty();
}

auto BatchExpansion::ok() const noexcept -> bool {
    return diagnostics.empty();
}

auto expand_batch_request(
    const BatchRequest& batch, const RequestEnvironment& environment, const ResolveOptions& options) -> BatchExpansion {
    auto expansion = BatchExpansion {};
    const DiagnosticBounds& bounds = options.bounds;
    if (options.strict_local_paths) {
        check_path(expansion.diagnostics, bounds, "batch.source", batch.source_path, false, std::nullopt);
        if (batch.chapter_source_path.has_value()) {
            check_path(
                expansion.diagnostics, bounds, "batch.chapter_source", *batch.chapter_source_path, false, std::nullopt);
        }
        if (batch.output_directory.has_value()) {
            check_path(
                expansion.diagnostics, bounds, "batch.output_directory", *batch.output_directory, false, std::nullopt);
        }
        if (!expansion.diagnostics.empty()) {
            return expansion;
        }
    }

    const BatchResolution resolved = resolve_batch(BatchResolveRequest {
        .source_path = batch.source_path,
        .chapter_source_path = batch.chapter_source_path,
        .use_embedded_chapters = batch.use_embedded_chapters,
        .directory_scanner = environment.directory_scanner,
    });
    if (!resolved.ok()) {
        for (const std::string& error : resolved.errors) {
            report(expansion.diagnostics, bounds, RequestErrorCode::BatchPairing, error);
        }
        return expansion;
    }

    expansion.request.jobs.reserve(resolved.jobs.size());
    for (const BatchJob& job : resolved.jobs) {
        auto chapter_source = ChapterSourceRequest {EmbeddedChapterSource {}};
        if (!batch.use_embedded_chapters) {
            if (!job.chapter_config_path.has_value()) {
                report(expansion.diagnostics,
                    bounds,
                    RequestErrorCode::BatchPairing,
                    "Resolved batch job is missing a ChapterFile: " + path_to_utf8(job.source_path));
                return expansion;
            }
            chapter_source = FileChapterSource {.path = *job.chapter_config_path};
        }
        expansion.request.jobs.push_back(JobRequest {
            .source_path = job.source_path,
            .chapter_source = std::move(chapter_source),
            .output_directory = batch.output_directory,
            .settings = batch.settings,
        });
    }
    return expansion;
}

auto resolve_export_request(const ExportRequest& request,
    const ExportSettings& base_settings,
    const RequestEnvironment& environment,
    const ResolveOptions& options) -> RequestResolution {
    auto resolution = RequestResolution {};
    const DiagnosticBounds& bounds = options.bounds;
    if (request.jobs.empty()) {
        report(resolution.diagnostics, bounds, RequestErrorCode::InvalidArgument, "At least one job is required.");
        return resolution;
    }

    for (auto index = size_t {0}; index < request.jobs.size(); ++index) {
        check_job_request(request.jobs[index], index, options, resolution.diagnostics);
    }
    if (!resolution.diagnostics.empty()) {
        return resolution;
    }

    const auto probe_service =
        ProbeService {environment.process_executor, ProbeOptions {.local_files_only = options.create_only}};
    auto plan_inputs = std::vector<OutputPlanInput> {};
    plan_inputs.reserve(request.jobs.size());
    resolution.identities.reserve(request.jobs.size());

    for (auto index = size_t {0}; index < request.jobs.size(); ++index) {
        const JobRequest& job = request.jobs[index];
        const ExportSettings effective_settings = apply_settings_overrides(base_settings, job.settings);
        const ProbeResult probe = probe_service.probe(
            path_from_utf8(effective_settings.ffprobe_path), job.source_path, environment.stop_token);
        if (!probe.ok()) {
            report(resolution.diagnostics, bounds, RequestErrorCode::ProbeFailed, probe.error_message, index);
            return resolution;
        }

        const FileStamp source_stamp = file_stamp(job.source_path);
        auto identity = ResolvedJobIdentity {
            .job_index = index,
            .source =
                ResolvedSourceIdentity {
                    .path = probe.metadata.source_path,
                    .size_bytes = source_stamp.size_bytes,
                    .modified_ticks = source_stamp.modified_ticks,
                    .duration_ms = probe.metadata.duration_ms,
                    .frame_rate = probe.metadata.frame_rate,
                },
        };

        if (std::holds_alternative<EmbeddedChapterSource>(job.chapter_source)) {
            if (probe.metadata.embedded_chapters.empty()) {
                if (request.jobs.size() == 1) {
                    report(resolution.diagnostics,
                        bounds,
                        RequestErrorCode::EmbeddedChaptersMissing,
                        std::string {no_embedded_chapters_message()},
                        index);
                    return resolution;
                }
                resolution.skipped.push_back(SkippedSource {
                    .job_index = index,
                    .source_path = job.source_path,
                    .reason = "no embedded chapters",
                });
                continue;
            }

            identity.chapter_source = chapter_source_identity(job.chapter_source, {});
            plan_inputs.push_back(OutputPlanInput {
                .metadata = probe.metadata,
                .output_directory = job.output_directory,
                .uses_embedded_chapters = true,
                .chapters = probe.metadata.embedded_chapters,
                .settings = effective_settings,
                .create_only = options.create_only,
            });
            resolution.identities.push_back(std::move(identity));
            continue;
        }

        ChapterConfigLoadResult config;
        auto chapter_path = std::optional<Path> {};
        if (const auto* const inline_source = std::get_if<InlineChapterSource>(&job.chapter_source);
            inline_source != nullptr) {
            config = parse_chapter_config(inline_source->document,
                inline_source->format,
                inline_origin,
                probe.metadata.duration_ms,
                base_settings,
                bounds);
        } else {
            chapter_path = std::get<FileChapterSource>(job.chapter_source).path;
            config = load_chapter_config(*chapter_path, probe.metadata.duration_ms, base_settings, bounds);
        }
        if (!config.ok()) {
            copy_chapter_diagnostics(config, index, bounds, resolution.diagnostics);
            return resolution;
        }

        identity.chapter_source = chapter_source_identity(job.chapter_source, std::move(config.document_digest));
        plan_inputs.push_back(OutputPlanInput {
            .metadata = probe.metadata,
            .chapter_source_path = std::move(chapter_path),
            .output_directory = job.output_directory,
            .chapters = std::move(config.config.chapters),
            .settings = apply_settings_overrides(std::move(config.config.settings), job.settings),
            .create_only = options.create_only,
        });
        resolution.identities.push_back(std::move(identity));
    }

    if (plan_inputs.empty()) {
        report(resolution.diagnostics,
            bounds,
            RequestErrorCode::EmbeddedChaptersMissing,
            "No sources with embedded chapters were found.");
        return resolution;
    }

    OutputPlanResult plan = plan_outputs(plan_inputs);
    if (!plan.ok()) {
        for (std::string& error : plan.errors) {
            report(resolution.diagnostics, bounds, RequestErrorCode::OutputPlanRejected, std::move(error));
        }
        resolution.identities.clear();
        return resolution;
    }

    resolution.jobs = std::move(plan.jobs);
    return resolution;
}

} // namespace vidchopper
