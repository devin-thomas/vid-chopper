#include "services/create_only_export.hpp"

#include "core/path_utils.hpp"
#include "services/safe_filesystem.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <utility>

namespace vidchopper {

namespace {

inline constexpr auto maximum_execution_id_length = size_t {64};

// Writes `content` as a new file at `target`, which must not exist: the bytes go to a uniquely named, exclusively
// created temporary file beside the target and are then published with a no-replace operation. A failure removes
// the temporary file (the one this call created) and leaves everything else alone.
[[nodiscard]] auto write_text_create_only(const PlannedArtifact& artifact,
    const Path& target,
    const std::string_view execution_id,
    const std::string_view content) -> ArtifactOutcome {
    auto outcome = ArtifactOutcome {.artifact = artifact};
    const Path temporary =
        target.parent_path() / (".vidchopper-" + std::string {execution_id} + "-" + random_hex(6) + ".part");
    const CreateResult created = create_file_exclusive(temporary, content);
    if (created.status != CreateStatus::Created) {
        outcome.state = ArtifactState::Failed;
        outcome.detail =
            std::format("Could not create a temporary file for '{}': {}", path_to_utf8(artifact.path), created.detail);
        if (created.status == CreateStatus::Failed && created.identity.valid) {
            static_cast<void>(remove_owned_file(temporary, created.identity));
        }
        return outcome;
    }

    const PublishResult published = publish_no_replace(temporary, target);
    outcome.method = published.method;
    switch (published.status) {
    case PublishStatus::Published:
        outcome.state = ArtifactState::Created;
        return outcome;
    case PublishStatus::TargetExists:
        outcome.state = ArtifactState::Collision;
        outcome.detail = std::format(
            "'{}' appeared before it could be written and was left unchanged.", path_to_utf8(artifact.path));
        outcome.collision = OutputCollision {
            .artifact = artifact,
            .reason = CollisionReason::LatePublication,
            .detail = outcome.detail,
        };
        break;
    case PublishStatus::Unsupported:
    case PublishStatus::Failed:
        outcome.state = ArtifactState::Failed;
        outcome.detail =
            std::format("Could not publish '{}' without replacing: {}", path_to_utf8(artifact.path), published.detail);
        break;
    }
    if (const std::string remove_error = remove_owned_file(temporary, created.identity); !remove_error.empty()) {
        outcome.detail += " " + remove_error;
    }
    return outcome;
}

[[nodiscard]] auto validate_jobs(
    const std::vector<ResolvedExportJob>& jobs, const CreateOnlyOptions& options) -> std::vector<std::string> {
    auto errors = std::vector<std::string> {};
    if (jobs.empty()) {
        errors.push_back("At least one job is required.");
    }
    if (!options.execution_id.empty() && !is_valid_execution_id(options.execution_id)) {
        errors.push_back("The execution id may contain only letters, digits and '-', up to 64 characters.");
    }
    for (size_t index = 0; index < jobs.size(); ++index) {
        if (std::string error = create_only_policy_error(jobs[index]); !error.empty()) {
            errors.push_back(
                std::format("Job {} ('{}'): {}", index + 1, path_to_utf8(jobs[index].metadata.source_path), error));
        }
    }
    return errors;
}

[[nodiscard]] auto admit_impl(const std::vector<ResolvedExportJob>& jobs,
    const CreateOnlyOptions& options,
    const bool reserve) -> AdmissionResult {
    auto result = AdmissionResult {};
    result.errors = validate_jobs(jobs, options);
    if (!result.errors.empty()) {
        return result;
    }
    auto execution_id = options.execution_id.empty() ? generate_execution_id() : options.execution_id;
    auto artifacts =
        plan_create_only_artifacts(jobs, execution_id, options.aggregate_json_path, options.aggregate_csv_path);
    const std::vector<Path> inputs = protected_inputs_of(jobs, options.extra_protected_inputs);
    if (!reserve) {
        result.collisions = inspect_outputs(artifacts, inputs);
        if (result.collisions.empty()) {
            result.admitted =
                AdmittedExport {.execution_id = std::move(execution_id), .artifacts = std::move(artifacts)};
        }
        return result;
    }
    ReservationOutcome reserved = reserve_outputs(artifacts, inputs, execution_id);
    const bool reserved_ok = reserved.ok();
    result.collisions = std::move(reserved.collisions);
    result.errors = std::move(reserved.errors);
    if (reserved_ok) {
        result.admitted = AdmittedExport {
            .execution_id = std::move(execution_id),
            .artifacts = std::move(artifacts),
            .reservations = std::move(reserved.reservations),
        };
    }
    return result;
}

} // namespace

auto generate_execution_id() -> std::string {
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    return std::format("{:%Y%m%dT%H%M%SZ}-{}", now, random_hex(6));
}

auto is_valid_execution_id(const std::string_view execution_id) noexcept -> bool {
    if (execution_id.empty() || execution_id.size() > maximum_execution_id_length) {
        return false;
    }
    return std::ranges::all_of(execution_id, [](const char character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'z')
            || (character >= 'A' && character <= 'Z') || character == '-';
    });
}

auto job_manifest_file_name(
    const std::string_view execution_id, const size_t job_index, const bool csv) -> std::string {
    return std::format("vidchopper-manifest-{}-{}.{}", execution_id, job_index + 1, csv ? "csv" : "json");
}

auto aggregate_file_name(const std::string_view execution_id, const bool csv) -> std::string {
    return std::format("vidchopper-aggregate-{}.{}", execution_id, csv ? "csv" : "json");
}

auto plan_create_only_artifacts(const std::vector<ResolvedExportJob>& jobs,
    const std::string_view execution_id,
    const std::optional<Path>& aggregate_json_path,
    const std::optional<Path>& aggregate_csv_path) -> std::vector<PlannedArtifact> {
    auto artifacts = std::vector<PlannedArtifact> {};
    for (size_t job_index = 0; job_index < jobs.size(); ++job_index) {
        const ResolvedExportJob& job = jobs[job_index];
        for (const PlannedExportSegment& segment : job.segments) {
            artifacts.push_back(PlannedArtifact {
                .path = segment.output_path,
                .kind = ArtifactKind::Media,
                .job_index = job_index,
                .chapter_index = segment.chapter_index,
            });
        }
        if (job.settings.write_json_manifest) {
            artifacts.push_back(PlannedArtifact {
                .path = job.output_directory / job_manifest_file_name(execution_id, job_index, false),
                .kind = ArtifactKind::JobManifestJson,
                .job_index = job_index,
            });
        }
        if (job.settings.write_csv_manifest) {
            artifacts.push_back(PlannedArtifact {
                .path = job.output_directory / job_manifest_file_name(execution_id, job_index, true),
                .kind = ArtifactKind::JobManifestCsv,
                .job_index = job_index,
            });
        }
    }
    if (aggregate_json_path.has_value()) {
        artifacts.push_back(PlannedArtifact {.path = *aggregate_json_path, .kind = ArtifactKind::AggregateJson});
    }
    if (aggregate_csv_path.has_value()) {
        artifacts.push_back(PlannedArtifact {.path = *aggregate_csv_path, .kind = ArtifactKind::AggregateCsv});
    }
    return artifacts;
}

auto protected_inputs_of(
    const std::vector<ResolvedExportJob>& jobs, const std::vector<Path>& extra) -> std::vector<Path> {
    auto inputs = extra;
    for (const ResolvedExportJob& job : jobs) {
        inputs.push_back(job.metadata.source_path);
        if (job.chapter_source_path.has_value()) {
            inputs.push_back(*job.chapter_source_path);
        }
    }
    return inputs;
}

auto AdmissionResult::ok() const noexcept -> bool {
    return admitted.has_value() && collisions.empty() && errors.empty();
}

auto admit_create_only_export(
    const std::vector<ResolvedExportJob>& jobs, const CreateOnlyOptions& options) -> AdmissionResult {
    return admit_impl(jobs, options, true);
}

auto preflight_create_only_export(
    const std::vector<ResolvedExportJob>& jobs, const CreateOnlyOptions& options) -> AdmissionResult {
    return admit_impl(jobs, options, false);
}

auto CreateOnlyManifestResult::ok() const noexcept -> bool {
    return errors.empty() && std::ranges::all_of(outcomes, [](const ArtifactOutcome& outcome) {
        return outcome.state == ArtifactState::Created;
    });
}

auto CreateOnlyExportResult::ok() const noexcept -> bool {
    return admitted && run.ok() && manifests.ok() && late_collisions.empty();
}

auto write_manifests_create_only(const std::vector<ResolvedExportJob>& jobs,
    const ExportRunResult& run_result,
    const AdmittedExport& admitted) -> CreateOnlyManifestResult {
    auto result = CreateOnlyManifestResult {};
    for (const PlannedArtifact& artifact : admitted.artifacts) {
        if (artifact.kind == ArtifactKind::Media) {
            continue;
        }
        const Path target = admitted.reservations.resolved_path(artifact.path);
        if (target.empty()) {
            result.errors.push_back(
                std::format("'{}' is not reserved and was not written.", path_to_utf8(artifact.path)));
            result.outcomes.push_back(ArtifactOutcome {.artifact = artifact, .state = ArtifactState::NotCreated});
            continue;
        }

        auto content = std::string {};
        const ExportJobResult* job_result =
            artifact.job_index < run_result.jobs.size() ? &run_result.jobs[artifact.job_index] : nullptr;
        switch (artifact.kind) {
        case ArtifactKind::JobManifestJson: {
            const auto info =
                ManifestExecutionInfo {.execution_id = admitted.execution_id, .job_index = artifact.job_index};
            content = render_job_manifest_json(jobs[artifact.job_index], job_result, &info);
            break;
        }
        case ArtifactKind::JobManifestCsv:
            content = render_job_manifest_csv(jobs[artifact.job_index], job_result);
            break;
        case ArtifactKind::AggregateJson:
            content = render_aggregate_manifest_json(jobs, run_result, &admitted.execution_id);
            break;
        case ArtifactKind::AggregateCsv:
            content = render_aggregate_manifest_csv(jobs, run_result);
            break;
        case ArtifactKind::Media:
        case ArtifactKind::ChapterFile:
            continue;
        }

        ArtifactOutcome outcome = write_text_create_only(artifact, target, admitted.execution_id, content);
        if (outcome.state == ArtifactState::Created) {
            result.written_paths.push_back(artifact.path);
        } else {
            result.errors.push_back(
                std::format("Manifest failure ({}): {}", artifact_kind_name(artifact.kind), outcome.detail));
        }
        result.outcomes.push_back(std::move(outcome));
    }
    return result;
}

auto write_chapter_file_create_only(
    const Path& target, const std::string_view content, const std::string_view execution_id) -> ArtifactOutcome {
    const auto artifact = PlannedArtifact {.path = target, .kind = ArtifactKind::ChapterFile};
    const std::string id = execution_id.empty() ? generate_execution_id() : std::string {execution_id};
    if (!is_valid_execution_id(id)) {
        return ArtifactOutcome {
            .artifact = artifact,
            .state = ArtifactState::Failed,
            .detail = "The execution id may contain only letters, digits and '-', up to 64 characters.",
        };
    }
    ReservationOutcome reserved = reserve_outputs({artifact}, {}, id);
    if (!reserved.ok()) {
        auto outcome = ArtifactOutcome {.artifact = artifact, .state = ArtifactState::Failed};
        if (!reserved.collisions.empty()) {
            outcome.state = ArtifactState::Collision;
            outcome.detail = reserved.collisions.front().detail;
            outcome.collision = std::move(reserved.collisions.front());
        } else if (!reserved.errors.empty()) {
            outcome.detail = reserved.errors.front();
        }
        return outcome;
    }
    return write_text_create_only(artifact, reserved.reservations.resolved_path(target), id, content);
}

auto execute_admitted_export(const ExportEngine& engine,
    const std::vector<ResolvedExportJob>& jobs,
    AdmittedExport& admitted,
    ExportRunOptions run_options) -> CreateOnlyExportResult {
    auto result = CreateOnlyExportResult {.execution_id = admitted.execution_id, .admitted = true};
    run_options.publication = PublicationPolicy::CreateOnly;
    run_options.execution_id = admitted.execution_id;
    run_options.reservations = &admitted.reservations;
    result.run = engine.run(jobs, run_options);
    result.manifests = write_manifests_create_only(jobs, result.run, admitted);
    for (const ExportJobResult& job : result.run.jobs) {
        for (const RenderedSegment& segment : job.segments) {
            if (segment.publication == PublicationState::Published) {
                result.published_media_paths.push_back(segment.output_path);
            }
            if (segment.collision.has_value()) {
                result.late_collisions.push_back(*segment.collision);
            }
        }
    }
    for (const ArtifactOutcome& outcome : result.manifests.outcomes) {
        if (outcome.collision.has_value()) {
            result.late_collisions.push_back(*outcome.collision);
        }
    }
    // Terminal cleanup: drop the locks and any empty directory this run created.
    admitted.reservations.release();
    return result;
}

auto run_create_only_export(const ExportEngine& engine,
    const std::vector<ResolvedExportJob>& jobs,
    CreateOnlyOptions options) -> CreateOnlyExportResult {
    AdmissionResult admission = admit_create_only_export(jobs, options);
    if (!admission.ok()) {
        return CreateOnlyExportResult {
            .execution_id = options.execution_id,
            .admission_collisions = std::move(admission.collisions),
            .admission_errors = std::move(admission.errors),
        };
    }
    return execute_admitted_export(engine, jobs, *admission.admitted, std::move(options.run));
}

} // namespace vidchopper
