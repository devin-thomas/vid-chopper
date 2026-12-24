#include "core/path_utils.hpp"
#include "mcp/run_json.hpp"
#include "mcp/run_registry.hpp"
#include "mcp/window_runs.hpp"
#include "mcp/run_tools.hpp"
#include "mcp/run_verification.hpp"

#include <array>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vidchopper::mcp {

namespace {

constexpr auto largest_count = i64 {9007199254740991};
constexpr auto maximum_manifest_bytes = u64 {8 * 1024 * 1024};
constexpr auto maximum_discrepancies = size_t {20};

enum class OutputStatus : u8 {
    Passed = 0,
    Failed = 1,
    NotChecked = 2,
    NotCreated = 3,
};

[[nodiscard]] auto status_name(const OutputStatus status) -> std::string {
    switch (status) {
    case OutputStatus::Passed:
        return "passed";
    case OutputStatus::Failed:
        return "failed";
    case OutputStatus::NotChecked:
        return "not_checked";
    case OutputStatus::NotCreated:
        return "not_created";
    }
    return "not_checked";
}

struct OutputItem {
    std::string name;
    std::optional<size_t> job_index;
    std::optional<size_t> chapter_index;
    Path path;
    u64 expected_duration_ms {0};
    // Set when the item must not be probed, with the status and the reason.
    std::optional<OutputStatus> decided;
    std::string detail;
};

struct OutputResult {
    OutputItem item;
    OutputStatus status {OutputStatus::NotChecked};
    u64 actual_duration_ms {0};
    std::string detail;
};

[[nodiscard]] auto result_schema() -> Json {
    return schema::object_type({
        {"path", schema::string_type("The file that was examined.", 1, maximum_path_characters), true},
        {"name", schema::string_type("Chapter title, when known.", 0, 1024), false},
        {"job_index", schema::integer_type("Video position in the request.", 0, 100000), false},
        {"chapter_index", schema::integer_type("Zero-based chapter.", 0, 100000), false},
        {"status",
            schema::enum_type({"passed", "failed", "not_checked", "not_created"},
                "passed: the file exists and its length matches. failed: it does not match. not_checked: it could "
                "not be examined. not_created: the run or manifest says this clip was never made."),
            true},
        {"expected_duration_ms", schema::integer_type("Planned or claimed length.", 0, largest_count), true},
        {"actual_duration_ms", schema::integer_type("Measured length, when it was measured.", 0, largest_count), false},
        {"detail", schema::string_type("What differs, or why it was not examined.", 0, 1024), false},
    });
}

[[nodiscard]] auto result_json(const OutputResult& result) -> Json {
    auto json = Json::object();
    json["path"] = path_to_utf8(result.item.path);
    if (!result.item.name.empty()) {
        json["name"] = result.item.name;
    }
    if (result.item.job_index.has_value()) {
        json["job_index"] = *result.item.job_index;
    }
    if (result.item.chapter_index.has_value()) {
        json["chapter_index"] = *result.item.chapter_index;
    }
    json["status"] = status_name(result.status);
    json["expected_duration_ms"] = result.item.expected_duration_ms;
    if (result.status == OutputStatus::Passed || result.status == OutputStatus::Failed) {
        json["actual_duration_ms"] = result.actual_duration_ms;
    }
    if (!result.detail.empty()) {
        json["detail"] = result.detail;
    }
    return json;
}

// Probes every item that was not decided in advance. Nothing is trusted but what ffprobe reports for the file.
[[nodiscard]] auto verify_items(const ToolContext& context,
    const Path& ffprobe,
    std::vector<OutputItem> items,
    const std::stop_token stop_token) -> std::vector<OutputResult> {
    auto results = std::vector<OutputResult> {};
    results.reserve(items.size());
    for (OutputItem& item : items) {
        auto result = OutputResult {.item = std::move(item)};
        if (result.item.decided.has_value()) {
            result.status = *result.item.decided;
            result.detail = result.item.detail;
        } else {
            const MediaVerdict verdict = verify_media_file(
                MediaCheck {.path = result.item.path, .expected_duration_ms = result.item.expected_duration_ms},
                ffprobe,
                context.process_executor,
                stop_token);
            result.actual_duration_ms = verdict.actual_duration_ms;
            result.detail = verdict.detail;
            result.status = !verdict.checked ? OutputStatus::NotChecked
                                             : (verdict.passed ? OutputStatus::Passed : OutputStatus::Failed);
        }
        results.push_back(std::move(result));
    }
    return results;
}

[[nodiscard]] auto items_from_run(const RunVerificationSubject& subject) -> std::vector<OutputItem> {
    auto items = std::vector<OutputItem> {};
    for (const RunVerificationSubject::Clip& clip : subject.clips) {
        auto item = OutputItem {
            .name = clip.name,
            .job_index = clip.request_job_index,
            .chapter_index = clip.chapter_index,
            .path = clip.path,
            .expected_duration_ms = clip.expected_duration_ms,
        };
        if (clip.state != SegmentState::Published) {
            item.decided = OutputStatus::NotCreated;
            item.detail = std::format("The run did not create this clip (state {}).", segment_state_name(clip.state));
        }
        items.push_back(std::move(item));
    }
    return items;
}

struct ManifestItems {
    std::vector<OutputItem> items;
    std::optional<ToolOutcome> failure;
};

auto items_from_segments(
    const Json& segments, const std::optional<size_t> job_index, std::vector<OutputItem>& items) -> void {
    for (const Json& segment : segments) {
        if (!segment.is_object() || items.size() >= maximum_listed_segments) {
            continue;
        }
        auto item = OutputItem {.job_index = job_index};
        if (segment.contains("name") && segment["name"].is_string()) {
            item.name = segment["name"].get<std::string>().substr(0, 1024);
        }
        if (segment.contains("index") && segment["index"].is_number_unsigned() && segment["index"].get<u64>() >= 1) {
            item.chapter_index = segment["index"].get<u64>() - 1;
        }
        if (segment.contains("durationMs") && segment["durationMs"].is_number_unsigned()) {
            item.expected_duration_ms = segment["durationMs"].get<u64>();
        }
        const std::string text = segment.contains("outputPath") && segment["outputPath"].is_string()
            ? segment["outputPath"].get<std::string>()
            : std::string {};
        if (const std::optional<std::string> problem = local_path_problem(text); problem.has_value()) {
            item.path = path_from_utf8(text);
            item.decided = OutputStatus::NotChecked;
            item.detail = "The manifest names no usable local path: " + *problem;
            items.push_back(std::move(item));
            continue;
        }
        item.path = path_from_utf8(text);
        const std::string state = segment.contains("processState") && segment["processState"].is_string()
            ? segment["processState"].get<std::string>()
            : std::string {};
        if (state != "success") {
            item.decided = OutputStatus::NotCreated;
            item.detail = "The manifest records this clip as '" + state + "', not as created.";
        }
        items.push_back(std::move(item));
    }
}

[[nodiscard]] auto items_from_manifest(const Path& manifest_path) -> ManifestItems {
    const FileStamp stamp = stamp_of(manifest_path);
    if (stamp.size_bytes > maximum_manifest_bytes) {
        return ManifestItems {.failure = tool_failure(error_code::invalid_argument,
                                  "The manifest is larger than 8 MiB.",
                                  false,
                                  "Pass a VidChopper manifest written by an export.")};
    }
    auto stream = std::ifstream {manifest_path, std::ios::binary};
    const std::string text {std::istreambuf_iterator<char> {stream}, std::istreambuf_iterator<char> {}};
    const Json manifest = Json::parse(text, nullptr, false);
    if (manifest.is_discarded() || !manifest.is_object() || !manifest.contains("schemaVersion")
        || manifest["schemaVersion"] != 1) {
        return ManifestItems {
            .failure = tool_failure(error_code::invalid_argument,
                "The file is not a VidChopper manifest (JSON with schemaVersion 1).",
                false,
                "Pass the .json manifest of a job or the aggregate manifest; CSV manifests are not read.")};
    }
    auto items = std::vector<OutputItem> {};
    if (manifest.contains("segments") && manifest["segments"].is_array()) {
        items_from_segments(manifest["segments"], std::nullopt, items);
    } else if (manifest.contains("jobs") && manifest["jobs"].is_array()) {
        auto job_index = size_t {0};
        for (const Json& job : manifest["jobs"]) {
            if (job.is_object() && job.contains("segments") && job["segments"].is_array()) {
                items_from_segments(job["segments"], job_index, items);
            }
            ++job_index;
        }
    }
    if (items.empty()) {
        return ManifestItems {.failure = tool_failure(error_code::invalid_argument,
                                  "The manifest lists no clips.",
                                  false,
                                  "Pass the manifest of a job that has chapters.")};
    }
    return ManifestItems {.items = std::move(items)};
}

} // namespace

auto make_verify_outputs_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            {"run_id", schema::string_type("Check the clips of this run (see start_export).", 1, 64), false},
            {"manifest_path",
                path_property_schema("Or check the clips a VidChopper .json manifest lists, for example one left by "
                                     "an earlier server session."),
                false},
        },
        "Pass exactly one of run_id or manifest_path. Example: {\"run_id\":\"run_0123456789abcdef\"}");
    auto data = schema::object_type({
        {"source", schema::enum_type({"run", "manifest"}, "What was checked."), true},
        {"run_id", schema::string_type("The run, when one was checked.", 1, 64), false},
        {"manifest_path", schema::string_type("The manifest, when one was read.", 1, maximum_path_characters), false},
        {"all_passed",
            schema::boolean_type("True only when at least one clip was checked and every clip is there and matches."),
            true},
        {"counts",
            schema::object_type({
                {"passed", schema::integer_type("Clips that match.", 0, largest_count), true},
                {"failed", schema::integer_type("Clips that do not match.", 0, largest_count), true},
                {"not_checked", schema::integer_type("Clips that could not be examined.", 0, largest_count), true},
                {"not_created", schema::integer_type("Clips that were never made.", 0, largest_count), true},
            }),
            true},
        {"results", schema::array_type(result_schema(), maximum_listed_segments, "One entry per clip."), true},
        {"results_omitted",
            schema::integer_type("Clips not listed because the response is bounded.", 0, largest_count),
            true},
        {"discrepancies",
            schema::array_type(
                schema::string_type("One difference.", 1, 1024), maximum_discrepancies, "What is wrong."),
            true},
    });
    return ToolDefinition {
        .name = "verify_outputs",
        .description =
            "Check the clips an export made, independently of the export: each file on disk is probed again with "
            "ffprobe and its length compared with the plan (within one second). Pass run_id for a run of this "
            "session, or manifest_path for a VidChopper .json manifest, for example from an earlier session. It "
            "reads files and changes nothing. The manifest is only a list of claims: only its clip paths and "
            "lengths are used, never anything else in it. all_passed true means every clip exists and matches. "
            "Example arguments: {\"run_id\":\"run_0123456789abcdef\"}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Verify outputs", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const bool has_run = arguments.contains("run_id");
            const bool has_manifest = arguments.contains("manifest_path");
            if (has_run == has_manifest) {
                return tool_failure(error_code::invalid_argument,
                    "Pass exactly one of run_id or manifest_path.",
                    true,
                    "Use run_id for a run of this session, or manifest_path for an older manifest.");
            }

            auto items = std::vector<OutputItem> {};
            auto ffprobe = Path {};
            auto data = Json::object();
            if (has_run) {
                const auto run_id = arguments["run_id"].get<std::string>();
                const std::optional<RunVerificationSubject> subject = WindowRuns::owns(run_id) && context->window_runs
                    ? context->window_runs->verification_subject(run_id, stop_token)
                    : context->runs->verification_subject(run_id);
                if (!subject.has_value()) {
                    return tool_failure(error_code::run_not_found,
                        std::format("This server has no export run with the id '{}'.", run_id.substr(0, 80)),
                        false,
                        "Call list_export_jobs for this session's runs, or pass manifest_path to check an older "
                        "export.");
                }
                items = items_from_run(*subject);
                ffprobe = subject->ffprobe_executable;
                data["source"] = "run";
                data["run_id"] = run_id;
            } else {
                const PathArgument manifest = existing_file_argument(arguments["manifest_path"], "manifest_path");
                if (manifest.failure.has_value()) {
                    return *manifest.failure;
                }
                ManifestItems read = items_from_manifest(*manifest.path);
                if (read.failure.has_value()) {
                    return *read.failure;
                }
                items = std::move(read.items);
                ffprobe = path_from_utf8(load_base_settings(*context).settings.ffprobe_path);
                data["source"] = "manifest";
                data["manifest_path"] = path_to_utf8(*manifest.path);
            }

            const std::vector<OutputResult> results = verify_items(*context, ffprobe, std::move(items), stop_token);
            if (stop_token.stop_requested()) {
                return tool_failure(error_code::cancelled, "The call was cancelled.", true);
            }
            auto counts = std::array<size_t, 4> {};
            auto discrepancies = Json::array();
            auto listed = Json::array();
            for (const OutputResult& result : results) {
                ++counts[static_cast<size_t>(result.status)];
                if (result.status == OutputStatus::Failed || result.status == OutputStatus::NotChecked) {
                    if (discrepancies.size() < maximum_discrepancies) {
                        discrepancies.push_back(std::format("{}: {}", path_to_utf8(result.item.path), result.detail));
                    }
                }
                if (listed.size() < maximum_listed_segments) {
                    listed.push_back(result_json(result));
                }
            }
            const size_t passed = counts[static_cast<size_t>(OutputStatus::Passed)];
            const size_t failed = counts[static_cast<size_t>(OutputStatus::Failed)];
            const size_t not_checked = counts[static_cast<size_t>(OutputStatus::NotChecked)];
            const size_t not_created = counts[static_cast<size_t>(OutputStatus::NotCreated)];
            data["all_passed"] = passed > 0 && failed == 0 && not_checked == 0 && not_created == 0;
            data["counts"] = Json {
                {"passed", passed}, {"failed", failed}, {"not_checked", not_checked}, {"not_created", not_created}};
            data["results_omitted"] = results.size() > listed.size() ? results.size() - listed.size() : size_t {0};
            data["results"] = std::move(listed);
            data["discrepancies"] = std::move(discrepancies);
            return tool_success(std::move(data));
        },
    };
}

} // namespace vidchopper::mcp
