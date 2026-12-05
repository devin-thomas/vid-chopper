#pragma once

#include "core/models.hpp"
#include "services/process_runner.hpp"
#include "services/tool_discovery.hpp"

#include <stop_token>
#include <string>

namespace vidchopper {

inline constexpr auto maximum_probe_streams = size_t {256};

struct ProbeResult {
    bool success {false};
    VideoMetadata metadata;
    ProcessResult process;
    std::string error_message;
    ToolResolution tool;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

struct ProbeOptions {
    // Restrict ffprobe to the local `file` protocol, so a probed container cannot make it open a network address
    // or any other protocol.
    bool local_files_only {false};
};

class ProbeService final {
public:
    explicit ProbeService(ProcessExecutor executor = run_process, ProbeOptions options = {});

    [[nodiscard]] auto probe(
        const Path& executable, const Path& source_path, std::stop_token stop_token = {}) const -> ProbeResult;

private:
    ProcessExecutor executor_;
    MediaToolResolver tool_resolver_;
    bool validate_tools_ {false};
    ProbeOptions options_;
};

[[nodiscard]] auto parse_probe_output(
    const Path& executable, const Path& source_path, ProcessResult process) -> ProbeResult;

} // namespace vidchopper
