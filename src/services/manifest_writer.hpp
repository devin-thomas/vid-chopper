#pragma once

#include "services/export_engine.hpp"

#include <string>
#include <optional>
#include <vector>

namespace vidchopper {

struct ManifestJobWriteResult {
    size_t job_index {0};
    Path source_path;
    bool success {false};
    std::vector<Path> written_paths;
    std::vector<Path> preserved_media_paths;
    std::vector<std::string> errors;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

struct ManifestWriteResult {
    bool success {false};
    std::vector<Path> written_paths;
    std::vector<Path> preserved_media_paths;
    std::vector<std::string> errors;
    std::vector<ManifestJobWriteResult> jobs;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

// Identity of a create-only run, written into its manifests as additive metadata (schemaVersion stays 1).
struct ManifestExecutionInfo {
    std::string execution_id;
    size_t job_index {0};
};

// Manifest content without any file I/O, shared by the legacy writer below and the create-only writer.
// `execution` is null for the legacy manifests, whose bytes are unchanged.
[[nodiscard]] auto render_job_manifest_json(const ResolvedExportJob& job,
    const ExportJobResult* result,
    const ManifestExecutionInfo* execution = nullptr) -> std::string;
[[nodiscard]] auto render_job_manifest_csv(const ResolvedExportJob& job, const ExportJobResult* result) -> std::string;
[[nodiscard]] auto render_aggregate_manifest_json(const std::vector<ResolvedExportJob>& jobs,
    const ExportRunResult& run_result,
    const std::string* execution_id = nullptr) -> std::string;
[[nodiscard]] auto render_aggregate_manifest_csv(
    const std::vector<ResolvedExportJob>& jobs, const ExportRunResult& run_result) -> std::string;

// Legacy writer for the GUI and the ordinary CLI: fixed names, replaces existing manifests. The create-only
// engine uses write_manifests_create_only (create_only_export.hpp) instead.
[[nodiscard]] auto write_manifests(const std::vector<ResolvedExportJob>& planned_jobs,
    const ExportRunResult& run_result,
    const std::optional<Path>& aggregate_json_path = std::nullopt,
    const std::optional<Path>& aggregate_csv_path = std::nullopt) -> ManifestWriteResult;

} // namespace vidchopper
