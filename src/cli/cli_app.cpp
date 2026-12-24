#include "cli/cli_app.hpp"

#include "acquisition/agent_command.hpp"
#include "cli/live_cli.hpp"
#include "cli/chapter_source_policy.hpp"
#include "cli/cli_arguments.hpp"
#include "cli/cli_settings.hpp"
#include "cli/dry_run_renderer.hpp"
#include "cli/safe_cli.hpp"
#include "core/path_utils.hpp"
#include "request/request_resolver.hpp"
#include "services/export_engine.hpp"
#include "services/export_planner.hpp"
#include "services/manifest_writer.hpp"

#include <filesystem>
#include <ostream>
#include <optional>
#include <utility>

namespace vidchopper {

namespace {

[[nodiscard]] auto probe_failure_exit_code() -> CliExitCode {
    return CliExitCode::ToolingError;
}

[[nodiscard]] auto export_exit_code(const ExportRunResult& result) -> CliExitCode {
    return result.exit_code == ExportExitCode::ToolingError ? CliExitCode::ToolingError : CliExitCode::ExportFailure;
}

auto print_diagnostics(std::ostream& output, const RequestDiagnostics& diagnostics) -> void {
    auto printed_chapter_issue = false;
    for (const RequestDiagnostic& entry : diagnostics.entries) {
        if (entry.code == RequestErrorCode::InvalidChapterSource) {
            if (printed_chapter_issue) {
                continue;
            }
            printed_chapter_issue = true;
        }
        output << entry.message << "\n";
    }
}

[[nodiscard]] auto rendered_segment_error(const RenderedSegment& segment) -> const std::string& {
    if (!segment.verification_error.empty()) {
        return segment.verification_error;
    }
    if (!segment.process.error_message.empty()) {
        return segment.process.error_message;
    }
    return segment.process.standard_error;
}

} // namespace

auto run_cli(const CliRunRequest& request) -> CliExitCode {
    if (is_live_command(request.arguments)) {
        return run_live_cli(request);
    }
    if (is_agent_command(request.arguments)) {
        auto discovery = current_discovery_environment(request.executable_path);
        discovery.executor = request.process_executor;
        auto clients = current_client_environment();
        clients.executor = request.process_executor;
        const AgentExitCode code = run_agent_command(request.arguments,
            AgentCommandContext {.discovery = std::move(discovery),
                .clients = std::move(clients),
                .output = request.output,
                .error_output = request.error_output});
        return static_cast<CliExitCode>(code);
    }

    const CliParseResult parsed = parse_cli_arguments(request.arguments);
    if (!parsed.ok()) {
        if (report_safe_parse_failure(request, parsed.error_message)) {
            return CliExitCode::Error;
        }
        request.error_output << parsed.error_message << "\n\n" << cli_usage();
        return CliExitCode::Error;
    }

    const CliArguments& cli_arguments = parsed.arguments;
    if (cli_arguments.command == CliCommand::Help) {
        request.output << cli_usage();
        return CliExitCode::Success;
    }
    if (cli_arguments.command == CliCommand::Version) {
        request.output << "VidChopperCLI " << VIDCHOPPER_DISPLAY_VERSION << "\n";
        return CliExitCode::Success;
    }
    if (cli_arguments.non_destructive) {
        return run_safe_cli(request, cli_arguments);
    }

    const ConfigPathOptions config_options {
        .explicit_path = cli_arguments.settings_path,
        .portable = cli_arguments.portable_config,
    };
    const CliSettingsPaths settings_paths =
        resolve_cli_settings_paths(request.executable_path, cli_arguments.use_gui_config, config_options);
    if (!settings_paths.valid) {
        request.error_output << "Could not resolve CLI settings: " << settings_paths.error_message << "\n";
        return CliExitCode::Error;
    }
    const bool must_prepare_settings = !cli_arguments.dry_run;
    if (must_prepare_settings && !ensure_cli_settings_file(settings_paths.cli_settings_path)) {
        request.error_output << "Could not create or open CLI settings file: ";
        request.error_output << path_to_utf8(settings_paths.cli_settings_path) << "\n";
        return CliExitCode::Error;
    }

    const CliResolvedSettings loaded_settings = load_cli_settings(settings_paths);
    const ExportSettings effective_settings = apply_cli_flag_overrides(loaded_settings.export_settings, cli_arguments);

    if (cli_arguments.input_paths.empty()) {
        request.error_output << "Expected an input video and one explicit chapter source.\n\n" << cli_usage();
        return CliExitCode::Error;
    }

    if (cli_arguments.config_paths.empty() && !cli_arguments.use_embedded_chapters) {
        const Path& source_path = cli_arguments.input_paths.front();
        auto path_error = std::error_code {};
        if (std::filesystem::is_regular_file(source_path, path_error) && !path_error) {
            const ProbeResult probe = ProbeService {request.process_executor}.probe(
                path_from_utf8(effective_settings.ffprobe_path), source_path);
            if (!probe.ok()) {
                request.error_output << probe.error_message << "\n";
                return probe_failure_exit_code();
            }
            request.error_output << chapter_source_guidance(probe.metadata) << "\n";
            return CliExitCode::Error;
        }

        request.error_output << "Expected an input video and one explicit chapter source.\n\n" << cli_usage();
        return CliExitCode::Error;
    }

    const std::optional<Path> chapter_source_path =
        cli_arguments.config_paths.empty() ? std::nullopt : std::optional<Path> {cli_arguments.config_paths.front()};
    const auto environment = RequestEnvironment {
        .process_executor = request.process_executor,
        .directory_scanner = request.directory_scanner,
    };
    const auto resolve_options = ResolveOptions {.bounds = unbounded_diagnostics()};
    const BatchExpansion expansion = expand_batch_request(
        BatchRequest {
            .source_path = cli_arguments.input_paths.front(),
            .chapter_source_path = chapter_source_path,
            .use_embedded_chapters = cli_arguments.use_embedded_chapters,
            .settings = cli_settings_overrides(cli_arguments),
        },
        environment,
        resolve_options);
    if (!expansion.ok()) {
        print_diagnostics(request.error_output, expansion.diagnostics);
        return CliExitCode::Error;
    }

    const RequestResolution resolution =
        resolve_export_request(expansion.request, loaded_settings.export_settings, environment, resolve_options);
    for (const SkippedSource& skipped : resolution.skipped) {
        request.output << "Skipping source without embedded chapters: " << path_to_utf8(skipped.source_path) << "\n";
    }
    const bool reached_planning =
        resolution.ok() || resolution.diagnostics.has_code(RequestErrorCode::OutputPlanRejected);
    if (cli_arguments.use_embedded_chapters && reached_planning) {
        request.output << "Chapter source: embedded chapters (explicit).\n";
    }
    if (!resolution.ok()) {
        print_diagnostics(request.error_output, resolution.diagnostics);
        return resolution.diagnostics.has_code(RequestErrorCode::ProbeFailed) ? probe_failure_exit_code()
                                                                              : CliExitCode::Error;
    }
    const std::vector<ResolvedExportJob>& planned_jobs = resolution.jobs;

    request.output << "Input: " << path_to_utf8(cli_arguments.input_paths.front()) << "\n";
    if (cli_arguments.use_embedded_chapters) {
        request.output << "Config: --embedded\n";
    } else {
        request.output << "Config: " << path_to_utf8(cli_arguments.config_paths.front()) << "\n";
    }
    request.output << "CLI settings: " << path_to_utf8(settings_paths.cli_settings_path) << "\n";
    request.output << "Settings loaded: CLI=" << (loaded_settings.loaded_cli_settings ? "yes" : "no");
    request.output << ", GUI=" << (loaded_settings.loaded_gui_settings ? "yes" : "no") << "\n";
    request.output << "Effective CRF: " << static_cast<int>(planned_jobs.front().settings.x264_crf) << "\n";

    if (cli_arguments.dry_run) {
        const DryRunRenderResult rendered = render_dry_run(planned_jobs,
            request.output,
            request.error_output,
            cli_arguments.aggregate_json_path,
            cli_arguments.aggregate_csv_path);
        return rendered.ok() ? CliExitCode::Success : CliExitCode::ExportFailure;
    }

    const ExportRunResult export_result = ExportEngine {request.process_executor}.run(planned_jobs,
        ExportRunOptions {
            .segment_started =
                [&request](const size_t job_index,
                    const size_t job_count,
                    const size_t chapter_index,
                    const size_t chapter_count,
                    const ResolvedExportJob& job,
                    const PlannedExportSegment& segment) {
                    request.output << "Exporting Job " << job_index << "/" << job_count << ", Chapter " << chapter_index
                                   << "/" << chapter_count << ": " << path_to_utf8(job.metadata.source_path) << " -> "
                                   << path_to_utf8(segment.output_path) << "\n";
                },
            .segment_finished =
                [&request](const RenderedSegment& segment) {
                    if (segment.ok()) {
                        request.output << "Completed Chapter " << segment.chapter_index + 1 << ": "
                                       << path_to_utf8(segment.output_path) << "\n";
                    } else {
                        request.error_output << "Failed Chapter " << segment.chapter_index + 1 << ": "
                                             << path_to_utf8(segment.output_path) << ": "
                                             << rendered_segment_error(segment) << "\n";
                    }
                },
            .message = [&request](const std::string& message) { request.output << message << "\n"; },
        });

    const ManifestWriteResult manifests = write_manifests(
        planned_jobs, export_result, cli_arguments.aggregate_json_path, cli_arguments.aggregate_csv_path);
    for (const Path& path : manifests.written_paths) {
        request.output << "Manifest: " << path_to_utf8(path) << "\n";
    }
    for (const std::string& error : manifests.errors) {
        request.error_output << error << "\n";
    }
    if (!manifests.ok()) {
        for (const Path& path : manifests.preserved_media_paths) {
            request.error_output << "Preserved rendered media: " << path_to_utf8(path) << "\n";
        }
    }

    auto exported = size_t {0};
    auto failed = size_t {0};
    for (size_t index = 0; index < export_result.jobs.size(); ++index) {
        const ExportJobResult& job = export_result.jobs[index];
        if (!job.error_message.empty()) {
            // The job stopped before these chapters were tried.
            request.error_output << "Failed Job " << index + 1 << ": " << path_to_utf8(job.source_path) << ": "
                                 << job.error_message << "\n";
            failed += planned_jobs[index].segments.size() - job.segments.size();
        }
    }
    auto skipped = size_t {0};
    auto overwritten = size_t {0};
    for (const ExportJobResult& job : export_result.jobs) {
        for (const RenderedSegment& segment : job.segments) {
            if (!segment.ok()) {
                ++failed;
            } else if (segment.skipped) {
                ++skipped;
            } else {
                ++exported;
            }
            if (segment.overwrote_existing) {
                ++overwritten;
            }
        }
    }
    request.output << "Summary: exported=" << exported << ", failed=" << failed << ", skipped=" << skipped
                   << ", overwritten=" << overwritten << "\n";
    if (!export_result.ok()) {
        return export_exit_code(export_result);
    }
    if (!manifests.ok()) {
        return CliExitCode::ExportFailure;
    }
    return CliExitCode::Success;
}

} // namespace vidchopper
