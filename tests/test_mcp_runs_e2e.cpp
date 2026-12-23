// End to end for asynchronous exports: starts the real VidChopperMCP executable and the real ffmpeg, follows an
// export with get_export_status, and proves that no ffmpeg process outlives the server however it ends: end of
// input, a forced stop (SIGKILL, or TerminateProcess on Windows), a termination request (SIGTERM on POSIX, Ctrl+Break
// on Windows), and cancel_export. The processes
// are found by a marker unique to each test's output folder.
#include "mcp_test_support.hpp"
#include "packaged_executables.hpp"
#include "services/process_runner.hpp"
#include "test_process_support.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#include <process.h>
#else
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

namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

enum class ReadStatus {
    Data,
    Timeout,
    Closed
};

struct ReadChunk {
    ReadStatus status {ReadStatus::Timeout};
    std::string data;
};

// A running VidChopperMCP with pipes on its standard input and output.
class McpProcess final {
public:
    // `own_process_group` starts the server in a process group of its own on Windows, which is what lets a test send
    // Ctrl+Break to it alone. Ctrl+C is not delivered to a group started that way, so the Ctrl+C test turns it off.
    // POSIX has no use for it.
    McpProcess(const std::vector<std::string>& arguments, const Path& error_log, const bool own_process_group = true) {
        start(arguments, error_log, own_process_group);
    }
    McpProcess(const McpProcess&) = delete;
    auto operator=(const McpProcess&) -> McpProcess& = delete;
    ~McpProcess() {
        close_input();
        stop_if_running();
        close_output();
    }

    auto send(const std::string& line) -> void {
        const std::string text = line + "\n";
        auto done = size_t {0};
        while (done < text.size()) {
            const long long count = write_some(text.data() + done, text.size() - done);
            test_support::expect_true(count > 0, "the server accepts input");
            done += static_cast<size_t>(count);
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
            const ReadChunk chunk = read_some(remaining);
            if (chunk.status == ReadStatus::Closed) {
                return std::nullopt;
            }
            buffer_ += chunk.data;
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

#ifdef _WIN32
    auto close_input() -> void {
        if (input_ != nullptr) {
            CloseHandle(input_);
            input_ = nullptr;
        }
    }

    // The exit code, or nothing when the server is still running.
    [[nodiscard]] auto wait_exit(const milliseconds timeout) -> std::optional<int> {
        if (WaitForSingleObject(process_, static_cast<DWORD>(timeout.count())) != WAIT_OBJECT_0) {
            return std::nullopt;
        }
        auto code = DWORD {0};
        GetExitCodeProcess(process_, &code);
        exited_ = true;
        return static_cast<int>(code);
    }

    // The forced stop: no signal handler runs and nothing is cleaned up by the server itself.
    auto kill_hard() const -> void {
        TerminateProcess(process_, 137);
    }

    // The termination request of a console program. A process can only send a console event from inside the target's
    // console, so a short-lived copy of this test program with no console of its own attaches to the server's console
    // and sends it; see send_console_event_from_helper. Ctrl+Break goes to the server's process group alone; Ctrl+C
    // goes to everything on the server's console, which is the server and the helper.
    auto request_termination(const bool ctrl_c = false) const -> void {
        const Path self = test_process_support::executable_path();
        auto command_line = quote_argument(self.wstring())
            + (ctrl_c ? L" --send-console-event c " : L" --send-console-event break ") + std::to_wstring(process_id_);
        auto startup = STARTUPINFOW {};
        startup.cb = sizeof(startup);
        auto information = PROCESS_INFORMATION {};
        test_support::expect_true(CreateProcessW(self.c_str(),
                                      command_line.data(),
                                      nullptr,
                                      nullptr,
                                      FALSE,
                                      DETACHED_PROCESS,
                                      nullptr,
                                      nullptr,
                                      &startup,
                                      &information)
                != FALSE,
            "the console event sender starts");
        CloseHandle(information.hThread);
        WaitForSingleObject(information.hProcess, 20'000);
        auto code = DWORD {1};
        GetExitCodeProcess(information.hProcess, &code);
        CloseHandle(information.hProcess);
        test_support::expect_eq(code, DWORD {0}, "the console event was sent");
    }

    // What the server's handler for a console event ends the process with.
    static constexpr auto terminated_exit_code = 1;

    static constexpr auto killed_exit_code = 137;
#else
    auto close_input() -> void {
        if (input_ >= 0) {
            ::close(input_);
            input_ = -1;
        }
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

    auto kill_hard() const -> void {
        signal(SIGKILL);
    }

    // The termination request of a POSIX program.
    auto request_termination(const bool = false) const -> void {
        signal(SIGTERM);
    }

    // What a process ended by that signal reports.
    static constexpr auto terminated_exit_code = 128 + SIGTERM;

    static constexpr auto killed_exit_code = 128 + SIGKILL;
#endif

private:
    std::string buffer_;
    int next_id_ {1};
    bool exited_ {false};

#ifdef _WIN32
    HANDLE process_ {nullptr};
    DWORD process_id_ {0};
    HANDLE input_ {nullptr};
    HANDLE output_ {nullptr};

    // One argument of a command line, quoted the way CommandLineToArgvW and the C runtime read it back.
    [[nodiscard]] static auto quote_argument(const std::wstring& argument) -> std::wstring {
        if (!argument.empty() && argument.find_first_of(L" \t\"") == std::wstring::npos) {
            return argument;
        }
        auto quoted = std::wstring {L"\""};
        auto backslashes = size_t {0};
        for (const wchar_t character : argument) {
            if (character == L'\\') {
                ++backslashes;
                continue;
            }
            if (character == L'"') {
                quoted.append(backslashes * 2 + 1, L'\\');
            } else {
                quoted.append(backslashes, L'\\');
            }
            backslashes = 0;
            quoted.push_back(character);
        }
        quoted.append(backslashes * 2, L'\\');
        quoted.push_back(L'"');
        return quoted;
    }

    auto start(const std::vector<std::string>& arguments, const Path& error_log, const bool own_process_group) -> void {
        auto inheritable = SECURITY_ATTRIBUTES {.nLength = sizeof(SECURITY_ATTRIBUTES), .bInheritHandle = TRUE};
        HANDLE child_input = nullptr;
        HANDLE child_output = nullptr;
        test_support::expect_true(CreatePipe(&child_input, &input_, &inheritable, 0) != FALSE
                && CreatePipe(&output_, &child_output, &inheritable, 0) != FALSE,
            "pipes");
        // The parent's ends must not leak into the child.
        SetHandleInformation(input_, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(output_, HANDLE_FLAG_INHERIT, 0);
        HANDLE log = CreateFileW(error_log.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            &inheritable,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        test_support::expect_true(log != INVALID_HANDLE_VALUE, "the server log opens");

        const Path executable =
            test_support::executable_under_test(VIDCHOPPER_MCP_EXECUTABLE, "VIDCHOPPER_PACKAGED_MCP");
        auto command_line = quote_argument(executable.wstring());
        for (const std::string& argument : arguments) {
            command_line += L" " + quote_argument(path_from_utf8(argument).wstring());
        }
        if (!own_process_group) {
            // A child inherits whether Ctrl+C is ignored from its parent, and a test run started from a script host
            // may have it ignored. Ctrl+C is turned back on here so that the server gets it as it would from a console.
            SetConsoleCtrlHandler(nullptr, FALSE);
        }
        auto startup = STARTUPINFOW {};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = child_input;
        startup.hStdOutput = child_output;
        startup.hStdError = log;
        auto information = PROCESS_INFORMATION {};
        const BOOL created = CreateProcessW(executable.c_str(),
            command_line.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW | (own_process_group ? CREATE_NEW_PROCESS_GROUP : 0),
            nullptr,
            nullptr,
            &startup,
            &information);
        CloseHandle(child_input);
        CloseHandle(child_output);
        CloseHandle(log);
        test_support::expect_true(created != FALSE, "the server starts");
        CloseHandle(information.hThread);
        process_ = information.hProcess;
        process_id_ = information.dwProcessId;
    }

    auto stop_if_running() -> void {
        if (process_ != nullptr) {
            if (!exited_) {
                TerminateProcess(process_, 1);
                WaitForSingleObject(process_, 10'000);
            }
            CloseHandle(process_);
            process_ = nullptr;
        }
    }

    auto close_output() -> void {
        if (output_ != nullptr) {
            CloseHandle(output_);
            output_ = nullptr;
        }
    }

    [[nodiscard]] auto write_some(const char* data, const size_t size) -> long long {
        auto written = DWORD {0};
        return WriteFile(input_, data, static_cast<DWORD>(size), &written, nullptr) != FALSE
            ? static_cast<long long>(written)
            : -1;
    }

    [[nodiscard]] auto read_some(const milliseconds timeout) -> ReadChunk {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            auto available = DWORD {0};
            if (PeekNamedPipe(output_, nullptr, 0, nullptr, &available, nullptr) == FALSE) {
                return ReadChunk {ReadStatus::Closed, {}};
            }
            if (available > 0) {
                auto chunk = std::array<char, 8192> {};
                auto count = DWORD {0};
                if (ReadFile(output_, chunk.data(), static_cast<DWORD>(chunk.size()), &count, nullptr) == FALSE
                    || count == 0) {
                    return ReadChunk {ReadStatus::Closed, {}};
                }
                return ReadChunk {ReadStatus::Data, std::string {chunk.data(), count}};
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                return ReadChunk {ReadStatus::Timeout, {}};
            }
            std::this_thread::sleep_for(milliseconds {10});
        }
    }
#else
    pid_t pid_ {-1};
    int input_ {-1};
    int output_ {-1};

    auto start(const std::vector<std::string>& arguments, const Path& error_log, const bool) -> void {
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
            auto argv = std::vector<std::string> {path_to_utf8(
                test_support::executable_under_test(VIDCHOPPER_MCP_EXECUTABLE, "VIDCHOPPER_PACKAGED_MCP"))};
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

    auto stop_if_running() -> void {
        if (pid_ > 0 && !exited_) {
            ::kill(pid_, SIGKILL);
            int status = 0;
            ::waitpid(pid_, &status, 0);
        }
    }

    auto close_output() -> void {
        if (output_ >= 0) {
            ::close(output_);
        }
    }

    [[nodiscard]] auto write_some(const char* data, const size_t size) -> long long {
        return static_cast<long long>(::write(input_, data, size));
    }

    [[nodiscard]] auto read_some(const milliseconds timeout) -> ReadChunk {
        auto descriptor = pollfd {.fd = output_, .events = POLLIN};
        if (::poll(&descriptor, 1, static_cast<int>(timeout.count())) <= 0) {
            return ReadChunk {ReadStatus::Timeout, {}};
        }
        auto chunk = std::array<char, 8192> {};
        const ssize_t count = ::read(output_, chunk.data(), chunk.size());
        if (count <= 0) {
            return ReadChunk {ReadStatus::Closed, {}};
        }
        return ReadChunk {ReadStatus::Data, std::string {chunk.data(), static_cast<size_t>(count)}};
    }
#endif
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

#ifdef _WIN32
// How many ffmpeg processes carry this marker in their command line (the encode of one test's output folder). Windows
// has no pgrep, so a short PowerShell script asks the process table. It looks only at ffmpeg.exe, so the PowerShell
// process that carries the marker in its own command line is not counted.
[[nodiscard]] auto count_processes(const std::string& marker) -> int {
    static const Path script = []() -> Path {
        const Path path = std::filesystem::temp_directory_path() / "vidchopper-count-ffmpeg.ps1";
        write_file(path,
            "param([string]$Marker)\n"
            "@(Get-CimInstance Win32_Process -Filter \"Name='ffmpeg.exe'\" | "
            "Where-Object { $_.CommandLine -like \"*$Marker*\" }).Count\n");
        return path;
    }();
    const ProcessResult result = run_process(ProcessRequest {.executable = path_from_utf8("powershell.exe"),
        .arguments =
            {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", path_to_utf8(script), marker},
        .timeout = std::chrono::seconds {60},
        .stdout_limit_bytes = 4096});
    if (result.state != ProcessExitState::Success) {
        return -1;
    }
    return std::atoi(result.standard_output.c_str());
}

[[nodiscard]] auto current_process_id() -> int {
    return _getpid();
}
#else
// How many processes carry this marker in their command line (the encode of one test's output folder).
[[nodiscard]] auto count_processes(const std::string& marker) -> int {
    // The first character goes in brackets, so the pattern does not match the shell that carries it: pgrep leaves out
    // its ancestors on macOS but not on Linux.
    const std::string pattern = "[" + marker.substr(0, 1) + "]" + marker.substr(1);
    auto* const pipe = ::popen(("pgrep -f -- '" + pattern + "' 2>/dev/null").c_str(), "r");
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

[[nodiscard]] auto current_process_id() -> int {
    return ::getpid();
}
#endif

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
        marker = "vcmcp-e2e-" + std::to_string(current_process_id()) + "-" + std::to_string(++counter);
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
#ifdef _WIN32
    test_support::expect_eq(capabilities["data"]["runs"]["child_containment"]["method"].get<std::string>(),
        std::string {"job_object"},
        "ffmpeg is contained by a Job Object");
#else
    test_support::expect_eq(capabilities["data"]["runs"]["child_containment"]["method"].get<std::string>(),
        std::string {"guardian_process"},
        "ffmpeg is contained by a guardian");
#endif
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
    const std::optional<int> exit_code = server.wait_exit(seconds {60});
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
    test_support::expect_true(wait_for_count(session.marker, false, seconds {15}), "and no ffmpeg is left");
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
    const std::optional<int> exit_code = server.wait_exit(seconds {60});
    test_support::expect_true(exit_code.has_value() && *exit_code == 0, "the server ends cleanly at end of input");
    test_support::expect_eq(count_processes(session.marker), 0, "no ffmpeg survives it");
    expect_no_staging(session.output);
}

// A termination request (SIGTERM, or Ctrl+Break on Windows) cancels the exports, stops and reaps ffmpeg, removes the
// staging files and ends the server.
auto test_termination_request_reaps_ffmpeg(const Path& slow) -> void {
    Session session;
    McpProcess server {session.server_arguments(), session.root.path() / "server.log"};
    server.handshake();
    static_cast<void>(start_slow_export(server, session, slow, session.marker));
    server.request_termination();
    const std::optional<int> exit_code = server.wait_exit(seconds {60});
    test_support::expect_true(exit_code.has_value() && *exit_code == McpProcess::terminated_exit_code,
        "a termination request ends the server");
    test_support::expect_eq(count_processes(session.marker), 0, "and no ffmpeg survives it");
    expect_no_staging(session.output);
}

#ifdef _WIN32
// Ctrl+C, which a person at a console presses, does the same as Ctrl+Break.
auto test_ctrl_c_reaps_ffmpeg(const Path& slow) -> void {
    Session session;
    McpProcess server {session.server_arguments(), session.root.path() / "server.log", false};
    server.handshake();
    static_cast<void>(start_slow_export(server, session, slow, session.marker));
    server.request_termination(true);
    const std::optional<int> exit_code = server.wait_exit(seconds {60});
    test_support::expect_true(exit_code.has_value() && *exit_code == McpProcess::terminated_exit_code,
        "Ctrl+C ends the server, exit code "
            + (exit_code.has_value() ? std::to_string(*exit_code) : "none (still running)"));
    test_support::expect_eq(count_processes(session.marker), 0, "and no ffmpeg survives it");
    expect_no_staging(session.output);
}
#endif

auto test_a_forced_stop_does_not_orphan_ffmpeg(const Path& slow) -> void {
    Session session;
    McpProcess server {session.server_arguments(), session.root.path() / "server.log"};
    server.handshake();
    static_cast<void>(start_slow_export(server, session, slow, session.marker));
    server.kill_hard();
    const std::optional<int> exit_code = server.wait_exit(seconds {60});
    test_support::expect_true(
        exit_code.has_value() && *exit_code == McpProcess::killed_exit_code, "the server was killed without cleanup");
    const bool gone = wait_for_count(session.marker, false, seconds {15});
    test_support::expect_true(gone, "the containment stopped ffmpeg after the server was killed");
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
    const std::optional<int> bad_exit = bad.wait_exit(seconds {60});
    test_support::expect_true(bad_exit.has_value() && *bad_exit == 2, "a limit of zero is a usage error");

    McpProcess server {session.server_arguments({"--max-concurrent-exports", "3"}), session.root.path() / "server.log"};
    server.handshake();
    test_support::expect_eq(
        server.tool("get_capabilities", Json::object())["data"]["runs"]["concurrent_limit"].get<int>(),
        3,
        "the limit is applied");
}

} // namespace

#ifdef _WIN32
// Runs in a short-lived copy of this program with no console: joins the console of the server with the given process
// id and sends Ctrl+Break to that process's group, or Ctrl+C to the console. This program ignores Ctrl+C while it does.
auto send_console_event_from_helper(const std::string& event, const DWORD server_id) -> int {
    if (AttachConsole(server_id) == FALSE) {
        return 2;
    }
    auto sent = FALSE;
    if (event == "c") {
        SetConsoleCtrlHandler(nullptr, TRUE);
        sent = GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
    } else {
        sent = GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, server_id);
    }
    FreeConsole();
    return sent != FALSE ? 0 : 3;
}
#endif

auto main(const int argument_count, char** arguments) -> int {
#ifdef _WIN32
    if (argument_count == 4 && std::string {arguments[1]} == "--send-console-event") {
        return send_console_event_from_helper(arguments[2], static_cast<DWORD>(std::stoul(arguments[3])));
    }
#else
    static_cast<void>(argument_count);
    static_cast<void>(arguments);
#endif
#ifndef _WIN32
    // The servers' liveness files go in a folder this test owns and removes. test_a_forced_stop_does_not_orphan_ffmpeg
    // kills a server with SIGKILL, which leaves its liveness file behind; in the real temporary folder that file
    // would stay after every run.
    const TempDir server_temp {"runs e2e server temp"};
    ::setenv("TMPDIR", server_temp.path().c_str(), 1);
#endif
    const TempDir media {"runs e2e media"};
    const Path short_video = media.path() / "short_video.mp4";
    const Path slow = media.path() / "slow.mp4";
    make_video(short_video, "160x90", 6);
    make_video(slow, "1280x720", 60);

    test_an_export_is_followed_to_its_result(short_video);
    test_cancel_export_stops_ffmpeg(slow);
    test_end_of_input_reaps_ffmpeg(slow);
    test_termination_request_reaps_ffmpeg(slow);
#ifdef _WIN32
    test_ctrl_c_reaps_ffmpeg(slow);
#endif
    test_a_forced_stop_does_not_orphan_ffmpeg(slow);
    test_a_second_server_cannot_clobber_the_first(short_video);
    test_the_concurrency_option();
    return 0;
}
