#pragma once

#include "core/models.hpp"
#include "core/types.hpp"
#include "request/batch_resolver.hpp"
#include "request/diagnostics.hpp"
#include "request/export_request.hpp"
#include "services/export_engine.hpp"
#include "services/process_runner.hpp"

#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace vidchopper {

struct RequestEnvironment {
    ProcessExecutor process_executor {run_process};
    DirectoryScanner directory_scanner;
    // Stops the probe processes of a resolution that is no longer wanted. Empty means never.
    std::stop_token stop_token;
};

struct ResolveOptions {
    DiagnosticBounds bounds {};
    // Agent requests: every path must be absolute and name an existing regular file, and nothing may be a URL.
    bool strict_local_paths {false};
    // Plan for the create-only publication policy: every command refuses to overwrite and reads only local files,
    // and the probes are restricted to the local file protocol too. Agent requests set this.
    bool create_only {false};
};

struct ResolvedSourceIdentity {
    Path path;
    u64 size_bytes {0};
    i64 modified_ticks {0};
    u64 duration_ms {0};
    FrameRate frame_rate {};

    [[nodiscard]] auto operator==(const ResolvedSourceIdentity&) const -> bool = default;
};

struct ResolvedChapterSourceIdentity {
    ChapterSourceKind kind {ChapterSourceKind::Embedded};
    std::optional<Path> path;
    u64 size_bytes {0};
    i64 modified_ticks {0};
    std::string document_digest;

    [[nodiscard]] auto operator==(const ResolvedChapterSourceIdentity&) const -> bool = default;
};

struct ResolvedJobIdentity {
    size_t job_index {0};
    ResolvedSourceIdentity source;
    ResolvedChapterSourceIdentity chapter_source;

    [[nodiscard]] auto operator==(const ResolvedJobIdentity&) const -> bool = default;
};

struct SkippedSource {
    size_t job_index {0};
    Path source_path;
    std::string reason;

    [[nodiscard]] auto operator==(const SkippedSource&) const -> bool = default;
};

// `jobs` and `identities` are parallel and keep request order, minus any skipped Source.
struct RequestResolution {
    std::vector<ResolvedExportJob> jobs;
    std::vector<ResolvedJobIdentity> identities;
    std::vector<SkippedSource> skipped;
    RequestDiagnostics diagnostics;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

struct BatchExpansion {
    ExportRequest request;
    RequestDiagnostics diagnostics;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

[[nodiscard]] auto expand_batch_request(
    const BatchRequest& batch, const RequestEnvironment& environment, const ResolveOptions& options) -> BatchExpansion;

// Probes each Source, loads its ChapterSource, applies settings in precedence order (stored settings, then
// ChapterFile values, then request overrides) and plans the outputs. The only process it starts is the probe;
// it creates no file, directory or setting.
[[nodiscard]] auto resolve_export_request(const ExportRequest& request,
    const ExportSettings& base_settings,
    const RequestEnvironment& environment,
    const ResolveOptions& options) -> RequestResolution;

} // namespace vidchopper
