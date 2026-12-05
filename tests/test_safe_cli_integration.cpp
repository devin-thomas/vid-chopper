#include "cli/cli_app.hpp"
#include "core/path_utils.hpp"
#include "services/process_runner.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#include <chrono>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace vidchopper;
using Json = nlohmann::json;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

class TemporaryRoot final {
public:
    explicit TemporaryRoot(Path path)
        : path_ {std::move(path)} {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    TemporaryRoot(const TemporaryRoot&) = delete;
    auto operator=(const TemporaryRoot&) -> TemporaryRoot& = delete;
    ~TemporaryRoot() {
        auto error = std::error_code {};
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] auto path() const -> const Path& {
        return path_;
    }

private:
    Path path_;
};

[[nodiscard]] auto run_tool(const std::string& executable, const std::vector<std::string>& arguments) -> ProcessResult {
    return run_process(ProcessRequest {
        .executable = path_from_utf8(executable),
        .arguments = arguments,
        .timeout = std::chrono::minutes {2},
        .stdout_limit_bytes = 128 * 1024,
        .stderr_limit_bytes = 16 * 1024,
    });
}

[[nodiscard]] auto probe_duration_ms(const Path& file_path) -> u64 {
    const ProcessResult process = run_tool("ffprobe",
        {"-v",
            "error",
            "-show_entries",
            "format=duration",
            "-of",
            "default=nokey=1:noprint_wrappers=1",
            path_to_utf8(file_path)});
    test_support::expect_eq(process.state, ProcessExitState::Success, "ffprobe duration command should succeed");
    return static_cast<u64>(std::stod(process.standard_output) * 1000.0);
}

struct RunSnapshot {
    CliExitCode exit_code {CliExitCode::Error};
    std::string output;
    std::string error_output;
};

[[nodiscard]] auto run_safe(const Path& root, std::vector<std::string> arguments) -> RunSnapshot {
    arguments.emplace_back("--non-destructive");
    arguments.emplace_back("--json");
    arguments.emplace_back("--portable");
    auto output = std::ostringstream {};
    auto error_output = std::ostringstream {};
    const auto request = CliRunRequest {
        .arguments = std::move(arguments),
        .executable_path = root / "bin" / "VidChopperCLI.exe",
        .output = output,
        .error_output = error_output,
    };
    const CliExitCode exit_code = run_cli(request);
    return RunSnapshot {.exit_code = exit_code, .output = output.str(), .error_output = error_output.str()};
}

[[nodiscard]] auto snapshot_tree(const Path& root) -> std::map<std::string, std::string> {
    auto files = std::map<std::string, std::string> {};
    for (const auto& entry : std::filesystem::recursive_directory_iterator {root}) {
        if (entry.is_regular_file()) {
            files[path_to_utf8(std::filesystem::relative(entry.path(), root))] = read_file(entry.path());
        }
    }
    return files;
}

} // namespace

auto main() -> int {
    const TemporaryRoot temporary_root {
        std::filesystem::temp_directory_path() / path_from_utf8("vidchopper safe cli integration")};
    const Path root = temporary_root.path();

    const Path source_path = root / path_from_utf8("source clips/源 sample 🎬.mp4");
    std::filesystem::create_directories(source_path.parent_path());
    const ProcessResult generated = run_tool("ffmpeg",
        {"-y",
            "-f",
            "lavfi",
            "-i",
            "testsrc=size=320x180:rate=24",
            "-f",
            "lavfi",
            "-i",
            "sine=frequency=440:sample_rate=48000",
            "-t",
            "6",
            "-c:v",
            "libx264",
            "-pix_fmt",
            "yuv420p",
            "-c:a",
            "aac",
            path_to_utf8(source_path)});
    test_support::expect_eq(
        generated.state, ProcessExitState::Success, "real ffmpeg fixture generation should succeed");
    const Path chapters_path = root / path_from_utf8("source clips/章节 chapters.json");
    write_file(chapters_path,
        R"({"version":1,"output":{"folder":"clips","namingPattern":"%index% - %name%"},"encoder":{"crf":28,"preset":"ultrafast"},)"
        R"("chapters":[{"name":"序章 Intro","start":0,"end":2000},{"name":"Middle","start":2000,"end":4000},{"name":"Outro","start":4000,"end":6000}]})");
    const std::string source_bytes = read_file(source_path);
    const std::string chapters_bytes = read_file(chapters_path);

    // A dry run creates nothing.
    const auto before_dry_run = snapshot_tree(root);
    const RunSnapshot dry = run_safe(
        root, {path_to_utf8(source_path), path_to_utf8(chapters_path), "--dry-run", "--execution-id", "real-1"});
    test_support::expect_eq(dry.exit_code, CliExitCode::Success, "a real dry run should succeed");
    test_support::expect_eq(snapshot_tree(root), before_dry_run, "a dry run changes no file");
    test_support::expect_true(!std::filesystem::exists(root / "bin"), "a dry run creates no settings folder");

    // The real run: three clips, one manifest, no settings, durations verified independently.
    const RunSnapshot first =
        run_safe(root, {path_to_utf8(source_path), path_to_utf8(chapters_path), "--execution-id", "real-1"});
    test_support::expect_eq(first.exit_code, CliExitCode::Success, "a real safe export should succeed");
    test_support::expect_true(first.error_output.empty(), "nothing is printed on stderr");
    const Json document = Json::parse(first.output);
    test_support::expect_true(document["ok"].get<bool>(), "ok");
    test_support::expect_eq(document["data"]["media_paths"].size(), size_t {3}, "three clips");
    test_support::expect_eq(document["data"]["manifest_paths"].size(), size_t {1}, "one manifest");
    for (const Json& path : document["data"]["media_paths"]) {
        const u64 duration_ms = probe_duration_ms(path_from_utf8(path.get<std::string>()));
        test_support::expect_true(duration_ms >= 1500 && duration_ms <= 2500, "each clip lasts about two seconds");
    }
    const Path clips = source_path.parent_path() / "clips";
    test_support::expect_true(
        std::filesystem::exists(clips / "vidchopper-manifest-real-1-1.json"), "unique manifest name");
    test_support::expect_true(!std::filesystem::exists(root / "bin"), "no settings file or folder was created");
    test_support::expect_eq(read_file(source_path), source_bytes, "the source is untouched");
    test_support::expect_eq(read_file(chapters_path), chapters_bytes, "the ChapterFile is untouched");
    for (const auto& entry : std::filesystem::directory_iterator(clips)) {
        test_support::expect_true(
            path_to_utf8(entry.path().filename()).front() != '.', "no staging or lock file remains");
    }

    // The same request again: a collision on every clip, nothing changes, exit 1.
    const auto before_repeat = snapshot_tree(root);
    const RunSnapshot repeat = run_safe(root, {path_to_utf8(source_path), path_to_utf8(chapters_path)});
    test_support::expect_eq(repeat.exit_code, CliExitCode::ValidationError, "a repeat is a collision");
    const Json collision = Json::parse(repeat.output);
    test_support::expect_eq(collision["error"]["code"].get<std::string>(), std::string {"OUTPUT_COLLISION"}, "code");
    test_support::expect_eq(collision["error"]["details"]["collisions"].size(), size_t {3}, "one per clip");
    test_support::expect_eq(snapshot_tree(root), before_repeat, "a collision changes nothing");

    // An alternate destination succeeds and leaves the first run alone.
    const Path alternate = root / path_from_utf8("alternate 🎬");
    const RunSnapshot retry = run_safe(
        root, {path_to_utf8(source_path), path_to_utf8(chapters_path), "--output-directory", path_to_utf8(alternate)});
    test_support::expect_eq(retry.exit_code, CliExitCode::Success, "an alternate destination succeeds");
    test_support::expect_true(
        std::filesystem::exists(alternate / "02 - Middle.mp4"), "the clip is in the alternate folder");
    for (const auto& [name, bytes] : before_repeat) {
        test_support::expect_eq(read_file(root / path_from_utf8(name)), bytes, "earlier file unchanged: " + name);
    }
    return 0;
}
