#pragma once

#include "mcp/json_rpc.hpp"
#include "mcp/run_registry.hpp"

#include <string>

// How a run is described to an agent: one status shape shared by start_export, get_export_status, list_export_jobs,
// cancel_export and get_export_result, so a client learns it once.
namespace vidchopper::mcp {

[[nodiscard]] auto run_status_schema() -> Json;
[[nodiscard]] auto run_status_json(const RunStatus& status) -> Json;

// One sentence a model can relay: what the run is doing or how it ended.
[[nodiscard]] auto run_summary(const RunStatus& status) -> std::string;
// The wait_seconds to pass to the next get_export_status call; nothing for a finished run.
[[nodiscard]] auto retry_after_seconds(const RunStatus& status) -> std::optional<int>;

[[nodiscard]] auto run_job_schema() -> Json;
[[nodiscard]] auto run_job_json(const JobRecord& job) -> Json;
[[nodiscard]] auto run_segment_schema() -> Json;
[[nodiscard]] auto run_segment_json(const SegmentRecord& segment) -> Json;
[[nodiscard]] auto run_artifact_schema() -> Json;
[[nodiscard]] auto run_artifact_json(const ArtifactRecord& artifact) -> Json;
[[nodiscard]] auto run_error_schema() -> Json;
[[nodiscard]] auto run_error_json(const RunErrorEntry& error) -> Json;
[[nodiscard]] auto verification_summary_schema() -> Json;
[[nodiscard]] auto verification_summary_json(const VerificationSummary& summary) -> Json;
[[nodiscard]] auto collision_schema() -> Json;

} // namespace vidchopper::mcp
