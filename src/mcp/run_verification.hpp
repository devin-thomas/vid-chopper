#pragma once

#include "core/types.hpp"
#include "services/process_runner.hpp"

#include <stop_token>
#include <string>

namespace vidchopper::mcp {

// One media file to check and the duration it should have.
struct MediaCheck {
    Path path;
    u64 expected_duration_ms {0};
};

struct MediaVerdict {
    // False only when the check did not happen (it was cancelled). A file that is missing, is not media or has the
    // wrong length was checked, and did not pass; `detail` says how.
    bool checked {false};
    bool passed {false};
    u64 actual_duration_ms {0};
    std::string detail;
};

// Probes the file on disk with ffprobe, restricted to the local file protocol, and compares its duration with the
// expectation within duration_tolerance_ms. It trusts nothing but what it measures: not an earlier success, not a
// manifest.
[[nodiscard]] auto verify_media_file(const MediaCheck& check,
    const Path& ffprobe_executable,
    const ProcessExecutor& executor,
    std::stop_token stop_token) -> MediaVerdict;

} // namespace vidchopper::mcp
