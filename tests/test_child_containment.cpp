// Children must not outlive a server that is killed. The test starts a copy of itself as a pretend server, has it run
// a long process through run_process, kills the server with SIGKILL (which no cleanup code can survive) and checks
// that the long process is gone.
#include "services/child_containment.hpp"
#include "services/process_runner.hpp"
#include "test_support.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#ifndef _WIN32
#include <csignal>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace vidchopper;

#ifdef _WIN32

auto main() -> int {
    // The job object is exercised by the Windows qualification run; there is nothing to fork here.
    return 0;
}

#else

namespace {

[[nodiscard]] auto wait_for_file(const std::filesystem::path& path) -> long {
    for (auto attempt = 0; attempt < 500; ++attempt) {
        auto stream = std::ifstream {path};
        auto value = long {0};
        if (stream && (stream >> value) && value > 0) {
            return value;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds {10});
    }
    return 0;
}

[[nodiscard]] auto process_exists(const pid_t pid) -> bool {
    return ::kill(pid, 0) == 0 || errno == EPERM;
}

[[nodiscard]] auto wait_until_gone(const pid_t pid) -> bool {
    for (auto attempt = 0; attempt < 600; ++attempt) {
        if (!process_exists(pid)) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds {10});
    }
    return false;
}

// The pretend server: containment on, then one long child that records its pid.
auto run_as_server(const std::filesystem::path& pid_file) -> int {
    const ContainmentStatus status = install_child_containment();
    if (!status.covers_forced_exit) {
        return 3;
    }
    const std::string script = "echo $$ > '" + pid_file.string() + "'; exec sleep 600";
    const ProcessResult result = run_process(ProcessRequest {
        .executable = "sh",
        .arguments = {"-c", script},
        .timeout = std::chrono::minutes {20},
    });
    return result.ok() ? 0 : 4;
}

auto test_a_contained_child_still_runs() -> void {
    const ContainmentStatus status = install_child_containment();
    test_support::expect_eq(status.method, ContainmentMethod::GuardianProcess, "a guardian is used on this platform");
    test_support::expect_true(status.covers_forced_exit, "and covers a forced exit");
    test_support::expect_true(install_child_containment().method == status.method, "installing twice changes nothing");

    const ProcessResult result = run_process(ProcessRequest {.executable = "sh", .arguments = {"-c", "echo hello"}});
    test_support::expect_eq(
        result.state, ProcessExitState::Success, "a child runs after registration: " + result.error_message);
    test_support::expect_eq(result.standard_output, std::string {"hello\n"}, "and its output arrives");

    // A cancelled child is still stopped and reaped through the same path.
    auto stop = std::stop_source {};
    auto worker = std::jthread {[&stop]() -> void {
        std::this_thread::sleep_for(std::chrono::milliseconds {200});
        stop.request_stop();
    }};
    const ProcessResult cancelled = run_process(ProcessRequest {.executable = "sh",
        .arguments = {"-c", "exec sleep 60"},
        .timeout = std::chrono::minutes {5},
        .stop_token = stop.get_token()});
    test_support::expect_eq(cancelled.state, ProcessExitState::Cancelled, "cancellation still works");
}

auto test_children_die_with_a_killed_server(const char* const self) -> void {
    const std::filesystem::path pid_file =
        std::filesystem::temp_directory_path() / ("vidchopper-containment-" + std::to_string(::getpid()) + ".pid");
    std::filesystem::remove(pid_file);

    const pid_t server = ::fork();
    test_support::expect_true(server >= 0, "fork a pretend server");
    if (server == 0) {
        ::execl(self, self, "--server", pid_file.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }

    const long child = wait_for_file(pid_file);
    test_support::expect_true(child > 0, "the pretend server's child reported its pid");
    test_support::expect_true(process_exists(static_cast<pid_t>(child)), "and is running");

    ::kill(server, SIGKILL);
    auto status = 0;
    ::waitpid(server, &status, 0);
    test_support::expect_true(WIFSIGNALED(status), "the pretend server was killed without cleanup");

    const bool gone = wait_until_gone(static_cast<pid_t>(child));
    if (!gone) {
        ::kill(static_cast<pid_t>(child), SIGKILL);
    }
    std::filesystem::remove(pid_file);
    test_support::expect_true(gone, "the child died with its server");
}

} // namespace

auto main(const int argc, char* argv[]) -> int {
    if (argc == 3 && std::string {argv[1]} == "--server") {
        return run_as_server(argv[2]);
    }
    test_a_contained_child_still_runs();
    test_children_die_with_a_killed_server(argv[0]);
    return 0;
}

#endif
