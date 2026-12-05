#pragma once

#include "services/export_engine.hpp"
#include "services/manifest_writer.hpp"
#include "services/output_reservation.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

// The non-destructive execution mode the shared engine exposes. Callers (the safe CLI mode, the MCP server) plan
// jobs with OutputPlanInput::create_only, then either run_create_only_export() for a blocking run, or
// admit_create_only_export() followed by execute_admitted_export() when admission and execution are separate
// steps. In this mode nothing that exists is overwritten, replaced, skipped or renamed:
//
//   * every output path (media, per-Job manifests, aggregates) is checked and reserved across processes up front,
//     all or none, and a collision is returned as a structured OutputCollision;
//   * media is rendered into a private staging directory beside the destination, verified there, and published
//     with a no-replace operation;
//   * manifests get collision-resistant per-run names and are published the same way.

// "<UTC time>-<48 random bits>", for example 20261204T223015Z-9f3a1c7be204. Safe in file names.
[[nodiscard]] auto generate_execution_id() -> std::string;
// Letters, digits and '-' only, at most 64 characters.
[[nodiscard]] auto is_valid_execution_id(std::string_view execution_id) noexcept -> bool;

// "vidchopper-manifest-<execution id>-<job number>.json|csv" and "vidchopper-aggregate-<execution id>.json|csv".
// Job numbers start at 1. The JSON and CSV manifests of a Job share a stem.
[[nodiscard]] auto job_manifest_file_name(std::string_view execution_id, size_t job_index, bool csv) -> std::string;
[[nodiscard]] auto aggregate_file_name(std::string_view execution_id, bool csv) -> std::string;

struct CreateOnlyOptions {
    // Empty: generate one.
    std::string execution_id;
    // Explicit aggregate paths are honored only as create-only files.
    std::optional<Path> aggregate_json_path;
    std::optional<Path> aggregate_csv_path;
    // Inputs the run reads besides each job's Source, for example ChapterFiles. No output may alias them.
    std::vector<Path> extra_protected_inputs;
    // Limits, timeouts and callbacks. publication, execution_id and reservations are set by the engine.
    ExportRunOptions run;
};

// Every file the run will create: each segment output, each enabled per-Job manifest, and the aggregates.
[[nodiscard]] auto plan_create_only_artifacts(const std::vector<ResolvedExportJob>& jobs,
    std::string_view execution_id,
    const std::optional<Path>& aggregate_json_path,
    const std::optional<Path>& aggregate_csv_path) -> std::vector<PlannedArtifact>;

// Each Job's Source and ChapterFile, plus `extra`.
[[nodiscard]] auto protected_inputs_of(
    const std::vector<ResolvedExportJob>& jobs, const std::vector<Path>& extra) -> std::vector<Path>;

struct AdmittedExport {
    std::string execution_id;
    std::vector<PlannedArtifact> artifacts;
    // Held until the run ends or this object is destroyed.
    OutputReservationSet reservations;
};

struct AdmissionResult {
    std::optional<AdmittedExport> admitted;
    std::vector<OutputCollision> collisions;
    std::vector<std::string> errors;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

// Validates the jobs against the create-only policy, then reserves every planned path, or none. Creates missing
// destination directories (creation is a requested effect of exporting) but writes no file.
[[nodiscard]] auto admit_create_only_export(
    const std::vector<ResolvedExportJob>& jobs, const CreateOnlyOptions& options) -> AdmissionResult;

// The same checks without reserving or creating anything, for plans and dry runs.
[[nodiscard]] auto preflight_create_only_export(
    const std::vector<ResolvedExportJob>& jobs, const CreateOnlyOptions& options) -> AdmissionResult;

enum class ArtifactState : u8 {
    Created = 0,
    // Not written: an earlier failure ended the run, or the artifact was not requested to succeed.
    NotCreated = 1,
    Collision = 2,
    Failed = 3,
};

struct ArtifactOutcome {
    PlannedArtifact artifact;
    ArtifactState state {ArtifactState::NotCreated};
    std::string method;
    std::string detail;
    std::optional<OutputCollision> collision;
};

struct CreateOnlyManifestResult {
    // One entry per planned manifest and aggregate, with its exact state.
    std::vector<ArtifactOutcome> outcomes;
    std::vector<Path> written_paths;
    std::vector<std::string> errors;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

struct CreateOnlyExportResult {
    std::string execution_id;
    bool admitted {false};
    std::vector<OutputCollision> admission_collisions;
    std::vector<std::string> admission_errors;
    ExportRunResult run;
    CreateOnlyManifestResult manifests;
    // Published media, in job and chapter order. Preserved even when a later step fails.
    std::vector<Path> published_media_paths;
    // Outputs that appeared before publication and were left untouched.
    std::vector<OutputCollision> late_collisions;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

// Saves text (for example a ChapterFile an agent supplied) as a new file at `target`, create-only: the path is
// reserved, the bytes are written to an exclusively created temporary file beside it, and the file is published
// with a no-replace operation. An existing entry at `target` yields a Collision outcome and is left untouched.
[[nodiscard]] auto write_chapter_file_create_only(
    const Path& target, std::string_view content, std::string_view execution_id = {}) -> ArtifactOutcome;

// Writes the per-Job and aggregate manifests of a finished (or failed) run, create-only. A manifest that cannot be
// written never erases published media; it is reported here with its exact state.
[[nodiscard]] auto write_manifests_create_only(const std::vector<ResolvedExportJob>& jobs,
    const ExportRunResult& run_result,
    const AdmittedExport& admitted) -> CreateOnlyManifestResult;

// Runs an admitted export, writes its manifests and releases its reservations.
[[nodiscard]] auto execute_admitted_export(const ExportEngine& engine,
    const std::vector<ResolvedExportJob>& jobs,
    AdmittedExport& admitted,
    ExportRunOptions run_options) -> CreateOnlyExportResult;

// admit + execute in one call. On an admission failure nothing was created and the result carries the collisions.
[[nodiscard]] auto run_create_only_export(const ExportEngine& engine,
    const std::vector<ResolvedExportJob>& jobs,
    CreateOnlyOptions options) -> CreateOnlyExportResult;

} // namespace vidchopper
