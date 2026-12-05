// End to end for asynchronous exports: starts the real VidChopperMCP executable and the real ffmpeg, follows an
// export with get_export_status, and proves that no ffmpeg process outlives the server however it ends: end of
// input, SIGTERM, SIGKILL, and cancel_export. The processes are found by a marker unique to each test's output folder.
#include "mcp_test_support.hpp"
#include "services/process_runner.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifndef VIDCHOPPER_MCP_EXECUTABLE
#error "VIDCHOPPER_MCP_EXECUTABLE must name the VidChopperMCP executable"
#endif

using namespace vidchopper;
using namespace vidchopper::mcp;
using mcp_test::TempDir;
using mcp_test::write_file;

#ifdef _WIN32

auto main() -> int {
    // The interactive session needs a pipe-driven child; Windows is qualified by the release run.
    return 0;
}

#else

namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

// A running VidChopperMCP with pipes on its standard input and output.
class McpProcess final {
public:
    McpProcess(const std::vector<std::string>& arguments, const Path& error_log) {
        auto input = std::array<int, 2> {};
        auto output = std::array<int, 2> {};
        test_support::expect_true(::pipe(input.data()) == 0 && ::pipe(output.data()) == 0, "pipes");
        pid_ = ::fork();
        test_support::expect_true(pid_ >= 0, "fork");
        if (pid_ == 0) {
            ::dup2(input[0], STDIN_FILENO);
            ::dup2(output[1], STDOUT_FILENO);
            const int log = ::open(error_log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (log >= 0) {
                ::dup2(log, STDERR_FILENO);
            }
            for (const int descriptor : {input[0], input[1], output[0], output[1]}) {
                ::close(descriptor);
            }
            auto argv = std::vector<std::string> {VIDCHOPPER_MCP_EXECUTABLE};
            argv.insert(argv.end(), arguments.begin(), arguments.end());
            auto pointers = std::vector<char*> {};
            for (std::string& argument : argv) {
                pointers.push_back(argument.data());
            }
            pointers.push_back(nullptr);
            ::execv(pointers[0], pointers.data());
            _exit(127);
        }
        ::close(input[0]);
        ::close(output[1]);
        input_ = input[1];
        output_ = output[0];
        ::fcntl(input_, F_SETFD, FD_CLOEXEC);
        ::fcntl(output_, F_SETFD, FD_CLOEXEC);
    }
    McpProcess(const McpProcess&) = delete;
    auto operator=(const McpProcess&) -> McpProcess& = delete;
    ~McpProcess() {
        close_input();
        if (pid_ > 0 && !exited_) {
            ::kill(pid_, SIGKILL);
            int status = 0;
            ::waitpid(pid_, &status, 0);
        }
        if (output_ >= 0) {
            ::close(output_);
        }
    }

    [[nodiscard]] auto pid() const -> pid_t {
        return pid_;
    }

    auto send(const std::string& line) -> void {
        const std::string text = line + "\n";
        auto done = size_t {0};
        while (done < text.size()) {
            const ssize_t count = ::write(input_, text.data() + done, text.size() - done);
            test_support::expect_true(count > 0, "the server accepts input");
            done += static_cast<size_t>(count);
        }
    }

    auto close_input() -> void {
        if (input_ >= 0) {
            ::close(input_);
            input_ = -1;
        }
    }

    // The next protocol message, or nothing when none arrives in time or the server closed its output.
    [[nodiscard]] auto read_message(const milliseconds timeout) -> std::optional<Json> {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            if (const size_t newline = buffer_.find('\n'); newline != std::string::npos) {
                const std::string line = buffer_.substr(0, newline);
                buffer_.erase(0, newline + 1);
                const Json message = Json::parse(line, nullptr, false);
                test_support::expect_true(message.is_object() && message.value("jsonrpc", "") == "2.0",
                    "stdout carries only protocol: " + line);
                return std::optional<Json> {message};
            }
            const auto remaining =
                std::chrono::duration_cast<milliseconds>(deadline - std::chrono::steady_clock::now());
            if (remaining.count() <= 0) {
                return std::nullopt;
            }
            auto descriptor = pollfd {.fd = output_, .events = POLLIN};
            if (::poll(&descriptor, 1, static_cast<int>(remaining.count())) <= 0) {
                continue;
            }
            auto chunk = std::array<char, 8192> {};
            const ssize_t count = ::read(output_, chunk.data(), chunk.size());
            if (count <= 0) {
                return std::nullopt;
            }
            buffer_.append(chunk.data(), static_cast<size_t>(count));
        }
    }

    [[nodiscard]] auto response(const int id, const milliseconds timeout = seconds {90}) -> Json {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            const std::optional<Json> message = read_message(milliseconds {500});
            if (message.has_value() && message->contains("id") && (*message)["id"] == id) {
                return *message;
            }
        }
        test_support::fail(std::format("no response to request {}", id));
        return Json {};
    }

    auto handshake() -> void {
        send(mcp_test::request(Json(1), "initialize", mcp_test::initialize_params("2025-11-25")));
        const Json initialized = response(1);
        test_support::expect_true(initialized["result"].is_object(), "the server initializes");
        send(mcp_test::notification("notifications/initialized"));
    }

    // Calls a tool and returns the envelope {ok, data|error, warnings}.
    [[nodiscard]] auto tool(
        const std::string_view name, Json arguments, const milliseconds timeout = seconds {90}) -> Json {
        const int id = ++next_id_;
        send(mcp_test::request(
            Json(id), "tools/call", Json {{"name", std::string {name}}, {"arguments", std::move(arguments)}}));
        const Json reply = response(id, timeout);
        test_support::expect_true(reply["result"].is_object(), "a tool result: " + reply.dump());
        return reply["result"]["structuredContent"];
    }

    // The exit code, 128 plus the signal for a signal, or nothing when the server is still running.
    [[nodiscard]] auto wait_exit(const milliseconds timeout) -> std::optional<int> {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            int status = 0;
            if (::waitpid(pid_, &status, WNOHANG) == pid_) {
                exited_ = true;
                return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            }
            std::this_thread::sleep_for(milliseconds {20});
        }
        return std::nullopt;
    }

    auto signal(const int number) const -> void {
        ::kill(pid_, number);
    }

private:
    pid_t pid_ {-1};
    int input_ {-1};
    int output_ {-1};
    bool exited_ {false};
    int next_id_ {1};
    std::string buffer_;
};

auto run_ffmpeg(std::vector<std::string> arguments) -> void {
    const ProcessResult process = run_process(ProcessRequest {.executable = path_from_utf8("ffmpeg"),
        .arguments = std::move(arguments),
        .timeout = std::chrono::minutes {5},
        .stdout_limit_bytes = 64 * 1024,
        .stderr_limit_bytes = 16 * 1024});
    test_support::expect_eq(
        process.state, ProcessExitState::Success, "ffmpeg should make the test video: " + process.standard_error);
}

auto make_video(const Path& target, const std::string& size, const int seconds_long) -> void {
    std::filesystem::create_directories(target.parent_path());
    run_ffmpeg({"-nostdin",
        "-y",
        "-f",
        "lavfi",
        "-i",
        "testsrc2=size=" + size + ":rate=30",
        "-f",
        "lavfi",
        "-i",
        "sine=frequency=440:sample_rate=48000",
        "-t",
        std::to_string(seconds_long),
        "-c:v",
        "libx264",
        "-preset",
        "ultrafast",
        "-pix_fmt",
        "yuv420p",
        "-c:a",
        "aac",
        path_to_utf8(target)});
}

// How many processes carry this marker in their command line (the encode of one test's output folder).
[[nodiscard]] auto count_processes(const std::string& marker) -> int {
    auto* const pipe = ::popen(("pgrep -f -- '" + marker + "' 2>/dev/null").c_str(), "r");
    if (pipe == nullptr) {
        return -1;
    }
    auto count = 0;
    auto line = std::array<char, 64> {};
    while (std::fgets(line.data(), static_cast<int>(line.size()), pipe) != nullptr) {
        ++count;
    }
    ::pclose(pipe);
    return count;
}

[[nodiscard]] auto wait_for_count(const std::string& marker, const bool present, const milliseconds timeout) -> bool {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if ((count_processes(marker) > 0) == present) {
            return true;
        }
        std::this_thread::sleep_for(milliseconds {50});
    }
    return false;
}

struct Session {
    TempDir root {"runs e2e"};
    Path settings;
    Path slow_source;
    std::string marker;
    Path output;
    static inline int counter = 0;

    Session() {
        settings = root.path() / "config" / "VidChopperCLI.ini";
        marker = "vcmcp-e2e-" + std::to_string(::getpid()) + "-" + std::to_string(++counter);
        output = root.path() / marker / "out";
    }

    [[nodiscard]] auto server_arguments(std::vector<std::string> extra = {}) const -> std::vector<std::string> {
        extra.insert(extra.end(), {"--config", path_to_utf8(settings), "--log-level", "error"});
        return extra;
    }

    // One chapter across most of a long 720p video, encoded with the slowest preset, so the encode outlasts the test.
    [[nodiscard]] auto slow_job(const Path& source) const -> Json {
        return Json {{"source", path_to_utf8(source)},
            {"chapter_source",
                Json::parse(
                    R"({"kind":"inline","chapters":[{"name":"Whole","start":"00:00:00.000","end":"00:00:55.000"}]})")},
            {"output_directory", path_to_utf8(output)},
            {"settings", Json {{"preset", "veryslow"}, {"crf", 18}}}};
    }
};

[[nodiscard]] auto start_slow_export(
    McpProcess& server, const Session& session, const Path& source, const std::string& marker) -> std::string {
    const Json started = server.tool("start_export", Json {{"jobs", Json::array({session.slow_job(source)})}});
    test_support::expect_true(started["ok"].get<bool>(), "the slow export starts: " + started.dump());
    test_support::expect_true(wait_for_count(marker, true, seconds {30}), "ffmpeg is encoding");
    return started["data"]["run_id"].get<std::string>();
}

auto expect_no_staging(const Path& output) -> void {
    auto error = std::error_code {};
    if (!std::filesystem::exists(output, error)) {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator {output, error}) {
        test_support::expect_true(!path_to_utf8(entry.path().filename()).starts_with(".vidchopper-"),
            "no staging or lock is left: " + path_to_utf8(entry.path()));
    }
}

auto test_an_export_is_followed_to_its_result(const Path& video) -> void {
    Session session;
    const Path out = session.root.path() / "clips";
    McpProcess server {session.server_arguments(), session.root.path() / "server.log"};
    server.handshake();

    const Json capabilities = server.tool("get_capabilities", Json::object());
    test_support::expect_eq(capabilities["data"]["runs"]["child_containment"]["method"].get<std::string>(),
        std::string {"guardian_process"},
        "ffmpeg is contained by a guardian");
    test_support::expect_true(capabilities["data"]["runs"]["child_containment"]["covers_forced_exit"].get<bool>(),
        "even when the server is killed");
    test_support::expect_eq(
        capabilities["data"]["runs"]["concurrent_limit"].get<int>(), 2, "two exports run at once by default");

    const Json started = server.tool("start_export",
        Json {{"jobs",
            Json::array({Json {{"source", path_to_utf8(video)},
                {"chapter_source",
                    Json::parse(
                        R"({"kind":"inline","chapters":[{"name":"One","start":0,"end":2000},{"name":"Two","start":2000,"end":4000},{"name":"Three","start":4000,"end":5800}]})")},
                {"output_directory", path_to_utf8(out)}}})}});
    test_support::expect_true(started["ok"].get<bool>(), "the export starts: " + started.dump());
    const std::string run_id = started["data"]["run_id"].get<std::string>();

    // A handful of waiting status calls follow the run to the end.
    auto calls = 0;
    auto status = Json {};
    do {
        ++calls;
        const Json reply = server.tool("get_export_status", Json {{"run_id", run_id}, {"wait_seconds", 20}});
        test_support::expect_true(reply["ok"].get<bool>(), "status: " + reply.dump());
        status = reply["data"];
        test_support::expect_true(calls < 12, "the export is followed in a handful of calls");
    } while (!status["terminal"].get<bool>());
    test_support::expect_eq(
        status["state"].get<std::string>(), std::string {"succeeded"}, "the export succeeds: " + status.dump());

    const Json result = server.tool("get_export_result", Json {{"run_id", run_id}});
    test_support::expect_eq(result["data"]["segments"].size(), size_t {3}, "three clips");
    for (const Json& segment : result["data"]["segments"]) {
        test_support::expect_true(
            std::filesystem::is_regular_file(path_from_utf8(segment["output_path"].get<std::string>())),
            "each clip exists");
        test_support::expect_true(
            segment["verification"]["passed"].get<bool>(), "and its real length matches the plan");
    }
    for (const Json& manifest : result["data"]["manifests"]) {
        test_support::expect_true(std::filesystem::is_regular_file(path_from_utf8(manifest["path"].get<std::string>())),
            "each manifest exists at its exact path");
    }
    const Json verified = server.tool("verify_outputs", Json {{"run_id", run_id}});
    test_support::expect_true(
        verified["data"]["all_passed"].get<bool>(), "verify_outputs agrees with the real ffprobe");
    expect_no_staging(out);

    server.close_input();
    const std::optional<int> exit_code = server.wait_exit(seconds {15});
    test_support::expect_true(exit_code.has_value() && *exit_code == 0, "end of input ends the server cleanly");
}

auto test_cancel_export_stops_ffmpeg(const Path& slow) -> void {
    Session session;
    McpProcess server {session.server_arguments(), session.root.path() / "server.log"};
    server.handshake();
    const std::string run_id = start_slow_export(server, session, slow, session.marker);

    const Json cancelled = server.tool("cancel_export", Json {{"run_id", run_id}});
    test_support::expect_true(cancelled["ok"].get<bool>(), "cancel is accepted");
    auto state = std::string {};
    for (auto attempt = 0; attempt < 10 && state != "cancelled"; ++attempt) {
        state = server.tool("get_export_status", Json {{"run_id", run_id}, {"wait_seconds", 5}})["data"]["state"]
                    .get<std::string>();
    }
    test_support::expect_eq(state, std::string {"cancelled"}, "the run ends as cancelled");
    test_support::expect_true(wait_for_count(session.marker, false, seconds {5}), "and no ffmpeg is left");
    expect_no_staging(session.output);
    const Json result = server.tool("get_export_result", Json {{"run_id", run_id}});
    test_support::expect_eq(
        result["data"]["segments"][0]["state"].get<std::string>(), std::string {"cancelled"}, "the clip is cancelled");
    test_support::expect_true(
        !std::filesystem::exists(session.output / "01 - Whole.mp4"), "no partial clip is published");
    test_support::expect_true(
        server.tool("get_capabilities", Json::object())["ok"].get<bool>(), "the server still answers");
}

auto test_end_of_input_reaps_ffmpeg(const Path& slow) -> void {
    Session session;
    McpProcess server {session.server_arguments(), session.root.path() / "server.log"};
    server.handshake();
    static_cast<void>(start_slow_export(server, session, slow, session.marker));
    server.close_input();
    const std::optional<int> exit_code = server.wait_exit(seconds {20});
    test_support::expect_true(exit_code.has_value() && *exit_code == 0, "the server ends cleanly at end of input");
    test_support::expect_eq(count_processes(session.marker), 0, "no ffmpeg survives it");
    expect_no_staging(session.output);
}

auto test_sigterm_reaps_ffmpeg(const Path& slow) -> void {
    Session session;
    McpProcess server {session.server_arguments(), session.root.path() / "server.log"};
    server.handshake();
    static_cast<void>(start_slow_export(server, session, slow, session.marker));
    server.signal(SIGTERM);
    const std::optional<int> exit_code = server.wait_exit(seconds {20});
    test_support::expect_true(exit_code.has_value() && *exit_code == 128 + SIGTERM, "SIGTERM ends the server");
    test_support::expect_eq(count_processes(session.marker), 0, "and no ffmpeg survives it");
    expect_no_staging(session.output);
}

auto test_sigkill_does_not_orphan_ffmpeg(const Path& slow) -> void {
    Session session;
    McpProcess server {session.server_arguments(), session.root.path() / "server.log"};
    server.handshake();
    static_cast<void>(start_slow_export(server, session, slow, session.marker));
    server.signal(SIGKILL);
    const std::optional<int> exit_code = server.wait_exit(seconds {10});
    test_support::expect_true(
        exit_code.has_value() && *exit_code == 128 + SIGKILL, "the server was killed without cleanup");
    const bool gone = wait_for_count(session.marker, false, seconds {15});
    test_support::expect_true(gone, "the guardian stopped ffmpeg after the server was killed");
}

auto test_a_second_server_cannot_clobber_the_first(const Path& video) -> void {
    Session session;
    const Path out = session.root.path() / "shared clips";
    const Json job = Json {{"source", path_to_utf8(video)},
        {"chapter_source",
            Json::parse(
                R"({"kind":"inline","chapters":[{"name":"One","start":0,"end":2500},{"name":"Two","start":2500,"end":5000}]})")},
        {"output_directory", path_to_utf8(out)}};
    McpProcess first {session.server_arguments(), session.root.path() / "first.log"};
    McpProcess second {session.server_arguments(), session.root.path() / "second.log"};
    first.handshake();
    second.handshake();
    const Json started = first.tool("start_export", Json {{"jobs", Json::array({job})}});
    test_support::expect_true(started["ok"].get<bool>(), "the first server accepts the export");
    const Json refused = second.tool("start_export", Json {{"jobs", Json::array({job})}});
    test_support::expect_true(!refused["ok"].get<bool>(), "the second server does not");
    test_support::expect_eq(
        refused["error"]["code"].get<std::string>(), std::string {"OUTPUT_COLLISION"}, "it reports a collision");

    const std::string run_id = started["data"]["run_id"].get<std::string>();
    auto status = Json {};
    do {
        status = first.tool("get_export_status", Json {{"run_id", run_id}, {"wait_seconds", 20}})["data"];
    } while (!status["terminal"].get<bool>());
    test_support::expect_eq(
        status["state"].get<std::string>(), std::string {"succeeded"}, "the first export is unharmed");
}

auto test_the_concurrency_option() -> void {
    Session session;
    McpProcess bad {session.server_arguments({"--max-concurrent-exports", "0"}), session.root.path() / "bad.log"};
    const std::optional<int> bad_exit = bad.wait_exit(seconds {10});
    test_support::expect_true(bad_exit.has_value() && *bad_exit == 2, "a limit of zero is a usage error");

    McpProcess server {session.server_arguments({"--max-concurrent-exports", "3"}), session.root.path() / "server.log"};
    server.handshake();
    test_support::expect_eq(
        server.tool("get_capabilities", Json::object())["data"]["runs"]["concurrent_limit"].get<int>(),
        3,
        "the limit is applied");
}

} // namespace

auto main() -> int {
    const TempDir media {"runs e2e media"};
    const Path small = media.path() / "small.mp4";
    const Path slow = media.path() / "slow.mp4";
    make_video(small, "160x90", 6);
    make_video(slow, "1280x720", 60);

    test_an_export_is_followed_to_its_result(small);
    test_cancel_export_stops_ffmpeg(slow);
    test_end_of_input_reaps_ffmpeg(slow);
    test_sigterm_reaps_ffmpeg(slow);
    test_sigkill_does_not_orphan_ffmpeg(slow);
    test_a_second_server_cannot_clobber_the_first(small);
    test_the_concurrency_option();
    return 0;
}

#endif
