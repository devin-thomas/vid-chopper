// End to end: starts the real VidChopperMCP executable, drives it over stdin and stdout against a clip made with
// the real ffmpeg, and checks what it sends back and what it leaves on disk.
#include "mcp_test_support.hpp"
#include "packaged_executables.hpp"
#include "services/process_runner.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

using namespace vidchopper;
using namespace vidchopper::mcp;
using mcp_test::initialize_params;
using mcp_test::modern_meta;
using mcp_test::notification;
using mcp_test::request;
using mcp_test::TempDir;
using mcp_test::write_file;

#ifndef VIDCHOPPER_MCP_EXECUTABLE
#error "VIDCHOPPER_MCP_EXECUTABLE must name the VidChopperMCP executable"
#endif

namespace {

struct RunResult {
    int exit_code {-1};
    std::string standard_output;
    std::string standard_error;
    std::vector<Json> messages;
};

[[nodiscard]] auto quoted(const Path& path) -> std::string {
    return "\"" + path_to_utf8(path) + "\"";
}

// Runs the server with the given input on stdin. Input that is fully written ahead of time ends the session with
// end of input, which the server answers by finishing the calls it has accepted.
[[nodiscard]] auto run_server(const Path& work,
    const std::string& arguments,
    const std::vector<std::string>& lines,
    const bool protocol = true) -> RunResult {
    static auto counter = 0;
    ++counter;
    const Path input = work / std::format("input {}.jsonl", counter);
    const Path output = work / std::format("output {}.jsonl", counter);
    const Path errors = work / std::format("errors {}.log", counter);
    auto text = std::string {};
    for (const std::string& line : lines) {
        text += line + "\n";
    }
    write_file(input, text);

    auto command = quoted(test_support::executable_under_test(VIDCHOPPER_MCP_EXECUTABLE, "VIDCHOPPER_PACKAGED_MCP"))
        + " " + arguments + " < " + quoted(input) + " > " + quoted(output) + " 2> " + quoted(errors);
#ifdef _WIN32
    command = "\"" + command + "\"";
#endif
#ifdef _WIN32
    // The folder names hold non-ASCII characters; the narrow std::system would read them in the Windows code page.
    const int status = _wsystem(path_from_utf8(command).wstring().c_str());
#else
    const int status = std::system(command.c_str());
#endif

    auto result = RunResult {};
#ifdef _WIN32
    result.exit_code = status;
#else
    result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    result.standard_output = mcp_test::read_file(output);
    result.standard_error = mcp_test::read_file(errors);
    auto stream = std::istringstream {result.standard_output};
    auto line = std::string {};
    while (protocol && std::getline(stream, line)) {
        // Stdout is protocol only: every line must be one complete JSON-RPC message.
        const Json message = Json::parse(line, nullptr, false);
        test_support::expect_true(!message.is_discarded() && message.is_object(), "stdout line is not JSON: " + line);
        test_support::expect_eq(
            message.value("jsonrpc", ""), std::string {"2.0"}, "stdout line is not JSON-RPC: " + line);
        result.messages.push_back(message);
    }
    return result;
}

[[nodiscard]] auto response_for(const RunResult& run, const int id) -> Json {
    for (const Json& message : run.messages) {
        if (message.contains("id") && message["id"] == id) {
            return message;
        }
    }
    test_support::fail(std::format("no response for id {}; stdout was: {}", id, run.standard_output));
    return Json {};
}

[[nodiscard]] auto call(const int id, const std::string_view name, Json arguments) -> std::string {
    return request(Json(id), "tools/call", Json {{"name", std::string {name}}, {"arguments", std::move(arguments)}});
}

auto make_clips(const Path& directory) -> std::pair<Path, Path> {
    // A narrow literal would be read in the Windows code page, so the UTF-8 name goes through path_from_utf8.
    const Path plain = directory / "source clips" / path_from_utf8("\xE6\xBA\x90 sample \xF0\x9F\x8E\xAC.mp4");
    std::filesystem::create_directories(plain.parent_path());
    const auto run = [](std::vector<std::string> arguments) -> void {
        const ProcessResult process = run_process(ProcessRequest {
            .executable = path_from_utf8("ffmpeg"),
            .arguments = std::move(arguments),
            .timeout = std::chrono::minutes {2},
            .stdout_limit_bytes = 64 * 1024,
            .stderr_limit_bytes = 16 * 1024,
        });
        test_support::expect_eq(
            process.state, ProcessExitState::Success, "ffmpeg should build the test clip: " + process.standard_error);
    };
    run({"-nostdin",
        "-y",
        "-f",
        "lavfi",
        "-i",
        "testsrc=size=160x90:rate=24",
        "-f",
        "lavfi",
        "-i",
        "sine=frequency=440:sample_rate=48000",
        "-t",
        "6",
        "-c:v",
        "libx264",
        "-preset",
        "ultrafast",
        "-pix_fmt",
        "yuv420p",
        "-c:a",
        "aac",
        path_to_utf8(plain)});

    const Path metadata = directory / "chapters.ffmetadata";
    write_file(metadata,
        ";FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=0\nEND=2000\ntitle=Opening\n"
        "[CHAPTER]\nTIMEBASE=1/1000\nSTART=2000\nEND=4500\ntitle=Middle\n"
        "[CHAPTER]\nTIMEBASE=1/1000\nSTART=4500\nEND=6000\ntitle=Closing\n");
    const Path chaptered = directory / "source clips" / "chaptered.mp4";
    run({"-nostdin",
        "-y",
        "-i",
        path_to_utf8(plain),
        "-i",
        path_to_utf8(metadata),
        "-map_metadata",
        "1",
        "-map_chapters",
        "1",
        "-c",
        "copy",
        path_to_utf8(chaptered)});
    return {plain, chaptered};
}

} // namespace

auto main() -> int {
    const TempDir root {"e2e \xE6\xBA\x90"};
    const Path work = root.path() / "work";
    std::filesystem::create_directories(work);
    const auto [plain, chaptered] = make_clips(root.path());
    const Path settings = root.path() / "config home" / "VidChopperCLI.ini";
    const std::string config = "--config " + quoted(settings);

    // Version and descriptor modes print and exit without starting the server.
    const RunResult version = run_server(work, "--version", {}, false);
    test_support::expect_eq(version.exit_code, 0, "--version exits cleanly");
    test_support::expect_true(
        version.standard_output.starts_with("VidChopperMCP "), "--version prints the product name and version");
    const RunResult help = run_server(work, "--help", {}, false);
    test_support::expect_eq(help.exit_code, 0, "--help exits cleanly");
    const RunResult bad_option = run_server(work, "--no-such-option", {}, false);
    test_support::expect_eq(bad_option.exit_code, 2, "an unknown option is a usage error");
    test_support::expect_true(bad_option.standard_output.empty(), "and prints nothing on stdout");

    const RunResult describe = run_server(work, "--describe", {}, false);
    test_support::expect_eq(describe.exit_code, 0, "--describe exits cleanly");
    const Json descriptor = Json::parse(describe.standard_output);
    test_support::expect_eq(descriptor["tools"].size(), size_t {20}, "--describe lists the twenty tools");
    test_support::expect_eq(descriptor["transport"].get<std::string>(), std::string {"stdio"}, "over stdio");
    test_support::expect_eq(
        descriptor["protocol"]["current"].get<std::string>(), std::string {"2026-07-28"}, "and the protocol revisions");

    // A handshake session. The encoder check runs ffmpeg first: if the child could read the server's stdin it would
    // swallow the requests that follow, and they would go unanswered.
    const auto before_session = mcp_test::tree_snapshot(root.path());
    const Path saved = root.path() / "saved" / "my chapters.json";
    const Path clips_directory = root.path() / "clips out";
    const auto chapter_list = Json::parse(
        R"([{"name":"Opening","start":"00:00:00.000","end":"00:00:03.000"},{"name":"Rest","start":"00:00:03.000","end":"00:00:05.500"}])");
    const RunResult session = run_server(work,
        config,
        {request(Json(1), "initialize", initialize_params("2025-11-25")),
            notification("notifications/initialized"),
            request(Json(2), "tools/list"),
            call(3, "get_capabilities", Json {{"check_encoders", true}}),
            call(4, "probe_video", Json {{"source", path_to_utf8(chaptered)}}),
            "this is not json",
            call(5,
                "validate_chapters",
                Json {{"source", path_to_utf8(plain)}, {"chapter_source", Json {{"kind", "embedded"}}}}),
            call(6, "generate_chapters", Json {{"source", path_to_utf8(plain)}, {"count", 4}}),
            call(7,
                "plan_export",
                Json {{"jobs",
                          Json::array({Json {{"source", path_to_utf8(chaptered)},
                                           {"chapter_source", Json {{"kind", "embedded"}}}},
                              Json {{"source", path_to_utf8(plain)},
                                  {"chapter_source", Json {{"kind", "inline"}, {"chapters", chapter_list}}},
                                  {"output_directory", path_to_utf8(clips_directory)},
                                  {"settings", Json {{"crf", 21}}}}})},
                    {"include_commands", true}}),
            call(8,
                "save_chapter_file",
                Json {{"path", path_to_utf8(saved)}, {"chapters", chapter_list}, {"source", path_to_utf8(plain)}}),
            request(Json(11), "ping"),
            request(Json(12), "no/such/method")});

    test_support::expect_eq(session.exit_code, 0, "the session ends cleanly at end of input");
    test_support::expect_eq(response_for(session, 1)["result"]["protocolVersion"].get<std::string>(),
        std::string {"2025-11-25"},
        "the revision is negotiated");
    const Json listed = response_for(session, 2)["result"]["tools"];
    auto names = std::vector<std::string> {};
    for (const Json& tool : listed) {
        names.push_back(tool["name"].get<std::string>());
        test_support::expect_true(
            tool.contains("inputSchema") && tool.contains("outputSchema"), "every tool has both schemas");
    }
    const auto expected_names = std::vector<std::string> {"get_capabilities",
        "probe_video",
        "read_chapter_file",
        "generate_chapters",
        "validate_chapters",
        "save_chapter_file",
        "plan_export",
        "get_window",
        "open_in_window",
        "edit_chapters",
        "undo_edit",
        "show_chapter",
        "set_window_output",
        "get_frames",
        "start_export",
        "list_export_jobs",
        "get_export_status",
        "cancel_export",
        "get_export_result",
        "verify_outputs"};
    test_support::expect_true(names == expected_names, "the twenty tools are listed in order");

    const Json capabilities = response_for(session, 3)["result"]["structuredContent"];
    test_support::expect_true(capabilities["ok"].get<bool>(), "capabilities succeeds");
    test_support::expect_true(
        capabilities["data"]["media_tools"]["ready"].get<bool>(), "the real ffmpeg and ffprobe are found");
    test_support::expect_true(
        !capabilities["data"]["media_tools"]["ffprobe"]["version"].get<std::string>().empty(), "with a version");

    const Json probed = response_for(session, 4)["result"]["structuredContent"];
    test_support::expect_true(probed["ok"].get<bool>(), "the real clip is probed: " + probed.dump());
    test_support::expect_true(
        probed["data"]["duration_ms"].get<int>() >= 5500 && probed["data"]["duration_ms"].get<int>() <= 6500,
        "its duration is read");
    test_support::expect_eq(probed["data"]["embedded_chapters"].size(), size_t {3}, "its embedded chapters are read");
    test_support::expect_eq(
        probed["data"]["embedded_chapters"][1]["name"].get<std::string>(), std::string {"Middle"}, "with titles");
    test_support::expect_eq(probed["data"]["embedded_chapters"][1]["end_ms"].get<int>(), 4500, "and times");
    test_support::expect_eq(probed["data"]["frame_rate"]["numerator"].get<int>(), 24, "and the frame rate");
    test_support::expect_eq(probed["data"]["streams"][0]["width"].get<int>(), 160, "and the picture width");
    test_support::expect_eq(probed["data"]["streams"][0]["height"].get<int>(), 90, "and height");

    test_support::expect_true(!response_for(session, 5)["result"]["structuredContent"]["data"]["valid"].get<bool>(),
        "a clip with no embedded chapters has none to validate");
    test_support::expect_eq(response_for(session, 6)["result"]["structuredContent"]["data"]["chapter_count"].get<int>(),
        4,
        "even chapters are generated");

    const Json plan = response_for(session, 7)["result"]["structuredContent"];
    test_support::expect_true(plan["ok"].get<bool>(), "the plan succeeds: " + plan.dump());
    test_support::expect_eq(plan["data"]["jobs"].size(), size_t {2}, "both jobs are planned");
    test_support::expect_eq(plan["data"]["jobs"][1]["output_directory"].get<std::string>(),
        path_to_utf8(clips_directory),
        "the explicit folder is used");
    test_support::expect_eq(
        plan["data"]["jobs"][1]["settings"]["crf"].get<int>(), 21, "the setting override is applied");
    test_support::expect_eq(plan["data"]["jobs"][0]["segments"][0]["output_path"].get<std::string>(),
        path_to_utf8(chaptered.parent_path() / "chaptered_chapters" / "01 - Opening.mp4"),
        "the default output path is exact");
    const Json& command = plan["data"]["jobs"][1]["segments"][0]["command"];
    test_support::expect_eq(command.back().get<std::string>(),
        plan["data"]["jobs"][1]["segments"][0]["output_path"].get<std::string>(),
        "the command writes the planned path");
    test_support::expect_true(std::ranges::find(command, Json("-y")) == command.end(), "and cannot overwrite");
    test_support::expect_true(
        std::ranges::find(command, Json("-protocol_whitelist")) != command.end(), "and reads only local files");

    test_support::expect_true(response_for(session, 8)["result"]["structuredContent"]["ok"].get<bool>(),
        "the ChapterFile is saved: " + response_for(session, 8).dump());
    test_support::expect_true(std::filesystem::is_regular_file(saved), "and exists");
    test_support::expect_true(response_for(session, 11)["result"].is_object(), "ping is answered");
    test_support::expect_eq(
        response_for(session, 12)["error"]["code"].get<int>(), -32601, "an unknown method is a protocol error");
    auto parse_errors = 0;
    for (const Json& message : session.messages) {
        parse_errors += message.contains("error") && message["error"]["code"] == -32700 ? 1 : 0;
    }
    test_support::expect_eq(parse_errors, 1, "the garbage line got one parse error");

    // Nothing but the saved ChapterFile (and its folder) was created, and no settings were written.
    auto after_session = mcp_test::tree_snapshot(root.path());
    std::erase_if(after_session, [&](const std::string& entry) -> bool {
        return entry.find("output ") != std::string::npos || entry.find("input ") != std::string::npos
            || entry.find("errors ") != std::string::npos;
    });
    auto expected_before = before_session;
    std::erase_if(expected_before, [&](const std::string& entry) -> bool {
        return entry.find("output ") != std::string::npos || entry.find("input ") != std::string::npos
            || entry.find("errors ") != std::string::npos;
    });
    test_support::expect_eq(
        after_session.size(), expected_before.size() + 2, "only the saved file and its folder were created");
    test_support::expect_true(!std::filesystem::exists(settings.parent_path()), "the settings folder was not created");
    test_support::expect_true(!std::filesystem::exists(clips_directory), "the planned output folder was not created");
    test_support::expect_true(
        !std::filesystem::exists(chaptered.parent_path() / "chaptered_chapters"), "nor the default one");

    // Requests run side by side, so a request that depends on an earlier one is sent after its answer: a second
    // session uses the saved file and then tries to save over it.
    const std::string saved_before = mcp_test::read_file(saved);
    const RunResult follow_up = run_server(work,
        config,
        {request(Json(1), "initialize", initialize_params("2025-06-18")),
            call(2,
                "plan_export",
                Json {{"jobs",
                    Json::array({Json {{"source", path_to_utf8(plain)},
                        {"chapter_source", Json {{"kind", "file"}, {"path", path_to_utf8(saved)}}}}})}}),
            call(3, "read_chapter_file", Json {{"path", path_to_utf8(saved)}, {"source", path_to_utf8(plain)}})});
    test_support::expect_true(response_for(follow_up, 2)["result"]["structuredContent"]["ok"].get<bool>(),
        "the saved file is usable in a plan");
    test_support::expect_true(
        response_for(follow_up, 3)["result"]["structuredContent"]["data"]["valid"].get<bool>(), "and reads back valid");
    const RunResult overwrite = run_server(work,
        config,
        {request(Json(1), "initialize", initialize_params()),
            call(2, "save_chapter_file", Json {{"path", path_to_utf8(saved)}, {"chapters", chapter_list}})});
    const Json collision = response_for(overwrite, 2)["result"]["structuredContent"];
    test_support::expect_true(!collision["ok"].get<bool>(), "saving to the same path again fails");
    test_support::expect_eq(
        collision["error"]["code"].get<std::string>(), std::string {"OUTPUT_COLLISION"}, "as a collision");
    test_support::expect_eq(mcp_test::read_file(saved), saved_before, "and the saved file is byte for byte unchanged");

    // Diagnostics stay on stderr and stay small.
    test_support::expect_true(
        session.standard_error.find("ready on stdio") != std::string::npos, "stderr says the server is ready");
    test_support::expect_true(session.standard_error.size() < 4096, "stderr is bounded");
    test_support::expect_true(
        session.standard_error.find(path_to_utf8(plain)) == std::string::npos, "and does not echo request paths");

    // A stateless session on the current revision needs no handshake.
    const RunResult modern = run_server(work,
        config,
        {request(Json(1), "server/discover", Json {{"_meta", modern_meta()}}),
            request(Json(2),
                "tools/call",
                Json {{"name", "probe_video"},
                    {"arguments", Json {{"source", path_to_utf8(plain)}}},
                    {"_meta", modern_meta()}}),
            request(Json(3),
                "tools/list",
                Json {{"_meta",
                    Json {{"io.modelcontextprotocol/protocolVersion", "2099-01-01"},
                        {"io.modelcontextprotocol/clientCapabilities", Json::object()}}}}),
            request(Json(4), "tools/list")});
    test_support::expect_eq(modern.exit_code, 0, "a stateless session ends cleanly");
    test_support::expect_eq(response_for(modern, 1)["result"]["supportedVersions"][0].get<std::string>(),
        std::string {"2026-07-28"},
        "discover answers");
    test_support::expect_eq(response_for(modern, 2)["result"]["resultType"].get<std::string>(),
        std::string {"complete"},
        "a stateless call completes");
    test_support::expect_true(
        response_for(modern, 2)["result"]["structuredContent"]["ok"].get<bool>(), "and probes the clip");
    test_support::expect_eq(
        response_for(modern, 3)["error"]["code"].get<int>(), -32022, "an unsupported revision gets the version error");
    test_support::expect_eq(response_for(modern, 4)["error"]["code"].get<int>(),
        -32602,
        "a request with no handshake and no _meta is refused");

    // Garbage in, errors out, clean exit.
    const RunResult garbage = run_server(
        work, config, {"{", "[]", "{\"jsonrpc\":\"2.0\"}", "null", "\xC3\x28", std::string(2 * 1024 * 1024, 'z')});
    test_support::expect_eq(garbage.exit_code, 0, "malformed input does not crash the server");
    test_support::expect_eq(garbage.messages.size(), size_t {6}, "every bad line gets exactly one error");
    for (const Json& message : garbage.messages) {
        test_support::expect_true(message.contains("error"), "and each is an error");
    }
    return 0;
}
