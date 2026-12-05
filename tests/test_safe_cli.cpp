#include "cli/cli_app.hpp"
#include "core/path_utils.hpp"
#include "request/request_resolver.hpp"
#include "services/create_only_export.hpp"
#include "services/export_engine.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace vidchopper;
using Json = nlohmann::json;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

[[nodiscard]] auto contains(const std::string& text, const std::string& needle) -> bool {
    return text.find(needle) != std::string::npos;
}

// A fake ffprobe and ffmpeg. ffprobe answers 6 seconds for the source and
// `staged_duration` for any other file; ffmpeg writes the file named by its
// last argument. `ffmpeg_hook` may act first and may replace the result.
struct FakeTools {
    std::vector<ProcessRequest> ffmpeg_requests;
    size_t probe_calls {0};
    Path source_path;
    std::string staged_duration {"2"};
    bool probe_fails {false};
    std::function<std::optional<ProcessResult>(size_t call, const Path& output)> ffmpeg_hook;

    [[nodiscard]] auto executor() -> ProcessExecutor {
        return [this](const ProcessRequest& request) -> ProcessResult {
            const std::string tool = path_to_utf8(request.executable.filename());
            if (tool == "ffprobe") {
                ++probe_calls;
                if (probe_fails) {
                    return ProcessResult {.state = ProcessExitState::FailedStart, .error_message = "not found"};
                }
                const bool is_source = path_from_utf8(request.arguments.back()) == source_path;
                return ProcessResult {
                    .state = ProcessExitState::Success,
                    .standard_output = std::string {R"({"format":{"duration":")"} + (is_source ? "6" : staged_duration)
                        + R"("},"streams":[{"codec_type":"video","avg_frame_rate":"30/1"}],"chapters":[]})",
                };
            }
            ffmpeg_requests.push_back(request);
            const Path output = path_from_utf8(request.arguments.back());
            if (ffmpeg_hook) {
                if (const std::optional<ProcessResult> replaced = ffmpeg_hook(ffmpeg_requests.size(), output);
                    replaced.has_value()) {
                    return *replaced;
                }
            }
            write_file(output, "rendered " + std::to_string(ffmpeg_requests.size()));
            return ProcessResult {.state = ProcessExitState::Success};
        };
    }
};

struct Case {
    Path root;
    Path source;
    Path config;
    Path executable;

    [[nodiscard]] auto settings_directory() const -> Path {
        return executable.parent_path();
    }
    [[nodiscard]] auto clips_directory() const -> Path {
        return root / "input_chapters";
    }
};

auto write_config(const Path& path, const std::vector<std::string>& names) -> void {
    auto text = std::string {R"({"version":1,"encoder":{"crf":30,"preset":"ultrafast"},"chapters":[)"};
    for (size_t index = 0; index < names.size(); ++index) {
        text += (index == 0 ? "" : ",");
        text += R"({"name":")" + names[index] + R"(","start":)" + std::to_string(index * 2000) + R"(,"end":)"
            + std::to_string((index + 1) * 2000) + "}";
    }
    text += "]}\n";
    write_file(path, text);
}

[[nodiscard]] auto make_case(const Path& base, const std::string& name) -> Case {
    auto made = Case {.root = base / name};
    made.source = made.root / "input.mp4";
    made.config = made.root / "chapters.json";
    made.executable = made.root / "bin" / "VidChopperCLI.exe";
    write_file(made.source, "source video bytes " + name);
    write_config(made.config, {"One", "Two"});
    return made;
}

struct RunSnapshot {
    CliExitCode exit_code {CliExitCode::Error};
    std::string output;
    std::string error_output;
};

[[nodiscard]] auto run(const Case& test_case, std::vector<std::string> arguments, FakeTools& tools) -> RunSnapshot {
    tools.source_path = test_case.source;
    arguments.emplace_back("--portable");
    auto output = std::ostringstream {};
    auto error_output = std::ostringstream {};
    const auto request = CliRunRequest {
        .arguments = std::move(arguments),
        .executable_path = test_case.executable,
        .output = output,
        .error_output = error_output,
        .process_executor = tools.executor(),
    };
    const CliExitCode exit_code = run_cli(request);
    return RunSnapshot {.exit_code = exit_code, .output = output.str(), .error_output = error_output.str()};
}

[[nodiscard]] auto safe_args(const Case& test_case, std::vector<std::string> extra = {}) -> std::vector<std::string> {
    auto arguments = std::vector<std::string> {path_to_utf8(test_case.source), path_to_utf8(test_case.config)};
    arguments.emplace_back("--non-destructive");
    arguments.insert(arguments.end(), extra.begin(), extra.end());
    return arguments;
}

// Every regular file under `root` with its bytes, keyed by path relative to
// `root`.
// Path text with '/' separators on every platform, so expectations read the same everywhere.
[[nodiscard]] auto generic_utf8(const Path& path) -> std::string {
    const std::u8string text = path.generic_u8string();
    return std::string {text.begin(), text.end()};
}

[[nodiscard]] auto snapshot_tree(const Path& root) -> std::map<std::string, std::string> {
    auto files = std::map<std::string, std::string> {};
    auto error = std::error_code {};
    if (!std::filesystem::exists(root, error)) {
        return files;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator {root}) {
        if (entry.is_regular_file()) {
            files[generic_utf8(std::filesystem::relative(entry.path(), root))] = read_file(entry.path());
        }
    }
    return files;
}

[[nodiscard]] auto parse_json(const std::string& text) -> Json {
    const Json parsed = Json::parse(text, nullptr, false);
    test_support::expect_true(!parsed.is_discarded(), "stdout should be exactly one JSON document");
    return parsed;
}

[[nodiscard]] auto relative_to(const std::string& absolute, const Path& root) -> std::string {
    return generic_utf8(std::filesystem::relative(path_from_utf8(absolute), root));
}

[[nodiscard]] auto relative_paths(const Json& paths, const Path& root) -> std::vector<std::string> {
    auto result = std::vector<std::string> {};
    for (const Json& path : paths) {
        result.push_back(relative_to(path.get<std::string>(), root));
    }
    return result;
}

[[nodiscard]] auto manifest_names(const Path& directory) -> std::vector<std::string> {
    auto names = std::vector<std::string> {};
    for (const std::string& name : test_process_support::list_names(directory)) {
        if (name.starts_with("vidchopper-manifest-")) {
            names.push_back(name);
        }
    }
    return names;
}

auto expect_no_settings(const Case& test_case, const std::string& label) -> void {
    test_support::expect_true(
        !std::filesystem::exists(test_case.settings_directory()), label + ": no settings file or folder is created");
}

[[nodiscard]] auto first_error_code(const Json& document) -> std::string {
    return document["error"]["code"].get<std::string>();
}

// ---- Scenarios ----

auto test_dry_run_is_read_only(const Path& base) -> void {
    const Case test_case = make_case(base, "dry-run");
    auto tools = FakeTools {};
    const auto before = snapshot_tree(test_case.root);

    const RunSnapshot dry =
        run(test_case, safe_args(test_case, {"--dry-run", "--json", "--execution-id", "plan-1"}), tools);
    test_support::expect_eq(dry.exit_code, CliExitCode::Success, "a safe dry run succeeds");
    test_support::expect_true(dry.error_output.empty(), "a JSON dry run prints nothing on stderr");
    test_support::expect_eq(tools.probe_calls, size_t {1}, "a dry run probes the source once");
    test_support::expect_true(tools.ffmpeg_requests.empty(), "a dry run never starts ffmpeg");
    test_support::expect_eq(snapshot_tree(test_case.root), before, "a dry run changes no file");
    test_support::expect_true(!std::filesystem::exists(test_case.clips_directory()), "a dry run creates no folder");
    expect_no_settings(test_case, "dry run");

    const Json document = parse_json(dry.output);
    test_support::expect_true(document["ok"].get<bool>(), "ok is true");
    test_support::expect_eq(document["exit_code"].get<int>(), 0, "exit code is in the document");
    test_support::expect_eq(document["data"]["mode"].get<std::string>(), std::string {"dry_run"}, "mode");
    test_support::expect_eq(document["data"]["status"].get<std::string>(), std::string {"planned"}, "status");
    test_support::expect_eq(document["data"]["execution_id"].get<std::string>(), std::string {"plan-1"}, "id");
    test_support::expect_eq(
        document["data"]["policy"]["overwrite"].get<std::string>(), std::string {"never"}, "policy");
    const Json& artifacts = document["data"]["artifacts"];
    test_support::expect_eq(artifacts.size(), size_t {3}, "two clips and one manifest are planned");
    test_support::expect_eq(relative_to(artifacts[0]["path"].get<std::string>(), test_case.root),
        std::string {"input_chapters/01 - One.mp4"},
        "the first clip path is exact");
    test_support::expect_eq(relative_to(artifacts[2]["path"].get<std::string>(), test_case.root),
        std::string {"input_chapters/vidchopper-manifest-plan-1-1.json"},
        "the manifest name carries the execution id");
    test_support::expect_true(
        path_from_utf8(artifacts[0]["path"].get<std::string>()).is_absolute(), "paths are absolute");
    const Json& command = document["data"]["jobs"][0]["clips"][0]["command"];
    test_support::expect_eq(command[1].get<std::string>(), std::string {"-n"}, "the planned command never overwrites");
    test_support::expect_true(std::ranges::find(command, Json {"-y"}) == command.end(), "no -y in the plan");
}

auto test_direct_export_needs_no_prompt(const Path& base) -> void {
    const Case test_case = make_case(base, "direct");
    auto tools = FakeTools {};
    const RunSnapshot result = run(test_case, safe_args(test_case, {"--json", "--execution-id", "run-1"}), tools);
    test_support::expect_eq(result.exit_code, CliExitCode::Success, "a requested safe export runs without a prompt");
    test_support::expect_true(result.error_output.empty(), "nothing is printed on stderr");
    const Json document = parse_json(result.output);
    test_support::expect_eq(document["data"]["status"].get<std::string>(), std::string {"succeeded"}, "status");
    test_support::expect_eq(document["data"]["summary"]["created"].get<int>(), 3, "two clips and one manifest");
    test_support::expect_eq(relative_paths(document["data"]["media_paths"], test_case.root),
        std::vector<std::string> {"input_chapters/01 - One.mp4", "input_chapters/02 - Two.mp4"},
        "the exact clip paths are returned");
    test_support::expect_eq(relative_paths(document["data"]["manifest_paths"], test_case.root),
        std::vector<std::string> {"input_chapters/vidchopper-manifest-run-1-1.json"},
        "the exact manifest path is returned");
    test_support::expect_true(
        document["data"]["jobs"][0]["clips"][0]["verified"].get<bool>(), "durations are verified");
    test_support::expect_eq(
        document["data"]["jobs"][0]["clips"][0]["state"].get<std::string>(), std::string {"created"}, "clip state");
    test_support::expect_true(!document["data"]["jobs"][0]["clips"][0]["publication_method"].get<std::string>().empty(),
        "the publication method is recorded");

    test_support::expect_eq(tools.ffmpeg_requests.size(), size_t {2}, "one ffmpeg run per clip");
    for (const ProcessRequest& request : tools.ffmpeg_requests) {
        test_support::expect_eq(request.arguments.front(), std::string {"-n"}, "-n comes first");
        test_support::expect_true(std::ranges::find(request.arguments, "-y") == request.arguments.end(), "never -y");
    }
    test_support::expect_true(!std::filesystem::exists(test_case.clips_directory() / "vidchopper-manifest.json"),
        "the fixed legacy manifest name is not used");
    test_support::expect_eq(manifest_names(test_case.clips_directory()),
        std::vector<std::string> {"vidchopper-manifest-run-1-1.json"},
        "one unique manifest");
    expect_no_settings(test_case, "export");

    // The manifest records the run; the executed clips are real files.
    test_support::expect_eq(
        read_file(test_case.clips_directory() / "01 - One.mp4"), std::string {"rendered 1"}, "clip 1");
    test_support::expect_true(
        contains(read_file(test_case.clips_directory() / "vidchopper-manifest-run-1-1.json"), "run-1"),
        "the manifest carries the execution id");

    // Text mode: progress and a summary on stdout, nothing on stderr.
    const Case text_case = make_case(base, "direct-text");
    auto text_tools = FakeTools {};
    const RunSnapshot text = run(text_case, safe_args(text_case), text_tools);
    test_support::expect_eq(text.exit_code, CliExitCode::Success, "text mode succeeds");
    test_support::expect_true(contains(text.output, "Exporting Job 1/1, Chapter 1/2"), "progress is printed");
    test_support::expect_true(contains(text.output, "01 - One.mp4 [created]"), "created clips are listed");
    test_support::expect_true(contains(text.output, "Summary: artifacts=3, planned=0, created=3"), "summary line");
    test_support::expect_true(text.error_output.empty(), "text mode prints no errors on success");
}

auto test_collisions_are_reported_not_resolved(const Path& base) -> void {
    const Case test_case = make_case(base, "collision");
    auto tools = FakeTools {};
    test_support::expect_eq(
        run(test_case, safe_args(test_case, {"--json", "--execution-id", "first"}), tools).exit_code,
        CliExitCode::Success,
        "the first run succeeds");
    const auto before = snapshot_tree(test_case.root);
    const size_t ffmpeg_calls_before = tools.ffmpeg_requests.size();

    const RunSnapshot second = run(test_case, safe_args(test_case, {"--json", "--execution-id", "second"}), tools);
    test_support::expect_eq(second.exit_code, CliExitCode::ValidationError, "a collision exits 1");
    test_support::expect_eq(snapshot_tree(test_case.root), before, "a collision changes nothing");
    test_support::expect_eq(tools.ffmpeg_requests.size(), ffmpeg_calls_before, "no ffmpeg runs on a collision");
    expect_no_settings(test_case, "collision");

    const Json document = parse_json(second.output);
    test_support::expect_true(!document["ok"].get<bool>(), "ok is false");
    test_support::expect_eq(first_error_code(document), std::string {"OUTPUT_COLLISION"}, "error code");
    test_support::expect_true(
        document["error"]["retryable"].get<bool>(), "collisions are retryable with a new destination");
    const Json& collisions = document["error"]["details"]["collisions"];
    test_support::expect_eq(collisions.size(), size_t {2}, "both clips collide");
    test_support::expect_eq(collisions[0]["reason"].get<std::string>(), std::string {"target-exists"}, "reason");
    test_support::expect_eq(relative_to(collisions[1]["path"].get<std::string>(), test_case.root),
        std::string {"input_chapters/02 - Two.mp4"},
        "the exact path is reported");
    test_support::expect_eq(document["data"]["jobs"][0]["clips"][0]["state"].get<std::string>(),
        std::string {"collision"},
        "the clip state says collision");
    test_support::expect_eq(document["data"]["status"].get<std::string>(), std::string {"collision"}, "status");

    // The same collision as text and as a dry run.
    const RunSnapshot text = run(test_case, safe_args(test_case), tools);
    test_support::expect_eq(text.exit_code, CliExitCode::ValidationError, "text mode exits 1");
    test_support::expect_true(contains(text.error_output, "Error OUTPUT_COLLISION"), "text mode names the code");
    test_support::expect_true(contains(text.error_output, "01 - One.mp4"), "text mode names the path");
    const RunSnapshot dry = run(test_case, safe_args(test_case, {"--dry-run", "--json"}), tools);
    test_support::expect_eq(dry.exit_code, CliExitCode::ValidationError, "a dry run reports the collision with exit 1");
    test_support::expect_eq(first_error_code(parse_json(dry.output)), std::string {"OUTPUT_COLLISION"}, "dry run code");
    test_support::expect_eq(snapshot_tree(test_case.root), before, "still nothing changed");

    // An agent retries with another destination.
    const Path alternate = test_case.root / "alternate";
    const RunSnapshot retried =
        run(test_case, safe_args(test_case, {"--json", "--output-directory", path_to_utf8(alternate)}), tools);
    test_support::expect_eq(retried.exit_code, CliExitCode::Success, "an alternate destination succeeds");
    const Json retry_document = parse_json(retried.output);
    test_support::expect_eq(relative_paths(retry_document["data"]["media_paths"], test_case.root),
        std::vector<std::string> {"alternate/01 - One.mp4", "alternate/02 - Two.mp4"},
        "clips land in the alternate directory");
    for (const auto& [name, bytes] : before) {
        test_support::expect_eq(
            read_file(test_case.root / name), bytes, "the earlier files are byte-identical: " + name);
    }
}

auto test_unsafe_flags_are_rejected(const Path& base) -> void {
    const Case test_case = make_case(base, "unsafe-flags");
    auto tools = FakeTools {};
    for (const std::string flag : {"-y", "--yes", "--overwrite", "--force", "--skip-existing", "--no-confirm"}) {
        for (const bool flag_first : {false, true}) {
            auto arguments = std::vector<std::string> {path_to_utf8(test_case.source), path_to_utf8(test_case.config)};
            if (flag_first) {
                arguments.push_back(flag);
                arguments.emplace_back("--non-destructive");
            } else {
                arguments.emplace_back("--non-destructive");
                arguments.push_back(flag);
            }
            const RunSnapshot result = run(test_case, arguments, tools);
            test_support::expect_eq(result.exit_code, CliExitCode::ValidationError, flag + " is rejected with exit 1");
            test_support::expect_true(contains(result.error_output, "Option " + flag + " cannot be combined"),
                flag + " is named in the error");
            test_support::expect_true(contains(result.error_output, "Usage:"), "usage follows the error");
        }
    }
    // With --json the rejection is data too.
    const RunSnapshot rejected_as_json = run(test_case, safe_args(test_case, {"--json", "-y"}), tools);
    test_support::expect_eq(rejected_as_json.exit_code, CliExitCode::ValidationError, "exit 1 with --json");
    test_support::expect_true(rejected_as_json.error_output.empty(), "the JSON rejection leaves stderr empty");
    const Json rejection = parse_json(rejected_as_json.output);
    test_support::expect_eq(first_error_code(rejection), std::string {"INVALID_ARGUMENT"}, "code");
    test_support::expect_true(
        contains(rejection["error"]["message"].get<std::string>(), "-y cannot be combined"), "message");
    test_support::expect_eq(tools.probe_calls, size_t {0}, "a rejected flag starts no process");
    expect_no_settings(test_case, "rejected flags");

    // Without safe mode the same flag stays an unknown option, as before.
    const RunSnapshot ordinary =
        run(test_case, {path_to_utf8(test_case.source), path_to_utf8(test_case.config), "-y"}, tools);
    test_support::expect_true(contains(ordinary.error_output, "Unknown option: -y"), "ordinary mode is unchanged");

    for (const std::string flag : {"--json", "--output-directory", "--execution-id"}) {
        auto arguments =
            std::vector<std::string> {path_to_utf8(test_case.source), path_to_utf8(test_case.config), flag};
        if (flag != "--json") {
            arguments.emplace_back("value");
        }
        const RunSnapshot result = run(test_case, arguments, tools);
        test_support::expect_eq(result.exit_code, CliExitCode::ValidationError, flag + " needs safe mode");
        test_support::expect_true(contains(result.error_output, flag + " requires --non-destructive."), flag);
    }

    const RunSnapshot bad_id = run(test_case, safe_args(test_case, {"--json", "--execution-id", "bad id!"}), tools);
    test_support::expect_eq(bad_id.exit_code, CliExitCode::ValidationError, "an invalid execution id exits 1");
    test_support::expect_eq(first_error_code(parse_json(bad_id.output)), std::string {"INVALID_ARGUMENT"}, "code");
}

auto test_inherited_overwrite_preference_is_neutralized(const Path& base) -> void {
    const Case test_case = make_case(base, "inherited");
    write_file(test_case.settings_directory() / "VidChopperCLI.ini",
        "output.overwriteMode=1\nexecution.stopOnFirstError=false\n");
    const std::string settings_bytes = read_file(test_case.settings_directory() / "VidChopperCLI.ini");
    write_file(test_case.clips_directory() / "01 - One.mp4", "precious existing clip");
    auto tools = FakeTools {};

    const RunSnapshot result = run(test_case, safe_args(test_case, {"--json"}), tools);
    test_support::expect_eq(
        result.exit_code, CliExitCode::ValidationError, "the stored overwrite preference does not apply");
    test_support::expect_eq(read_file(test_case.clips_directory() / "01 - One.mp4"),
        std::string {"precious existing clip"},
        "the existing clip is untouched");
    test_support::expect_eq(
        read_file(test_case.settings_directory() / "VidChopperCLI.ini"), settings_bytes, "settings untouched");
    const Json document = parse_json(result.output);
    test_support::expect_eq(document["data"]["policy"]["inherited_overwrite_preference"].get<std::string>(),
        std::string {"overwrite"},
        "the inherited preference is shown");
    test_support::expect_true(
        document["data"]["policy"]["inherited_preference_neutralized"].get<bool>(), "and neutralized");
    test_support::expect_true(!document["warnings"].empty(), "a warning says it was ignored");
    test_support::expect_true(tools.ffmpeg_requests.empty(), "no ffmpeg ran");
}

auto test_manifest_names_are_unique_per_run(const Path& base) -> void {
    const Case test_case = make_case(base, "manifests");
    const Path shared = test_case.root / "shared";
    auto tools = FakeTools {};
    const Path second_config = test_case.root / "second.json";
    write_config(second_config, {"Three", "Four"});

    test_support::expect_eq(
        run(test_case, safe_args(test_case, {"--output-directory", path_to_utf8(shared)}), tools).exit_code,
        CliExitCode::Success,
        "the first run into the shared folder");
    const std::vector<std::string> first_manifests = manifest_names(shared);
    test_support::expect_eq(first_manifests.size(), size_t {1}, "one manifest after the first run");
    const std::string first_bytes = read_file(shared / first_manifests.front());

    auto second_args =
        std::vector<std::string> {path_to_utf8(test_case.source), path_to_utf8(second_config), "--non-destructive"};
    second_args.insert(second_args.end(), {"--output-directory", path_to_utf8(shared)});
    test_support::expect_eq(run(test_case, second_args, tools).exit_code, CliExitCode::Success, "the second run");
    const std::vector<std::string> manifests = manifest_names(shared);
    test_support::expect_eq(manifests.size(), size_t {2}, "both manifests are kept");
    test_support::expect_true(manifests[0] != manifests[1], "the manifest names differ");
    test_support::expect_eq(
        read_file(shared / first_manifests.front()), first_bytes, "the first manifest is unchanged");
    test_support::expect_eq(
        test_process_support::list_names(shared).size(), size_t {6}, "four clips and two manifests, nothing else");
}

auto test_exit_codes(const Path& base) -> void {
    // 3: ffprobe cannot start.
    {
        const Case test_case = make_case(base, "exit3");
        auto tools = FakeTools {};
        tools.probe_fails = true;
        const RunSnapshot result = run(test_case, safe_args(test_case, {"--json"}), tools);
        test_support::expect_eq(result.exit_code, CliExitCode::ToolingError, "a missing ffprobe exits 3");
        test_support::expect_eq(first_error_code(parse_json(result.output)), std::string {"PROBE_FAILED"}, "code");
        test_support::expect_true(!std::filesystem::exists(test_case.clips_directory()), "nothing was created");
    }
    // 2: ffmpeg fails.
    {
        const Case test_case = make_case(base, "exit2-ffmpeg");
        auto tools = FakeTools {};
        tools.ffmpeg_hook = [](const size_t, const Path&) -> std::optional<ProcessResult> {
            return ProcessResult {
                .state = ProcessExitState::NonzeroExit, .exit_code = 9, .standard_error = "encoder rejected input"};
        };
        const RunSnapshot result = run(test_case, safe_args(test_case, {"--json"}), tools);
        test_support::expect_eq(result.exit_code, CliExitCode::ExportFailure, "a failing ffmpeg exits 2");
        const Json document = parse_json(result.output);
        test_support::expect_eq(first_error_code(document), std::string {"EXPORT_FAILED"}, "code");
        test_support::expect_true(document["data"]["media_paths"].empty(), "no clip was published");
        test_support::expect_eq(relative_paths(document["data"]["manifest_paths"], test_case.root),
            std::vector<std::string> {"input_chapters/" + manifest_names(test_case.clips_directory()).front()},
            "the manifest of the failed run is kept");
        test_support::expect_eq(
            document["data"]["jobs"][0]["clips"][0]["state"].get<std::string>(), std::string {"failed"}, "state");
        for (const std::string& name : test_process_support::list_names(test_case.clips_directory())) {
            test_support::expect_true(!name.ends_with(".mp4"), "no clip is left behind: " + name);
        }
    }
    // 2: a rendered clip fails verification.
    {
        const Case test_case = make_case(base, "exit2-verify");
        auto tools = FakeTools {};
        tools.staged_duration = "4";
        const RunSnapshot result = run(test_case, safe_args(test_case, {"--json"}), tools);
        test_support::expect_eq(result.exit_code, CliExitCode::ExportFailure, "a verification failure exits 2");
        test_support::expect_eq(
            first_error_code(parse_json(result.output)), std::string {"VERIFICATION_FAILED"}, "code");
        for (const std::string& name : test_process_support::list_names(test_case.clips_directory())) {
            test_support::expect_true(!name.ends_with(".mp4"), "an unverified clip is not published: " + name);
        }
        // The settings file saying verification is off cannot disable it.
        write_file(test_case.settings_directory() / "VidChopperCLI.ini", "execution.verifyOutputDurations=false\n");
        const RunSnapshot still_verified = run(test_case, safe_args(test_case, {"--json"}), tools);
        test_support::expect_eq(still_verified.exit_code, CliExitCode::ExportFailure, "verification stays on");
    }
    // 2: a path appears while the run works; it is left alone and the finished
    // clip is kept.
    {
        const Case test_case = make_case(base, "exit2-late");
        auto tools = FakeTools {};
        tools.ffmpeg_hook = [&test_case](const size_t call, const Path&) -> std::optional<ProcessResult> {
            if (call == 2) {
                write_file(test_case.clips_directory() / "02 - Two.mp4", "external bytes");
            }
            return std::nullopt;
        };
        const RunSnapshot result = run(test_case, safe_args(test_case, {"--json"}), tools);
        test_support::expect_eq(result.exit_code, CliExitCode::ExportFailure, "a late collision exits 2");
        const Json document = parse_json(result.output);
        test_support::expect_eq(first_error_code(document), std::string {"OUTPUT_COLLISION"}, "code");
        test_support::expect_eq(
            document["error"]["details"]["late_collisions"].size(), size_t {1}, "one late collision");
        test_support::expect_eq(
            read_file(test_case.clips_directory() / "02 - Two.mp4"), std::string {"external bytes"}, "left untouched");
        test_support::expect_eq(
            read_file(test_case.clips_directory() / "01 - One.mp4"), std::string {"rendered 1"}, "clip 1 kept");
        test_support::expect_eq(
            document["data"]["jobs"][0]["clips"][1]["state"].get<std::string>(), std::string {"collision"}, "state");
        test_support::expect_eq(relative_paths(document["error"]["details"]["media_paths"], test_case.root),
            std::vector<std::string> {"input_chapters/01 - One.mp4"},
            "the preserved media is listed");
    }
    // 1: validation (no chapter source), and the embedded hint keeps safe mode.
    {
        const Case test_case = make_case(base, "exit1-source");
        auto tools = FakeTools {};
        const RunSnapshot result = run(test_case, {path_to_utf8(test_case.source), "--non-destructive"}, tools);
        test_support::expect_eq(result.exit_code, CliExitCode::ValidationError, "no chapter source exits 1");
        test_support::expect_true(contains(result.error_output, "INVALID_CHAPTER_SOURCE"), "code");
        test_support::expect_true(!std::filesystem::exists(test_case.clips_directory()), "nothing was created");
        expect_no_settings(test_case, "missing chapter source");
    }
}

// Runs the same request through the shared facade, as the MCP server does, and
// returns the resolved jobs.
[[nodiscard]] auto facade_jobs(
    const Case& test_case, FakeTools& tools, const std::optional<Path>& destination) -> std::vector<ResolvedExportJob> {
    tools.source_path = test_case.source;
    const auto environment = RequestEnvironment {.process_executor = tools.executor()};
    const auto options = ResolveOptions {.bounds = unbounded_diagnostics(), .create_only = true};
    auto overrides = SettingsOverrides {};
    overrides.verify_output_durations = true;
    const BatchExpansion expansion = expand_batch_request(
        BatchRequest {
            .source_path = test_case.source,
            .chapter_source_path = test_case.config,
            .output_directory = destination,
            .settings = overrides,
        },
        environment,
        options);
    test_support::expect_true(expansion.ok(), "the facade request expands");
    auto base_settings = ExportSettings {};
    base_settings.overwrite_mode = OverwriteMode::Skip;
    base_settings.stop_on_first_error = false;
    RequestResolution resolution = resolve_export_request(expansion.request, base_settings, environment, options);
    test_support::expect_true(resolution.ok(), "the facade request resolves");
    return std::move(resolution.jobs);
}

auto test_parity_with_the_shared_facade(const Path& base) -> void {
    const Case cli_case = make_case(base, "parity-cli");
    const Case facade_case = make_case(base, "parity-facade");
    // Same relative layout, different roots: the two runs must agree on
    // everything but the root.
    write_file(cli_case.source, "source video bytes parity");
    write_file(facade_case.source, "source video bytes parity");

    // Dry run: same planned artifacts and no collisions.
    {
        auto cli_tools = FakeTools {};
        const RunSnapshot dry =
            run(cli_case, safe_args(cli_case, {"--dry-run", "--json", "--execution-id", "same-id"}), cli_tools);
        auto facade_tools = FakeTools {};
        const std::vector<ResolvedExportJob> jobs = facade_jobs(facade_case, facade_tools, std::nullopt);
        const std::vector<PlannedArtifact> planned =
            plan_create_only_artifacts(jobs, "same-id", std::nullopt, std::nullopt);
        const AdmissionResult preflight =
            preflight_create_only_export(jobs, CreateOnlyOptions {.execution_id = "same-id"});
        test_support::expect_true(preflight.ok(), "the facade preflight is clean");
        const Json document = parse_json(dry.output);
        auto cli_paths = std::vector<std::string> {};
        for (const Json& artifact : document["data"]["artifacts"]) {
            cli_paths.push_back(relative_to(artifact["path"].get<std::string>(), cli_case.root));
        }
        auto facade_paths = std::vector<std::string> {};
        for (const PlannedArtifact& artifact : planned) {
            facade_paths.push_back(generic_utf8(std::filesystem::relative(artifact.path, facade_case.root)));
        }
        test_support::expect_eq(cli_paths, facade_paths, "the CLI plan lists the facade's artifacts, in order");
        const Json& cli_clips = document["data"]["jobs"][0]["clips"];
        for (size_t index = 0; index < jobs[0].segments.size(); ++index) {
            const PlannedExportSegment& segment = jobs[0].segments[index];
            test_support::expect_eq(cli_clips[index]["start_ms"].get<u64>(), segment.chapter.start_ms, "same start");
            test_support::expect_eq(cli_clips[index]["end_ms"].get<u64>(), segment.chapter.end_ms, "same end");
            // The planned command differs only in the root of its paths.
            auto cli_command = cli_clips[index]["command"].get<std::vector<std::string>>();
            auto facade_command = segment.command;
            const auto strip_root = [](std::vector<std::string>& command, const Path& root) {
                for (std::string& token : command) {
                    const std::string root_text = path_to_utf8(root);
                    if (const size_t at = token.find(root_text); at != std::string::npos) {
                        token.replace(at, root_text.size(), "<root>");
                    }
                }
            };
            strip_root(cli_command, cli_case.root);
            strip_root(facade_command, facade_case.root);
            test_support::expect_eq(cli_command, facade_command, "the same ffmpeg command");
        }
    }

    // A real run: same outcomes, same files, same bytes.
    auto cli_tools = FakeTools {};
    const RunSnapshot cli_result =
        run(cli_case, safe_args(cli_case, {"--json", "--execution-id", "same-id"}), cli_tools);
    auto facade_tools = FakeTools {};
    const std::vector<ResolvedExportJob> jobs = facade_jobs(facade_case, facade_tools, std::nullopt);
    const CreateOnlyExportResult facade_result = run_create_only_export(
        ExportEngine {facade_tools.executor()}, jobs, CreateOnlyOptions {.execution_id = "same-id"});
    test_support::expect_true(facade_result.ok(), "the facade run succeeds");
    test_support::expect_eq(cli_result.exit_code, CliExitCode::Success, "the CLI run succeeds");
    const Json document = parse_json(cli_result.output);
    auto facade_media = std::vector<std::string> {};
    for (const Path& path : facade_result.published_media_paths) {
        facade_media.push_back(generic_utf8(std::filesystem::relative(path, facade_case.root)));
    }
    test_support::expect_eq(
        relative_paths(document["data"]["media_paths"], cli_case.root), facade_media, "same published media");
    auto facade_manifests = std::vector<std::string> {};
    for (const Path& path : facade_result.manifests.written_paths) {
        facade_manifests.push_back(generic_utf8(std::filesystem::relative(path, facade_case.root)));
    }
    test_support::expect_eq(
        relative_paths(document["data"]["manifest_paths"], cli_case.root), facade_manifests, "same manifests");
    test_support::expect_eq(
        cli_tools.ffmpeg_requests.size(), facade_tools.ffmpeg_requests.size(), "same number of ffmpeg runs");
    for (size_t index = 0; index < cli_tools.ffmpeg_requests.size(); ++index) {
        test_support::expect_eq(cli_tools.ffmpeg_requests[index].arguments.size(),
            facade_tools.ffmpeg_requests[index].arguments.size(),
            "same ffmpeg argument count");
    }
    // Clips are byte-identical; the manifests agree once the root is removed.
    const auto cli_files = snapshot_tree(cli_case.root);
    const auto facade_files = snapshot_tree(facade_case.root);
    test_support::expect_eq(cli_files.size(), facade_files.size(), "same number of files");
    for (const auto& [name, bytes] : facade_files) {
        test_support::expect_true(cli_files.contains(name), "the CLI produced " + name);
        if (name.ends_with(".mp4") || name.starts_with("input.mp4")) {
            test_support::expect_eq(cli_files.at(name), bytes, "same bytes: " + name);
        }
    }
    const std::string manifest_name = "input_chapters/vidchopper-manifest-same-id-1.json";
    // Replace the run root in every string, with separators normalized, so the two manifests compare equal.
    const std::function<void(Json&, const std::string&)> scrub = [&scrub](Json& value, const std::string& root_text) {
        if (value.is_string()) {
            auto text = value.get<std::string>();
            std::ranges::replace(text, '\\', '/');
            for (size_t at = text.find(root_text); at != std::string::npos; at = text.find(root_text, at)) {
                text.replace(at, root_text.size(), "<root>");
            }
            value = text;
        } else if (value.is_array() || value.is_object()) {
            for (Json& child : value) {
                scrub(child, root_text);
            }
        }
    };
    Json cli_manifest = Json::parse(cli_files.at(manifest_name), nullptr, false);
    Json facade_manifest = Json::parse(facade_files.at(manifest_name), nullptr, false);
    test_support::expect_true(!cli_manifest.is_discarded() && !facade_manifest.is_discarded(), "manifests parse");
    scrub(cli_manifest, generic_utf8(cli_case.root));
    scrub(facade_manifest, generic_utf8(facade_case.root));
    cli_manifest.erase("timestampEpochMs");
    facade_manifest.erase("timestampEpochMs");
    test_support::expect_true(!cli_manifest.is_discarded() && cli_manifest == facade_manifest, "same manifest content");

    // A collision: the CLI reports the facade's collisions.
    auto repeat_tools = FakeTools {};
    const RunSnapshot repeated =
        run(cli_case, safe_args(cli_case, {"--json", "--execution-id", "other-id"}), repeat_tools);
    const AdmissionResult admission = admit_create_only_export(jobs, CreateOnlyOptions {.execution_id = "other-id"});
    test_support::expect_true(!admission.ok(), "the facade rejects the repeat");
    test_support::expect_eq(repeated.exit_code, CliExitCode::ValidationError, "the CLI rejects the repeat");
    const Json repeated_document = parse_json(repeated.output);
    const Json& cli_collisions = repeated_document["error"]["details"]["collisions"];
    test_support::expect_eq(cli_collisions.size(), admission.collisions.size(), "same collision count");
    for (size_t index = 0; index < admission.collisions.size(); ++index) {
        test_support::expect_eq(relative_to(cli_collisions[index]["path"].get<std::string>(), cli_case.root),
            generic_utf8(std::filesystem::relative(admission.collisions[index].artifact.path, facade_case.root)),
            "same collision path");
        test_support::expect_eq(cli_collisions[index]["reason"].get<std::string>(),
            std::string {collision_reason_name(admission.collisions[index].reason)},
            "same collision reason");
    }
}

auto test_ordinary_mode_is_unchanged_next_to_safe_mode(const Path& base) -> void {
    const Case test_case = make_case(base, "ordinary");
    auto tools = FakeTools {};
    // The legacy plan and the safe plan cut the same pieces: only the overwrite
    // and local-file flags differ.
    tools.source_path = test_case.source;
    const auto environment = RequestEnvironment {.process_executor = tools.executor()};
    const auto request = ExportRequest {.jobs = {JobRequest {.source_path = test_case.source,
                                            .chapter_source = FileChapterSource {.path = test_case.config}}}};
    auto legacy_settings = ExportSettings {};
    legacy_settings.overwrite_mode = OverwriteMode::Overwrite;
    const RequestResolution legacy = resolve_export_request(request, legacy_settings, environment, ResolveOptions {});
    const RequestResolution safe =
        resolve_export_request(request, legacy_settings, environment, ResolveOptions {.create_only = true});
    test_support::expect_true(legacy.ok() && safe.ok(), "both plans resolve");
    test_support::expect_true(
        !legacy.jobs[0].create_only && safe.jobs[0].create_only, "only the safe plan is create-only");
    test_support::expect_eq(legacy.jobs[0].segments.size(), safe.jobs[0].segments.size(), "same chapter count");
    for (size_t index = 0; index < legacy.jobs[0].segments.size(); ++index) {
        const PlannedExportSegment& old_segment = legacy.jobs[0].segments[index];
        const PlannedExportSegment& new_segment = safe.jobs[0].segments[index];
        test_support::expect_eq(old_segment.output_path, new_segment.output_path, "same output path");
        test_support::expect_eq(old_segment.chapter.start_ms, new_segment.chapter.start_ms, "same start");
        test_support::expect_eq(old_segment.chapter.end_ms, new_segment.chapter.end_ms, "same end");
        auto old_command = old_segment.command;
        auto new_command = new_segment.command;
        test_support::expect_eq(old_command[1], std::string {"-y"}, "the legacy plan overwrites");
        test_support::expect_eq(new_command[1], std::string {"-n"}, "the safe plan does not");
        const auto whitelist = std::ranges::find(new_command, "-protocol_whitelist");
        test_support::expect_true(whitelist != new_command.end(), "the safe plan reads local files only");
        new_command.erase(whitelist, whitelist + 2);
        old_command.erase(old_command.begin() + 1);
        new_command.erase(new_command.begin() + 1);
        test_support::expect_eq(old_command, new_command, "the commands agree apart from the policy flags");
    }

    // Ordinary mode keeps its behavior: it creates the settings file and
    // overwrites existing clips.
    const RunSnapshot first = run(test_case, {path_to_utf8(test_case.source), path_to_utf8(test_case.config)}, tools);
    test_support::expect_eq(first.exit_code, CliExitCode::Success, "an ordinary run works");
    test_support::expect_true(
        std::filesystem::exists(test_case.settings_directory() / "VidChopperCLI.ini"), "it creates its settings file");
    const RunSnapshot second = run(test_case, {path_to_utf8(test_case.source), path_to_utf8(test_case.config)}, tools);
    test_support::expect_eq(second.exit_code, CliExitCode::Success, "an ordinary rerun works");
    test_support::expect_true(contains(second.output, "overwritten=2"), "and it overwrites, as it always did");
}

} // namespace

auto main() -> int {
    const Path base = std::filesystem::temp_directory_path() / path_from_utf8("vidchopper safe cli - 测试");
    std::filesystem::remove_all(base);
    test_dry_run_is_read_only(base);
    test_direct_export_needs_no_prompt(base);
    test_collisions_are_reported_not_resolved(base);
    test_unsafe_flags_are_rejected(base);
    test_inherited_overwrite_preference_is_neutralized(base);
    test_manifest_names_are_unique_per_run(base);
    test_exit_codes(base);
    test_parity_with_the_shared_facade(base);
    test_ordinary_mode_is_unchanged_next_to_safe_mode(base);
    std::filesystem::remove_all(base);
    return 0;
}
