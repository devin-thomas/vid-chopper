#pragma once

#include "core/types.hpp"

#include <chrono>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

enum class ProcessExitState : u8 {
    Success = 0,
    FailedStart = 1,
    TimedOut = 2,
    Crashed = 3,
    Signaled = Crashed,
    NonzeroExit = 4,
    Cancelled = 5,
};

struct ProcessRequest {
    Path executable;
    std::vector<std::string> arguments;
    std::chrono::milliseconds timeout {10000};
    // How much of each stream ProcessResult keeps: the start of standard output and the end of standard error. The
    // chunk callbacks see all of both, so the progress of an export that takes hours does not stop at a limit.
    size_t stdout_limit_bytes {1024 * 1024};
    size_t stderr_limit_bytes {4096};
    // A regular file the child reads as standard input. Empty means the null device, so a child never reads the
    // parent's own input. The file is opened read-only by the parent before the child starts.
    Path standard_input_file;
    std::stop_token stop_token;
    std::function<void(std::string_view)> standard_output_chunk;
    std::function<void(std::string_view)> standard_error_chunk;
};

struct ProcessResult {
    ProcessExitState state {ProcessExitState::FailedStart};
    i32 exit_code {0};
    i32 termination_signal {0};
    std::string standard_output;
    std::string standard_error;
    std::string error_message;

    [[nodiscard]] auto ok() const noexcept -> bool;
    [[nodiscard]] auto operator==(const ProcessResult&) const -> bool = default;
};

using ProcessExecutor = std::function<ProcessResult(const ProcessRequest&)>;

[[nodiscard]] auto run_process(const ProcessRequest& request) -> ProcessResult;
[[nodiscard]] auto is_default_process_executor(const ProcessExecutor& executor) noexcept -> bool;
[[nodiscard]] auto process_exit_state_name(ProcessExitState state) -> std::string;

// Why a process did not succeed, in words for a person: its own message when it has one, otherwise what happened
// ("it exited with code 7."). The state names above are for logs and files, not for people.
[[nodiscard]] auto process_failure_reason(const ProcessResult& result) -> std::string;

} // namespace vidchopper
