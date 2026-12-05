#include "mcp/run_verification.hpp"

#include "core/path_utils.hpp"
#include "mcp/run_registry.hpp"
#include "services/probe_service.hpp"

#include <filesystem>
#include <format>
#include <system_error>

namespace vidchopper::mcp {

auto verify_media_file(const MediaCheck& check,
    const Path& ffprobe_executable,
    const ProcessExecutor& executor,
    const std::stop_token stop_token) -> MediaVerdict {
    if (stop_token.stop_requested()) {
        return MediaVerdict {.detail = "Not checked: the run was cancelled."};
    }
    auto error = std::error_code {};
    if (!std::filesystem::is_regular_file(check.path, error)) {
        return MediaVerdict {
            .checked = true, .detail = std::format("{} does not exist as a file.", path_to_utf8(check.path))};
    }
    const ProbeResult probe = ProbeService {executor, ProbeOptions {.local_files_only = true}}.probe(
        ffprobe_executable, check.path, stop_token);
    if (!probe.ok()) {
        return MediaVerdict {
            .checked = true, .detail = std::format("ffprobe could not read the file: {}", probe.error_message)};
    }
    const u64 actual = probe.metadata.duration_ms;
    const u64 expected = check.expected_duration_ms;
    const u64 difference = expected > actual ? expected - actual : actual - expected;
    auto verdict = MediaVerdict {.checked = true, .actual_duration_ms = actual};
    if (difference > duration_tolerance_ms) {
        verdict.detail = std::format("The clip is {} ms long; {} ms was planned (allowed difference {} ms).",
            actual,
            expected,
            duration_tolerance_ms);
        return verdict;
    }
    verdict.passed = true;
    return verdict;
}

} // namespace vidchopper::mcp
