// `VidChopperCLI live ...` over the real connection to a scripted window.
#include "cli/cli_app.hpp"
#include "core/path_utils.hpp"
#include "live_window_support.hpp"
#include "test_support.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace vidchopper;
using live_test::Json;

namespace {

struct Run {
    CliExitCode code {CliExitCode::Error};
    std::string text;
    Json document;
};

[[nodiscard]] auto run(std::vector<std::string> arguments) -> Run {
    arguments.insert(arguments.begin(), "live");
    auto output = std::ostringstream {};
    auto errors = std::ostringstream {};
    const CliExitCode code = run_cli(CliRunRequest {
        .arguments = std::move(arguments),
        .executable_path = "VidChopperCLI",
        .output = output,
        .error_output = errors,
    });
    return Run {.code = code, .text = output.str(), .document = Json::parse(output.str(), nullptr, false)};
}

[[nodiscard]] auto error_of(const Run& result) -> std::string {
    return result.document["ok"].get<bool>() ? std::string {} : result.document["error"]["code"].get<std::string>();
}

auto test_edit_session() -> void {
    auto window = live_test::ScriptedWindow {"/videos/talk.mp4"};
    const std::string id = live_test::own_process_id();
    const Run shown = run({"show", "--window", id});
    test_support::expect_eq(error_of(shown), std::string {}, "the window can be read");
    const auto revision = shown.document["data"]["revision"].get<std::string>();
    const auto chapter = shown.document["data"]["chapters"][0]["id"].get<std::string>();
    const std::string operations = Json::array({Json {{"op", "rename"}, {"id", chapter}, {"name", "Intro"}}}).dump();
    const Run edited = run({"edit",
        "--window",
        id,
        "--as",
        "Tester",
        "--base-revision",
        revision,
        "--label",
        "Name it",
        "--operations",
        operations});
    test_support::expect_eq(error_of(edited), std::string {}, "and edited");
    test_support::expect_true(edited.document["data"]["shown"].get<bool>(), "the reply comes after the paint");
    test_support::expect_eq(window.chapters()[0].name, std::string {"Intro"}, "the window has the edit");
    test_support::expect_eq(window.agent_names().front(), std::string {"Tester"}, "and shows the name that was given");
    const Run stale = run({"edit", "--window", id, "--base-revision", revision, "--operations", operations});
    test_support::expect_eq(error_of(stale), std::string {"EDIT_CONFLICT"}, "a stale edit is refused");
    test_support::expect_true(stale.code == CliExitCode::ValidationError, "with exit code 1");
    test_support::expect_eq(error_of(run({"undo", "--window", id, "--as", "Somebody"})),
        std::string {"NOTHING_TO_UNDO"},
        "undo goes by name");
    test_support::expect_eq(
        error_of(run({"undo", "--window", id, "--as", "Tester"})), std::string {}, "each call is one");
    test_support::expect_eq(window.chapters()[0].name, std::string {"One"}, "the edit is gone");
    test_support::expect_eq(
        error_of(run({"select", chapter, "--edge", "end", "--window", id})), std::string {}, "a chapter can be shown");
}

auto test_output_and_export() -> void {
    auto window = live_test::ScriptedWindow {"/videos/talk.mp4"};
    const std::string id = live_test::own_process_id();
    test_support::expect_eq(error_of(run({"output", "--window", id, "--container", "mkv", "--crf", "20"})),
        std::string {},
        "the output can be changed");
    test_support::expect_true(window.last_output == Json {{"container", "mkv"}, {"crf", 20}}, "with just these values");
    auto finisher = std::jthread {[&window]() {
        std::this_thread::sleep_for(std::chrono::milliseconds {150});
        window.finish_export("succeeded");
    }};
    const Run exported = run({"export", "--window", id, "--wait", "30"});
    test_support::expect_eq(exported.document["data"]["export"]["state"].get<std::string>(),
        std::string {"succeeded"},
        "and followed to the end");
}

auto test_mistakes() -> void {
    test_support::expect_true(run({}).text.starts_with("Usage: VidChopperCLI live"), "no command shows the help");
    for (const std::vector<std::string>& arguments : std::vector<std::vector<std::string>> {
             {"dance"},
             {"show", "--loud", "yes"},
             {"show", "--window"},
             {"open"},
             {"select"},
             {"undo", "everything"},
         }) {
        const Run result = run(arguments);
        test_support::expect_eq(error_of(result), std::string {"INVALID_ARGUMENT"}, "a mistake is explained as JSON");
    }
    test_support::expect_eq(
        error_of(run({"show", "--window", "1"})), std::string {"NO_WINDOW"}, "a window that is not there");
    test_support::expect_eq(
        error_of(run({"open", "/no/such/video.mp4"})), std::string {"SOURCE_NOT_FOUND"}, "a video that is not there");
}

} // namespace

auto main() -> int {
    try {
        test_edit_session();
        test_output_and_export();
        test_mistakes();
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
