// End to end for the command line: a VidChopperCLI that is told to stop, or is killed, takes its ffmpeg with it. ffmpeg
// runs in a process group of its own, so neither Ctrl+C in a terminal nor a kill of the CLI reaches it.
#include "core/path_utils.hpp"
#include "packaged_executables.hpp"
#include "services/process_runner.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#ifdef _WIN32

auto main() -> int {
    return 0;
}

#else

#include <csignal>
#include <cstdio>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

using namespace vidchopper;
using namespace std::chrono_literals;
using test_process_support::write_file;

namespace {

[[nodiscard]] auto wait_for_ffmpeg(
    const std::string& marker, const bool present, const std::chrono::seconds limit) -> bool {
    // The first character goes in brackets, so the pattern does not match the shell and pgrep that carry it.
    const std::string command =
        "pgrep -f -- '[" + marker.substr(0, 1) + "]" + marker.substr(1) + ".*mp4 -ss' 2>/dev/null";
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline) {
        auto* const pipe = ::popen(command.c_str(), "r");
        test_support::expect_true(pipe != nullptr, "the process list can be read");
        auto line = std::array<char, 64> {};
        const bool found = std::fgets(line.data(), static_cast<int>(line.size()), pipe) != nullptr;
        ::pclose(pipe);
        if (found == present) {
            return true;
        }
        std::this_thread::sleep_for(50ms);
    }
    return false;
}

auto a_stopped_cli_stops_ffmpeg(
    const Path& root, const Path& source, const std::string& marker, const int signal) -> void {
    const Path cli = test_support::executable_under_test(VIDCHOPPER_CLI_EXECUTABLE, "VIDCHOPPER_PACKAGED_CLI");
    const Path chapters = root / "chapters.yaml";
    const Path settings = root / "settings.ini";
    const Path clip = root / "slow_chapters" / "01 - Whole.mp4";
    std::filesystem::remove(clip);
    const pid_t child = ::fork();
    test_support::expect_true(child >= 0, "the CLI can be started");
    if (child == 0) {
        static_cast<void>(std::freopen("/dev/null", "w", stdout));
        ::execl(cli.c_str(),
            cli.c_str(),
            source.c_str(),
            chapters.c_str(),
            "--preset",
            "veryslow",
            "--config",
            settings.c_str(),
            static_cast<char*>(nullptr));
        _exit(127);
    }
    // The clip has content once ffmpeg is past its start, where writing to a closed pipe would end it anyway.
    const bool started = test_process_support::wait_for_file(clip, 20s) && wait_for_ffmpeg(marker, true, 1s);
    ::kill(child, signal);
    auto status = 0;
    ::waitpid(child, &status, 0);
    test_support::expect_true(started, "the export starts ffmpeg");
    test_support::expect_true(WIFSIGNALED(status) && WTERMSIG(status) == signal, "the signal ends the CLI");
    // Far less than the encode takes, so an ffmpeg that was left to finish is not mistaken for one that was stopped.
    test_support::expect_true(
        wait_for_ffmpeg(marker, false, 4s), "no ffmpeg is left after signal " + std::to_string(signal));
}

} // namespace

auto main() -> int {
    const std::string marker = "vidchopper-cli-e2e-" + std::to_string(::getpid());
    const Path root = std::filesystem::temp_directory_path() / marker;
    const Path source = root / "slow.mp4";
    write_file(root / "chapters.yaml", "chapters:\n  - {name: Whole, start: 0, end: 60000}\n");
    const ProcessResult made = run_process(ProcessRequest {
        .executable = "ffmpeg",
        .arguments = {"-y",
            "-f",
            "lavfi",
            "-i",
            "testsrc2=size=1280x720:rate=30",
            "-t",
            "60",
            "-c:v",
            "libx264",
            "-preset",
            "ultrafast",
            "-pix_fmt",
            "yuv420p",
            path_to_utf8(source)},
        .timeout = std::chrono::minutes {5},
    });
    test_support::expect_true(made.ok(), "the source video is made: " + made.error_message + made.standard_error);

    for (const int signal : {SIGINT, SIGTERM, SIGHUP, SIGKILL}) {
        a_stopped_cli_stops_ffmpeg(root, source, marker, signal);
    }
    std::filesystem::remove_all(root);
    return 0;
}

#endif
