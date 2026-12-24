#pragma once

#include "core/config_paths.hpp"
#include "core/models.hpp"
#include "core/types.hpp"
#include "mcp/json_rpc.hpp"
#include "mcp/json_schema.hpp"
#include "mcp/tool_registry.hpp"
#include "request/batch_resolver.hpp"
#include "request/diagnostics.hpp"
#include "request/request_resolver.hpp"
#include "request/settings_resolution.hpp"
#include "services/probe_service.hpp"
#include "services/process_runner.hpp"

#include <climits>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper::live {
class LiveClient;
}

namespace vidchopper::mcp {

class PlanStore;
class RunRegistry;
class WindowRuns;

// The bounds the server reports in get_capabilities. The server fills them from its own limits.
struct ReportedLimits {
    size_t maximum_message_bytes {0};
    size_t concurrent_tool_calls {0};
    size_t pending_tool_calls {0};
};

// Everything a tool handler needs, injected so tests can supply a fake process executor and directory scanner.
struct ToolContext {
    // Locates the CLI settings file next to or under the user's config root. Never written by any tool.
    Path executable_path;
    ConfigPathOptions config_options;
    ProcessExecutor process_executor {run_process};
    DirectoryScanner directory_scanner;
    std::string product_version;
    ReportedLimits limits;
    const ToolRegistry* registry {nullptr};
    std::shared_ptr<PlanStore> plans;
    // The export runs of this server process. Created by register_run_tools when the caller did not supply one.
    std::shared_ptr<RunRegistry> runs;
    // The open VidChopper windows, and the exports that run in them. Created by register_window_tools.
    std::shared_ptr<live::LiveClient> windows;
    std::shared_ptr<WindowRuns> window_runs;
    // Finds the desktop app that belongs to this server, to start it.
    std::function<std::optional<Path>()> find_app;
};

// Limits on tool input, shared by the schemas and the handlers.
// The longest path the platform accepts, so the schema refuses nothing the operating system would take: PATH_MAX
// on macOS (1024) and Linux (4096), and 32767 UTF-16 units for a Windows extended-length path.
#ifdef _WIN32
inline constexpr auto maximum_path_characters = size_t {32767};
#else
inline constexpr auto maximum_path_characters = size_t {PATH_MAX};
#endif
// Longest single file or folder name: NAME_MAX is 255 bytes on APFS and ext4, and 255 UTF-16 units on NTFS.
inline constexpr auto maximum_name_component_units = size_t {255};
inline constexpr auto maximum_chapters = size_t {255};
// Only an upper bound for the schema's arrays, derived from the request size: a job needs well over 64 bytes of
// request text, so no request that fits in one line can hold more. There is no product limit on jobs.
inline constexpr auto maximum_jobs_per_plan = maximum_request_bytes / 64;
inline constexpr auto maximum_chapter_file_bytes = u64 {1024 * 1024};
// Plan segments listed in one response; the plan itself always holds every segment.
inline constexpr auto maximum_listed_segments = size_t {600};

// The settings every tool starts from: the CLI settings file (read, never written) with the unsafe
// overwrite preference neutralized, as the non-destructive policy requires.
struct BaseSettings {
    ExportSettings settings;
    CliSettingsPaths paths;
    bool loaded_cli_settings {false};
    // What the stored preference asked for before the policy neutralized it.
    OverwriteMode inherited_overwrite_mode {OverwriteMode::Overwrite};
    // Set when the settings location could not be resolved and built-in defaults are in use.
    std::string problem;
};

[[nodiscard]] auto load_base_settings(const ToolContext& context) -> BaseSettings;

// The overwrite policy evidence reported with settings and plans.
[[nodiscard]] auto policy_json(const BaseSettings& base) -> Json;
[[nodiscard]] auto policy_schema() -> Json;

[[nodiscard]] auto effective_settings_json(const ExportSettings& settings) -> Json;
[[nodiscard]] auto effective_settings_schema() -> Json;

// Argument parsing shared by the tools.
[[nodiscard]] auto local_path_problem(std::string_view text) -> std::optional<std::string>;

// A path that starts with `~` was written for a shell to expand, and nothing here expands it. For `~` alone or `~/...`
// (also `~\...`) this is the same path under `home`, the suggestion an error offers; otherwise empty.
[[nodiscard]] auto home_relative_suggestion(
    std::string_view text, const std::optional<Path>& home) -> std::optional<std::string>;
[[nodiscard]] auto parse_local_path(const Json& value) -> std::optional<Path>;

// A path argument, or the failure to return. `existing_file_argument` also requires a regular file that exists.
struct PathArgument {
    std::optional<Path> path;
    std::optional<ToolOutcome> failure;
};
[[nodiscard]] auto path_argument(const Json& value, std::string_view field) -> PathArgument;
[[nodiscard]] auto existing_file_argument(const Json& value, std::string_view field) -> PathArgument;

// Schemas for the argument shapes that more than one tool accepts.
[[nodiscard]] auto path_property_schema(std::string description) -> Json;
[[nodiscard]] auto chapter_schema() -> Json;
[[nodiscard]] auto chapter_source_schema() -> Json;
[[nodiscard]] auto settings_overrides_schema() -> Json;
[[nodiscard]] auto chapter_file_properties() -> std::vector<schema::Property>;

// Converts validated JSON arguments to engine types.
[[nodiscard]] auto settings_overrides_from_json(const Json& settings) -> SettingsOverrides;
// The ChapterFile v1 document for an inline chapter source or a ChapterFile object. `kind` is dropped.
[[nodiscard]] auto chapter_document_json(const Json& chapter_file) -> Json;

// Output shapes.
[[nodiscard]] auto timestamp_text(u64 milliseconds) -> std::string;
[[nodiscard]] auto frame_rate_json(const FrameRate& frame_rate) -> Json;
[[nodiscard]] auto frame_rate_schema() -> Json;
[[nodiscard]] auto chapter_json(const ChapterSegment& chapter) -> Json;
[[nodiscard]] auto chapter_detail_json(const ChapterSegment& chapter, size_t index) -> Json;
[[nodiscard]] auto chapter_schema_for_output(bool with_detail) -> Json;
[[nodiscard]] auto diagnostics_json(const RequestDiagnostics& diagnostics) -> Json;
[[nodiscard]] auto diagnostics_schema() -> Json;
[[nodiscard]] auto request_error_code_name(RequestErrorCode code) -> std::string_view;

// Maps request diagnostics to the failure a tool returns. The first diagnostic picks the code.
[[nodiscard]] auto failure_from_diagnostics(const RequestDiagnostics& diagnostics) -> ToolOutcome;

// The outcome of probing one Source: the probe, or the failure to return.
struct ProbedSource {
    std::optional<ProbeResult> probe;
    std::optional<ToolOutcome> failure;
};
[[nodiscard]] auto probe_source(const ToolContext& context,
    const BaseSettings& base,
    const Path& source,
    std::stop_token stop_token) -> ProbedSource;

struct FileStamp {
    u64 size_bytes {0};
    i64 modified_ticks {0};
    bool exists {false};

    [[nodiscard]] auto operator==(const FileStamp&) const -> bool = default;
};
[[nodiscard]] auto stamp_of(const Path& path) -> FileStamp;

// A ChapterFile must be a regular file of at most maximum_chapter_file_bytes, so a pipe or a huge file is
// refused before any read. Returns a problem sentence, or nothing when the file is acceptable.
[[nodiscard]] auto chapter_file_problem(const Path& path) -> std::optional<std::string>;

} // namespace vidchopper::mcp
