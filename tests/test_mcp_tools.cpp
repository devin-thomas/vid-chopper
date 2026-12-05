#include "mcp_test_support.hpp"
#include "test_links.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

using namespace vidchopper;
using namespace vidchopper::mcp;
using mcp_test::call_tool;
using mcp_test::error_code_of;
using mcp_test::expect_conforms;
using mcp_test::FakeFfprobe;
using mcp_test::FakeMedia;
using mcp_test::structured;
using mcp_test::TempDir;
using mcp_test::ToolHarness;
using mcp_test::write_file;

namespace {

constexpr auto chapter_json_text =
    std::string_view {R"({"version":1,"output":{"folder":"clips"},"encoder":{"crf":20},"chapters":[)"
                      R"({"name":"Intro","start":"00:00:00.000","end":"00:00:02.000"},)"
                      R"({"name":"Main","start":"00:00:02.000","end":"00:00:05.000","outputName":"main part"}]})"};

struct Fixture {
    TempDir root {"tools"};
    FakeFfprobe ffprobe;
    std::unique_ptr<ToolHarness> harness;
    Path videos;

    Fixture() {
        videos = root.path() / "my videos";
        write_file(videos / "event.mp4", "fake video bytes");
        write_file(videos / "plain.mp4", "fake plain bytes");
        write_file(videos / "chaptered.mp4", "fake chaptered bytes");
        write_file(videos / "short.mp4", "fake short bytes");
        // A narrow literal would be read in the Windows code page, so the UTF-8 name goes through path_from_utf8.
        write_file(videos / path_from_utf8("\xE6\xBA\x90 sample \xF0\x9F\x8E\xAC.mp4"), "fake unicode bytes");
        ffprobe.add("event.mp4", FakeMedia {});
        ffprobe.add("plain.mp4", FakeMedia {});
        ffprobe.add(
            "chaptered.mp4", FakeMedia {.chapters = {{"One", 0.0, 2.0}, {"Two", 2.0, 4.0}, {"Three", 4.0, 6.0}}});
        ffprobe.add("short.mp4", FakeMedia {.duration = "0.5"});
        ffprobe.add("broken.mp4", FakeMedia {.fail = true});
        ffprobe.add("\xE6\xBA\x90 sample \xF0\x9F\x8E\xAC.mp4", FakeMedia {});
        write_file(videos / "broken.mp4", "not a video");
        harness = mcp_test::make_harness(ffprobe, root.path());
    }

    [[nodiscard]] auto video(const std::string_view name) const -> std::string {
        return path_to_utf8(videos / path_from_utf8(name));
    }
};

[[nodiscard]] auto inline_chapters(const std::vector<std::array<std::string, 3>>& chapters) -> Json {
    auto list = Json::array();
    for (const auto& [name, start, end] : chapters) {
        list.push_back(Json {{"name", name}, {"start", start}, {"end", end}});
    }
    return Json {{"kind", "inline"}, {"chapters", std::move(list)}};
}

auto test_get_capabilities() -> void {
    Fixture fixture;
    write_file(fixture.harness->settings_path, "[encoding]\nx264Crf=24\n[output]\noverwriteMode=1\n");
    const auto before = mcp_test::tree_snapshot(fixture.root.path());

    const Json result = call_tool(*fixture.harness, "get_capabilities", Json::object());
    expect_conforms(*fixture.harness, "get_capabilities", result);
    test_support::expect_true(!result["isError"].get<bool>(), "capabilities should succeed");
    const Json& data = structured(result)["data"];
    test_support::expect_eq(
        data["product"]["version"].get<std::string>(), std::string {"9.9.9"}, "the product version is reported");
    test_support::expect_eq(data["server"]["tools"].size(), size_t {7}, "all seven tools are listed");
    test_support::expect_eq(
        data["server"]["tools"][0].get<std::string>(), std::string {"get_capabilities"}, "capabilities comes first");
    test_support::expect_true(
        data["server"]["protocol_versions"][0] == "2026-07-28", "the current revision is listed first");
    test_support::expect_true(!data["features"]["export_execution"].get<bool>(),
        "without the run tools the server says it cannot run exports");
    test_support::expect_eq(data["settings"]["effective"]["crf"].get<int>(), 24, "stored settings are read");
    test_support::expect_true(data["settings"]["cli_settings_loaded"].get<bool>(), "the stored settings were loaded");
    test_support::expect_eq(
        data["policy"]["overwrite"].get<std::string>(), std::string {"never"}, "overwriting is never allowed");
    test_support::expect_eq(data["policy"]["inherited_overwrite_preference"].get<std::string>(),
        std::string {"overwrite"},
        "the stored preference is shown");
    test_support::expect_true(
        data["policy"]["inherited_preference_neutralized"].get<bool>(), "and reported as neutralized");
    test_support::expect_true(
        !data["media_tools"]["ready"].get<bool>(), "missing media tools are reported as not ready");
    test_support::expect_eq(data["media_tools"]["ffprobe"]["status"].get<std::string>(),
        std::string {"unavailable"},
        "ffprobe is unavailable");
    test_support::expect_true(!data["media_tools"]["ffprobe"]["reason"].get<std::string>().empty(), "with a reason");
    test_support::expect_true(!structured(result)["warnings"].empty(), "and a warning");
    test_support::expect_eq(data["limits"]["maximum_chapters_per_job"].get<int>(), 255, "limits are reported");
    test_support::expect_true(!data["limits"].contains("maximum_jobs_per_plan"), "there is no job limit to report");

    const Json checked = call_tool(*fixture.harness, "get_capabilities", Json {{"check_encoders", true}});
    expect_conforms(*fixture.harness, "get_capabilities", checked);

    test_support::expect_true(
        before == mcp_test::tree_snapshot(fixture.root.path()), "capabilities creates and changes nothing");
}

auto test_default_settings_are_not_written() -> void {
    Fixture fixture;
    const auto before = mcp_test::tree_snapshot(fixture.root.path());
    const Json result = call_tool(*fixture.harness, "get_capabilities", Json::object());
    expect_conforms(*fixture.harness, "get_capabilities", result);
    test_support::expect_true(
        !structured(result)["data"]["settings"]["cli_settings_loaded"].get<bool>(), "no settings file means defaults");
    test_support::expect_true(
        !std::filesystem::exists(fixture.harness->settings_path.parent_path()), "no settings folder is created");
    test_support::expect_true(before == mcp_test::tree_snapshot(fixture.root.path()), "nothing was created");
}

auto test_probe_video() -> void {
    Fixture fixture;
    const auto before = mcp_test::tree_snapshot(fixture.root.path());

    const Json plain = call_tool(*fixture.harness, "probe_video", Json {{"source", fixture.video("event.mp4")}});
    expect_conforms(*fixture.harness, "probe_video", plain);
    const Json& data = structured(plain)["data"];
    test_support::expect_eq(data["duration_ms"].get<int>(), 6000, "duration is reported");
    test_support::expect_eq(data["duration"].get<std::string>(), std::string {"00:00:06.000"}, "with a readable form");
    test_support::expect_eq(data["frame_rate"]["numerator"].get<int>(), 24, "the rational frame rate is reported");
    test_support::expect_eq(data["frame_rate"]["denominator"].get<int>(), 1, "exactly");
    test_support::expect_eq(data["streams"].size(), size_t {2}, "streams are listed");
    test_support::expect_eq(data["streams"][0]["width"].get<int>(), 1920, "video dimensions are reported");
    test_support::expect_eq(data["streams"][0]["height"].get<int>(), 1080, "for the video stream");
    test_support::expect_true(!data["streams"][1].contains("width"), "and not for audio");
    test_support::expect_eq(data["embedded_chapter_count"].get<int>(), 0, "no embedded chapters");
    test_support::expect_eq(data["source"]["size_bytes"].get<int>(), 16, "the file size is reported");

    const Json chaptered =
        call_tool(*fixture.harness, "probe_video", Json {{"source", fixture.video("chaptered.mp4")}});
    expect_conforms(*fixture.harness, "probe_video", chaptered);
    const Json& chapters = structured(chaptered)["data"]["embedded_chapters"];
    test_support::expect_eq(chapters.size(), size_t {3}, "embedded chapters are listed");
    test_support::expect_eq(chapters[1]["name"].get<std::string>(), std::string {"Two"}, "with their titles");
    test_support::expect_eq(chapters[1]["start"].get<std::string>(), std::string {"00:00:02.000"}, "and start times");
    test_support::expect_eq(chapters[2]["end_ms"].get<int>(), 6000, "and end times in milliseconds");

    const Json unicode = call_tool(
        *fixture.harness, "probe_video", Json {{"source", fixture.video("\xE6\xBA\x90 sample \xF0\x9F\x8E\xAC.mp4")}});
    expect_conforms(*fixture.harness, "probe_video", unicode);
    test_support::expect_true(!unicode["isError"].get<bool>(), "a Unicode path with spaces works");

    const Json relative = call_tool(*fixture.harness, "probe_video", Json {{"source", "event.mp4"}});
    expect_conforms(*fixture.harness, "probe_video", relative);
    test_support::expect_eq(error_code_of(relative), std::string {"INVALID_ARGUMENT"}, "a relative path is refused");
    for (const char* const url :
        {"https://example.com/a.mp4", "file:///etc/passwd", "rtsp://host/stream", "concat:a.mp4|b.mp4", "pipe:0"}) {
        const Json refused = call_tool(*fixture.harness, "probe_video", Json {{"source", url}});
        expect_conforms(*fixture.harness, "probe_video", refused);
        test_support::expect_eq(error_code_of(refused),
            std::string {"INVALID_ARGUMENT"},
            std::string {"a URL or protocol is refused: "} + url);
    }
    const Json missing = call_tool(*fixture.harness, "probe_video", Json {{"source", fixture.video("nothing.mp4")}});
    test_support::expect_eq(error_code_of(missing), std::string {"SOURCE_NOT_FOUND"}, "a missing file is reported");
    const Json directory = call_tool(*fixture.harness, "probe_video", Json {{"source", path_to_utf8(fixture.videos)}});
    test_support::expect_eq(error_code_of(directory), std::string {"SOURCE_NOT_FOUND"}, "a directory is not a video");
    const Json broken = call_tool(*fixture.harness, "probe_video", Json {{"source", fixture.video("broken.mp4")}});
    expect_conforms(*fixture.harness, "probe_video", broken);
    test_support::expect_eq(
        error_code_of(broken), std::string {"PROBE_FAILED"}, "an unreadable video is a probe failure");

    const Json extra =
        call_tool(*fixture.harness, "probe_video", Json {{"source", fixture.video("event.mp4")}, {"extra", 1}});
    test_support::expect_eq(error_code_of(extra), std::string {"INVALID_ARGUMENT"}, "unknown fields are rejected");
    test_support::expect_eq(structured(extra)["error"]["details"]["violations"][0]["path"].get<std::string>(),
        std::string {"/extra"},
        "and named");
    const Json none = call_tool(*fixture.harness, "probe_video", Json::object());
    test_support::expect_eq(structured(none)["error"]["details"]["violations"][0]["path"].get<std::string>(),
        std::string {"/source"},
        "a missing required field is named");
    test_support::expect_true(
        before == mcp_test::tree_snapshot(fixture.root.path()), "probing creates and changes nothing");
}

auto set_home_directory(const Path& home) -> void {
#ifdef _WIN32
    _putenv_s("USERPROFILE", path_to_utf8(home).c_str());
#else
    setenv("HOME", path_to_utf8(home).c_str(), 1);
#endif
}

auto test_misnamed_argument_is_corrected() -> void {
    Fixture fixture;
    const auto before = mcp_test::tree_snapshot(fixture.root.path());
    const Json guessed = call_tool(*fixture.harness, "probe_video", Json {{"path", fixture.video("event.mp4")}});
    expect_conforms(*fixture.harness, "probe_video", guessed);
    test_support::expect_eq(
        error_code_of(guessed), std::string {"INVALID_ARGUMENT"}, "path is not a probe_video argument");
    const Json& violations = structured(guessed)["error"]["details"]["violations"];
    auto suggested = std::string {};
    for (const Json& violation : violations) {
        if (violation["path"] == "/path") {
            suggested = violation["suggestion"].get<std::string>();
            test_support::expect_true(
                violation["message"].get<std::string>().find("Did you mean `source`?") != std::string::npos,
                "the violation names the property the tool takes");
        }
    }
    test_support::expect_eq(suggested, std::string {"source"}, "and carries it as a suggestion");
    test_support::expect_true(
        structured(guessed)["error"]["message"].get<std::string>().find("Did you mean `source`?") != std::string::npos,
        "and the error message itself leads with it");

    const Json other = call_tool(
        *fixture.harness, "generate_chapters", Json {{"source", fixture.video("event.mp4")}, {"chapter_count", 3}});
    test_support::expect_true(structured(other)["error"]["details"]["violations"][0]["suggestion"] == "count",
        "another tool's near-miss is corrected by spelling");
    test_support::expect_true(before == mcp_test::tree_snapshot(fixture.root.path()), "a refused call changes nothing");
}

auto test_home_relative_path_hint() -> void {
    const auto home = std::optional<Path> {Path {"/home/someone"}};
    test_support::expect_eq(
        home_relative_suggestion("~", home).value_or("<none>"), path_to_utf8(*home), "~ alone is the home directory");
    test_support::expect_eq(home_relative_suggestion("~/Videos/a b.mp4", home).value_or("<none>"),
        path_to_utf8(*home / "Videos" / "a b.mp4"),
        "~/ continues under the home directory");
    test_support::expect_eq(home_relative_suggestion("~//Videos", home).value_or("<none>"),
        path_to_utf8(*home / "Videos"),
        "repeated separators do not replace the home directory");
    test_support::expect_true(
        !home_relative_suggestion("~other/Videos", home).has_value(), "another user's home cannot be worked out");
    test_support::expect_true(!home_relative_suggestion("/abs/~/x", home).has_value(), "only a leading ~ counts");
    test_support::expect_true(
        !home_relative_suggestion("~/x", std::nullopt).has_value(), "without a home there is none");

    Fixture fixture;
    const Path real_home = fixture.root.path() / "home";
    set_home_directory(real_home);
    const Json tilde = call_tool(*fixture.harness, "probe_video", Json {{"source", "~/Videos/event.mp4"}});
    expect_conforms(*fixture.harness, "probe_video", tilde);
    test_support::expect_eq(error_code_of(tilde), std::string {"INVALID_ARGUMENT"}, "a ~ path is refused");
    const Json& error = structured(tilde)["error"];
    test_support::expect_true(error["message"].get<std::string>().find("not shell-expanded") != std::string::npos,
        "the message says paths are not shell-expanded");
    const std::string expanded = path_to_utf8(real_home / "Videos" / "event.mp4");
    test_support::expect_eq(
        error["details"]["suggestion"].get<std::string>(), expanded, "the server's HOME is expanded");
    test_support::expect_true(
        error["hint"].get<std::string>().find(expanded) != std::string::npos, "the hint offers the expanded path");

    const Json plain = call_tool(*fixture.harness, "probe_video", Json {{"source", "event.mp4"}});
    test_support::expect_true(!structured(plain)["error"]["details"].contains("suggestion"),
        "an ordinary relative path gets no home suggestion");
}

auto test_generate_chapters() -> void {
    Fixture fixture;
    const Json result =
        call_tool(*fixture.harness, "generate_chapters", Json {{"source", fixture.video("event.mp4")}, {"count", 3}});
    expect_conforms(*fixture.harness, "generate_chapters", result);
    const Json& data = structured(result)["data"];
    test_support::expect_eq(data["chapter_count"].get<int>(), 3, "three chapters");
    test_support::expect_eq(
        data["chapters"][0]["name"].get<std::string>(), std::string {"Chapter 1"}, "named in order");
    test_support::expect_eq(
        data["chapters"][1]["start"].get<std::string>(), std::string {"00:00:02.000"}, "evenly spaced");
    test_support::expect_eq(
        data["chapters"][2]["end"].get<std::string>(), std::string {"00:00:06.000"}, "ending at the duration");
    test_support::expect_true(structured(result)["warnings"].empty(), "no warning when the count is honored");

    // The generated chapters are valid input for the other tools.
    const Json validated = call_tool(*fixture.harness,
        "validate_chapters",
        Json {{"source", fixture.video("event.mp4")},
            {"chapter_source", Json {{"kind", "inline"}, {"chapters", data["chapters"]}}}});
    expect_conforms(*fixture.harness, "validate_chapters", validated);
    test_support::expect_true(structured(validated)["data"]["valid"].get<bool>(), "generated chapters validate");

    const Json reduced =
        call_tool(*fixture.harness, "generate_chapters", Json {{"source", fixture.video("event.mp4")}, {"count", 40}});
    expect_conforms(*fixture.harness, "generate_chapters", reduced);
    test_support::expect_eq(structured(reduced)["data"]["chapter_count"].get<int>(),
        6,
        "a count that is too high is reduced to one chapter per second");
    test_support::expect_eq(structured(reduced)["warnings"].size(), size_t {1}, "with a warning");

    for (const int bad : {0, 256, -3}) {
        const Json refused = call_tool(
            *fixture.harness, "generate_chapters", Json {{"source", fixture.video("event.mp4")}, {"count", bad}});
        test_support::expect_eq(
            error_code_of(refused), std::string {"INVALID_ARGUMENT"}, "a count outside 1 to 255 is refused");
    }
    const Json tiny =
        call_tool(*fixture.harness, "generate_chapters", Json {{"source", fixture.video("short.mp4")}, {"count", 2}});
    expect_conforms(*fixture.harness, "generate_chapters", tiny);
    test_support::expect_eq(
        error_code_of(tiny), std::string {"INVALID_ARGUMENT"}, "a video under one second cannot be split");
}

auto test_validate_chapters() -> void {
    Fixture fixture;
    const auto source = fixture.video("event.mp4");
    const auto validate = [&](const Json& chapter_source) -> Json {
        const Json result = call_tool(
            *fixture.harness, "validate_chapters", Json {{"source", source}, {"chapter_source", chapter_source}});
        expect_conforms(*fixture.harness, "validate_chapters", result);
        return result;
    };

    const Json good =
        validate(inline_chapters({{"Intro", "00:00:00.000", "00:00:03.000"}, {"Rest", "00:00:03", "6000"}}));
    test_support::expect_true(structured(good)["data"]["valid"].get<bool>(), "good inline chapters are valid");
    test_support::expect_eq(
        structured(good)["data"]["chapters"][1]["end_ms"].get<int>(), 6000, "an integer millisecond end is read");
    test_support::expect_eq(
        structured(good)["data"]["chapters"][1]["start_ms"].get<int>(), 3000, "and a timecode start");

    const Json overlap =
        validate(inline_chapters({{"A", "00:00:00.000", "00:00:04.000"}, {"B", "00:00:03.000", "00:00:06.000"}}));
    test_support::expect_true(!structured(overlap)["data"]["valid"].get<bool>(), "overlapping chapters are invalid");
    test_support::expect_true(!overlap["isError"].get<bool>(), "but validating them is not a tool error");
    test_support::expect_eq(
        structured(overlap)["data"]["errors"][0]["chapter_index"].get<int>(), 1, "the error names the chapter");

    const Json past_end = validate(inline_chapters({{"A", "00:00:00.000", "00:00:09.000"}}));
    test_support::expect_true(
        !structured(past_end)["data"]["valid"].get<bool>(), "a chapter past the duration is invalid");
    const Json too_short = validate(inline_chapters({{"A", "00:00:00.000", "00:00:00.500"}}));
    test_support::expect_true(
        !structured(too_short)["data"]["valid"].get<bool>(), "a chapter under one second is invalid");
    const Json reversed = validate(inline_chapters({{"A", "00:00:04.000", "00:00:02.000"}}));
    test_support::expect_true(!structured(reversed)["data"]["valid"].get<bool>(), "an end before the start is invalid");
    const Json bad_time = validate(inline_chapters({{"A", "soon", "00:00:02.000"}}));
    test_support::expect_true(!structured(bad_time)["data"]["valid"].get<bool>(), "an unreadable timestamp is invalid");

    auto with_settings = inline_chapters({{"A", "0", "2000"}});
    with_settings["output"] = Json {{"folder", "../escape"}};
    const Json escaping = validate(with_settings);
    test_support::expect_true(!structured(escaping)["data"]["valid"].get<bool>(),
        "an output folder that escapes the source folder is invalid");

    const Json embedded = validate(Json {{"kind", "embedded"}});
    test_support::expect_true(
        !structured(embedded)["data"]["valid"].get<bool>(), "a video without embedded chapters has none to validate");
    test_support::expect_eq(structured(embedded)["data"]["errors"][0]["code"].get<std::string>(),
        std::string {"embedded_chapters_missing"},
        "and says so");

    const Json chaptered = call_tool(*fixture.harness,
        "validate_chapters",
        Json {{"source", fixture.video("chaptered.mp4")}, {"chapter_source", Json {{"kind", "embedded"}}}});
    expect_conforms(*fixture.harness, "validate_chapters", chaptered);
    test_support::expect_true(structured(chaptered)["data"]["valid"].get<bool>(), "embedded chapters validate");
    test_support::expect_eq(structured(chaptered)["data"]["chapter_count"].get<int>(), 3, "all three are read");

    write_file(fixture.root.path() / "chapters.json", chapter_json_text);
    const Json from_file =
        validate(Json {{"kind", "file"}, {"path", path_to_utf8(fixture.root.path() / "chapters.json")}});
    test_support::expect_true(structured(from_file)["data"]["valid"].get<bool>(), "a ChapterFile validates");
    write_file(fixture.root.path() / "broken.json", "{\"chapters\": [");
    const Json broken = validate(Json {{"kind", "file"}, {"path", path_to_utf8(fixture.root.path() / "broken.json")}});
    test_support::expect_true(!structured(broken)["data"]["valid"].get<bool>(), "a malformed ChapterFile is invalid");
    const Json missing = call_tool(*fixture.harness,
        "validate_chapters",
        Json {{"source", source},
            {"chapter_source", Json {{"kind", "file"}, {"path", path_to_utf8(fixture.root.path() / "none.json")}}}});
    test_support::expect_eq(
        error_code_of(missing), std::string {"SOURCE_NOT_FOUND"}, "a missing ChapterFile is reported");

    const Json unknown_kind = call_tool(
        *fixture.harness, "validate_chapters", Json {{"source", source}, {"chapter_source", Json {{"kind", "url"}}}});
    test_support::expect_eq(
        error_code_of(unknown_kind), std::string {"INVALID_ARGUMENT"}, "an unknown kind is refused");
    test_support::expect_eq(structured(unknown_kind)["error"]["details"]["violations"][0]["path"].get<std::string>(),
        std::string {"/chapter_source/kind"},
        "at the kind");
    const Json extra = call_tool(*fixture.harness,
        "validate_chapters",
        Json {{"source", source}, {"chapter_source", Json {{"kind", "embedded"}, {"path", "/x"}}}});
    test_support::expect_eq(
        error_code_of(extra), std::string {"INVALID_ARGUMENT"}, "a field that does not belong to the kind is refused");
    auto many = Json::array();
    for (auto index = 0; index < 256; ++index) {
        many.push_back(Json {{"name", "c"}, {"start", index}, {"end", index + 1}});
    }
    const Json too_many = call_tool(*fixture.harness,
        "validate_chapters",
        Json {{"source", source}, {"chapter_source", Json {{"kind", "inline"}, {"chapters", many}}}});
    test_support::expect_eq(
        error_code_of(too_many), std::string {"INVALID_ARGUMENT"}, "more than 255 chapters is refused");
}

auto test_read_chapter_file() -> void {
    Fixture fixture;
    const Path file = fixture.root.path() / "good.json";
    write_file(file, chapter_json_text);

    const Json result = call_tool(*fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(file)}});
    expect_conforms(*fixture.harness, "read_chapter_file", result);
    const Json& data = structured(result)["data"];
    test_support::expect_true(data["valid"].get<bool>(), "a good file is valid");
    test_support::expect_true(!data["duration_checked"].get<bool>(), "without a source the duration is not checked");
    test_support::expect_eq(data["chapter_count"].get<int>(), 2, "two chapters");
    test_support::expect_eq(data["chapter_file"]["chapters"][1]["outputName"].get<std::string>(),
        std::string {"main part"},
        "outputName is kept");
    test_support::expect_eq(data["chapter_file"]["encoder"]["crf"].get<int>(), 20, "encoder overrides are reported");
    test_support::expect_eq(
        data["chapter_file"]["output"]["folder"].get<std::string>(), std::string {"clips"}, "and the output folder");
    test_support::expect_eq(data["format"].get<std::string>(), std::string {"json"}, "the format is reported");

    const Json checked = call_tool(*fixture.harness,
        "read_chapter_file",
        Json {{"path", path_to_utf8(file)}, {"source", fixture.video("short.mp4")}});
    expect_conforms(*fixture.harness, "read_chapter_file", checked);
    test_support::expect_true(
        structured(checked)["data"]["duration_checked"].get<bool>(), "with a source the duration is checked");
    test_support::expect_true(
        !structured(checked)["data"]["valid"].get<bool>(), "chapters past a short video are invalid");
    test_support::expect_true(
        !structured(checked)["data"].contains("chapter_file"), "an invalid file returns no chapters");
    test_support::expect_true(!structured(checked)["data"]["errors"].empty(), "but lists errors");

    const Path yaml = fixture.root.path() / "good.yaml";
    write_file(
        yaml, "version: 1\nchapters:\n  - name: \"Intro\"\n    start: \"00:00:00.000\"\n    end: \"00:00:02.000\"\n");
    const Json from_yaml = call_tool(*fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(yaml)}});
    expect_conforms(*fixture.harness, "read_chapter_file", from_yaml);
    test_support::expect_true(structured(from_yaml)["data"]["valid"].get<bool>(), "a YAML ChapterFile is read");
    test_support::expect_eq(
        structured(from_yaml)["data"]["format"].get<std::string>(), std::string {"yaml"}, "as yaml");

    const Path malformed = fixture.root.path() / "bad.json";
    write_file(malformed, R"({"version":1,"chapters":[{"name":"x","start":"0","end":"1000"}],"surprise":true})");
    const Json bad = call_tool(*fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(malformed)}});
    expect_conforms(*fixture.harness, "read_chapter_file", bad);
    test_support::expect_true(!structured(bad)["data"]["valid"].get<bool>(), "an unknown field makes a file invalid");
    test_support::expect_true(!bad["isError"].get<bool>(), "but reading it is not a tool error");

    const Json wrong_extension =
        call_tool(*fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(fixture.videos / "event.mp4")}});
    test_support::expect_eq(
        error_code_of(wrong_extension), std::string {"INVALID_ARGUMENT"}, "only .json, .yaml and .yml are read");
    const Json missing = call_tool(
        *fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(fixture.root.path() / "none.json")}});
    test_support::expect_eq(error_code_of(missing), std::string {"SOURCE_NOT_FOUND"}, "a missing file is reported");

    const Path huge = fixture.root.path() / "huge.json";
    write_file(huge, std::string(maximum_chapter_file_bytes + 1, ' '));
    const Json too_big = call_tool(*fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(huge)}});
    test_support::expect_eq(error_code_of(too_big),
        std::string {"INVALID_CHAPTER_SOURCE"},
        "an oversized file is refused before it is read");
}

auto test_read_chapter_file_changes_nothing() -> void {
    Fixture fixture;
    const Path file = fixture.root.path() / "good.json";
    write_file(file, chapter_json_text);
    const auto before = mcp_test::tree_snapshot(fixture.root.path());
    static_cast<void>(call_tool(*fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(file)}}));
    test_support::expect_true(
        before == mcp_test::tree_snapshot(fixture.root.path()), "reading a ChapterFile changes nothing");
}

auto test_save_chapter_file() -> void {
    Fixture fixture;
    const Path target = fixture.root.path() / "out" / "event chapters.json";
    const auto chapters = Json::parse(
        R"([{"name":"Intro","start":"00:00:00.000","end":"00:00:02.000"},{"name":"Rest","start":2000,"end":"00:00:06.000","outputName":"rest"}])");

    const Json saved =
        call_tool(*fixture.harness, "save_chapter_file", Json {{"path", path_to_utf8(target)}, {"chapters", chapters}});
    expect_conforms(*fixture.harness, "save_chapter_file", saved);
    test_support::expect_true(!saved["isError"].get<bool>(), "a new file is created");
    test_support::expect_eq(
        structured(saved)["data"]["path"].get<std::string>(), path_to_utf8(target), "the exact path is returned");
    test_support::expect_true(std::filesystem::is_regular_file(target), "the file exists");
    test_support::expect_eq(
        structured(saved)["data"]["bytes"].get<size_t>(), std::filesystem::file_size(target), "the size matches");

    const Json read_back = call_tool(*fixture.harness,
        "read_chapter_file",
        Json {{"path", path_to_utf8(target)}, {"source", fixture.video("event.mp4")}});
    expect_conforms(*fixture.harness, "read_chapter_file", read_back);
    test_support::expect_true(structured(read_back)["data"]["valid"].get<bool>(), "the saved file loads and validates");
    test_support::expect_eq(
        structured(read_back)["data"]["chapter_file"]["chapters"][1]["outputName"].get<std::string>(),
        std::string {"rest"},
        "with its content");

    // A second save to the same path never changes the first file.
    const std::string original = mcp_test::read_file(target);
    const Json again = call_tool(*fixture.harness,
        "save_chapter_file",
        Json {{"path", path_to_utf8(target)}, {"chapters", Json::parse(R"([{"name":"Other","start":0,"end":3000}])")}});
    expect_conforms(*fixture.harness, "save_chapter_file", again);
    test_support::expect_eq(error_code_of(again), std::string {"OUTPUT_COLLISION"}, "an existing file is a collision");
    test_support::expect_true(structured(again)["error"]["retryable"].get<bool>(), "retryable with another path");
    test_support::expect_eq(structured(again)["error"]["details"]["collisions"][0]["path"].get<std::string>(),
        path_to_utf8(target),
        "the path is named");
    test_support::expect_eq(mcp_test::read_file(target), original, "the existing file is byte for byte unchanged");

    // A directory at the path is a collision too.
    std::filesystem::create_directories(fixture.root.path() / "folder.json");
    const Json over_directory = call_tool(*fixture.harness,
        "save_chapter_file",
        Json {{"path", path_to_utf8(fixture.root.path() / "folder.json")}, {"chapters", chapters}});
    test_support::expect_eq(
        error_code_of(over_directory), std::string {"OUTPUT_COLLISION"}, "a directory at the path is a collision");

    // A dangling link is not followed and not replaced: a symbolic link, and on Windows a junction too.
    auto link_number = 0;
    for (const test_links::LinkKind& kind : test_links::dangling_links()) {
        const std::string tag = std::to_string(++link_number);
        test_links::scenario("a dangling " + kind.name, [&]() -> void {
            const Path link = fixture.root.path() / ("link" + tag + ".json");
            kind.create_dangling(fixture.root.path() / ("nowhere" + tag + ".json"), link);
            const Json over_link = call_tool(
                *fixture.harness, "save_chapter_file", Json {{"path", path_to_utf8(link)}, {"chapters", chapters}});
            test_support::expect_eq(
                error_code_of(over_link), std::string {"OUTPUT_COLLISION"}, "a link at the path is a collision");
            test_support::expect_true(!std::filesystem::exists(fixture.root.path() / ("nowhere" + tag + ".json")),
                "and its target is not created");
        });
    }

    // A read-only chapter file is an existing file: it collides and is not changed.
    {
        const Path locked = fixture.root.path() / "locked.json";
        write_file(locked, "user chapters");
        const test_links::ReadOnlyFile marked {locked};
        const Json over_locked = call_tool(
            *fixture.harness, "save_chapter_file", Json {{"path", path_to_utf8(locked)}, {"chapters", chapters}});
        test_support::expect_eq(
            error_code_of(over_locked), std::string {"OUTPUT_COLLISION"}, "a read-only file is a collision");
        test_support::expect_eq(mcp_test::read_file(locked), std::string {"user chapters"}, "and keeps its bytes");
        test_support::expect_true(marked.marked(), "and its mark");
    }

    // A folder nobody can write to fails the save without creating anything.
    test_links::scenario("a folder nobody can write to", [&]() -> void {
        const Path closed = fixture.root.path() / "closed";
        std::filesystem::create_directories(closed);
        const test_links::UnwritableFolder guard {closed};
        const Json into_closed = call_tool(*fixture.harness,
            "save_chapter_file",
            Json {{"path", path_to_utf8(closed / "chapters.json")}, {"chapters", chapters}});
        test_support::expect_true(into_closed["isError"].get<bool>(), "the save is refused");
        test_support::expect_true(!std::filesystem::exists(closed / "chapters.json"), "and nothing is created");
    });

    // YAML round trip with characters that need quoting.
    const Path yaml_target = fixture.root.path() / "tricky.yml";
    const auto tricky = Json::parse(
        R"([{"name":"Q&A: \"questions\" # not a comment","start":"00:00:00.000","end":"00:00:02.000"},{"name":"源 line\nbreak","start":2000,"end":4000}])");
    const Json yaml_saved = call_tool(
        *fixture.harness, "save_chapter_file", Json {{"path", path_to_utf8(yaml_target)}, {"chapters", tricky}});
    expect_conforms(*fixture.harness, "save_chapter_file", yaml_saved);
    test_support::expect_true(!yaml_saved["isError"].get<bool>(), "YAML is written");
    test_support::expect_eq(structured(yaml_saved)["data"]["format"].get<std::string>(),
        std::string {"yaml"},
        "inferred from the extension");
    const Json yaml_read = call_tool(*fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(yaml_target)}});
    test_support::expect_true(structured(yaml_read)["data"]["valid"].get<bool>(), "the YAML loads");
    test_support::expect_eq(structured(yaml_read)["data"]["chapter_file"]["chapters"][0]["name"].get<std::string>(),
        std::string {"Q&A: \"questions\" # not a comment"},
        "special characters survive the round trip");
    test_support::expect_eq(structured(yaml_read)["data"]["chapter_file"]["chapters"][1]["name"].get<std::string>(),
        std::string {"\xE6\xBA\x90 line\nbreak"},
        "Unicode and line breaks survive");

    // Output and encoder blocks are written and read back.
    const Path with_blocks = fixture.root.path() / "blocks.json";
    const Json blocks = call_tool(*fixture.harness,
        "save_chapter_file",
        Json {{"path", path_to_utf8(with_blocks)},
            {"chapters", chapters},
            {"output", Json {{"folder", "clips"}}},
            {"encoder", Json {{"crf", 19}, {"preset", "fast"}}}});
    test_support::expect_true(!blocks["isError"].get<bool>(), "output and encoder blocks are accepted");
    const Json blocks_read =
        call_tool(*fixture.harness, "read_chapter_file", Json {{"path", path_to_utf8(with_blocks)}});
    test_support::expect_eq(structured(blocks_read)["data"]["chapter_file"]["encoder"]["preset"].get<std::string>(),
        std::string {"fast"},
        "the preset is kept");

    // Invalid content writes nothing.
    const Path rejected = fixture.root.path() / "rejected.json";
    const Json reversed = call_tool(*fixture.harness,
        "save_chapter_file",
        Json {
            {"path", path_to_utf8(rejected)}, {"chapters", Json::parse(R"([{"name":"A","start":3000,"end":1000}])")}});
    test_support::expect_eq(
        error_code_of(reversed), std::string {"INVALID_CHAPTER_SOURCE"}, "invalid chapters are refused");
    test_support::expect_true(!std::filesystem::exists(rejected), "and no file is created");
    const Json beyond = call_tool(*fixture.harness,
        "save_chapter_file",
        Json {{"path", path_to_utf8(rejected)}, {"source", fixture.video("short.mp4")}, {"chapters", chapters}});
    test_support::expect_eq(
        error_code_of(beyond), std::string {"INVALID_CHAPTER_SOURCE"}, "chapters past the source duration are refused");
    test_support::expect_true(!std::filesystem::exists(rejected), "and no file is created");

    const Json no_extension = call_tool(*fixture.harness,
        "save_chapter_file",
        Json {{"path", path_to_utf8(fixture.root.path() / "chapters.txt")}, {"chapters", chapters}});
    test_support::expect_eq(
        error_code_of(no_extension), std::string {"INVALID_ARGUMENT"}, "an unknown extension is refused");
    const Json mismatch = call_tool(*fixture.harness,
        "save_chapter_file",
        Json {{"path", path_to_utf8(fixture.root.path() / "m.json")}, {"format", "yaml"}, {"chapters", chapters}});
    test_support::expect_eq(error_code_of(mismatch),
        std::string {"INVALID_ARGUMENT"},
        "a format that disagrees with the extension is refused");
    const Json relative =
        call_tool(*fixture.harness, "save_chapter_file", Json {{"path", "chapters.json"}, {"chapters", chapters}});
    test_support::expect_eq(error_code_of(relative), std::string {"INVALID_ARGUMENT"}, "a relative path is refused");
}

auto test_save_chapter_file_touches_only_its_target() -> void {
    Fixture fixture;
    write_file(fixture.root.path() / "keep" / "neighbour.json", "neighbour");
    const auto before = mcp_test::tree_snapshot(fixture.root.path());
    const Path target = fixture.root.path() / "keep" / "new.json";
    static_cast<void>(call_tool(*fixture.harness,
        "save_chapter_file",
        Json {{"path", path_to_utf8(target)}, {"chapters", Json::parse(R"([{"name":"A","start":0,"end":2000}])")}}));
    auto after = mcp_test::tree_snapshot(fixture.root.path());
    test_support::expect_eq(after.size(), before.size() + 1, "exactly one entry was added");
    for (const std::string& entry : before) {
        test_support::expect_true(
            std::ranges::find(after, entry) != after.end(), "every earlier entry is unchanged: " + entry);
    }
}

[[nodiscard]] auto job(const std::string& source, Json chapter_source) -> Json {
    return Json {{"source", source}, {"chapter_source", std::move(chapter_source)}};
}

auto test_plan_export_paths_and_settings() -> void {
    Fixture fixture;
    const auto before = mcp_test::tree_snapshot(fixture.root.path());
    write_file(fixture.harness->settings_path, "[encoding]\nx264Crf=22\n");
    const auto before_with_settings = mcp_test::tree_snapshot(fixture.root.path());
    auto event_job = job(fixture.video("event.mp4"),
        inline_chapters({{"Opening", "00:00:00.000", "00:00:02.500"}, {"Closing", "00:00:02.500", "00:00:06.000"}}));
    event_job["settings"] = Json {{"crf", 30}, {"preset", "fast"}, {"encoder", "x264"}};
    const Json result = call_tool(
        *fixture.harness, "plan_export", Json {{"jobs", Json::array({event_job})}, {"include_commands", true}});
    expect_conforms(*fixture.harness, "plan_export", result);
    test_support::expect_true(!result["isError"].get<bool>(), "a plan should succeed: " + result.dump());
    const Json& data = structured(result)["data"];
    test_support::expect_true(data["plan_id"].get<std::string>().starts_with("plan_"), "a plan id is returned");
    test_support::expect_eq(data["totals"]["clips"].get<int>(), 2, "two clips are planned");
    const Json& planned = data["jobs"][0];
    const std::string expected_directory = path_to_utf8(fixture.videos / "event_chapters");
    test_support::expect_eq(planned["output_directory"].get<std::string>(),
        expected_directory,
        "the default output folder is beside the video");
    test_support::expect_true(planned["creates_output_directory"].get<bool>(), "and would be created");
    test_support::expect_eq(planned["segments"][0]["output_path"].get<std::string>(),
        path_to_utf8(fixture.videos / "event_chapters" / "01 - Opening.mp4"),
        "exact clip path");
    test_support::expect_eq(planned["segments"][1]["output_path"].get<std::string>(),
        path_to_utf8(fixture.videos / "event_chapters" / "02 - Closing.mp4"),
        "second clip path");
    test_support::expect_eq(planned["settings"]["crf"].get<int>(), 30, "the call override wins over stored settings");
    test_support::expect_eq(
        planned["settings"]["x264_preset"].get<std::string>(), std::string {"fast"}, "the preset override applies");
    test_support::expect_eq(
        planned["encoder"]["planned"].get<std::string>(), std::string {"x264"}, "the planned encoder is shown");
    test_support::expect_eq(planned["encoder"]["quality_value"].get<int>(), 30, "with its quality");
    test_support::expect_eq(planned["source"]["duration_ms"].get<int>(), 6000, "source identity is bound to the plan");
    test_support::expect_eq(planned["chapter_source"]["kind"].get<std::string>(),
        std::string {"inline"},
        "the chapter source kind is shown");
    test_support::expect_eq(
        data["policy"]["overwrite"].get<std::string>(), std::string {"never"}, "the policy is shown");

    // The command comes from the execution engine and can never overwrite.
    const Json& command = planned["segments"][0]["command"];
    test_support::expect_true(
        std::ranges::find(command, Json("-n")) != command.end(), "the command refuses to overwrite (-n)");
    test_support::expect_true(std::ranges::find(command, Json("-y")) == command.end(), "and never carries -y");
    const auto whitelist = std::ranges::find(command, Json("-protocol_whitelist"));
    const auto input_flag = std::ranges::find(command, Json("-i"));
    test_support::expect_true(whitelist != command.end() && whitelist + 1 != command.end()
            && input_flag != command.end() && whitelist < input_flag && *(whitelist + 1) == Json("file"),
        "the command is restricted to local files before its input (-protocol_whitelist file)");
    test_support::expect_eq(command.back().get<std::string>(),
        planned["segments"][0]["output_path"].get<std::string>(),
        "the command ends with the planned path");

    test_support::expect_true(fixture.harness->context->plans->find(data["plan_id"].get<std::string>()) != nullptr,
        "the plan is kept for a later call");
    test_support::expect_true(
        before_with_settings == mcp_test::tree_snapshot(fixture.root.path()), "planning creates no file or folder");
    test_support::expect_true(
        !std::filesystem::exists(fixture.videos / "event_chapters"), "not even the output folder");

    const Json without_commands = call_tool(*fixture.harness, "plan_export", Json {{"jobs", Json::array({event_job})}});
    test_support::expect_true(!structured(without_commands)["data"]["jobs"][0]["segments"][0].contains("command"),
        "commands are listed only on request");
    test_support::expect_true(
        data["plan_id"] != structured(without_commands)["data"]["plan_id"], "every plan has its own id");
}

auto test_plan_export_explicit_directory_and_embedded() -> void {
    Fixture fixture;
    const Path destination = fixture.root.path() / "new place" / "clips";
    auto embedded_job = job(fixture.video("chaptered.mp4"), Json {{"kind", "embedded"}});
    embedded_job["output_directory"] = path_to_utf8(destination);
    const Json result = call_tool(*fixture.harness, "plan_export", Json {{"jobs", Json::array({embedded_job})}});
    expect_conforms(*fixture.harness, "plan_export", result);
    test_support::expect_true(!result["isError"].get<bool>(), "an embedded plan with an explicit folder succeeds");
    const Json& planned = structured(result)["data"]["jobs"][0];
    test_support::expect_eq(
        planned["output_directory"].get<std::string>(), path_to_utf8(destination), "the explicit folder is used");
    test_support::expect_eq(planned["chapter_count"].get<int>(), 3, "embedded chapters are planned");
    test_support::expect_eq(
        planned["segments"][2]["name"].get<std::string>(), std::string {"Three"}, "with their titles");
    test_support::expect_true(!std::filesystem::exists(destination), "the new folder is not created by a plan");

    const Json no_chapters = call_tool(*fixture.harness,
        "plan_export",
        Json {{"jobs", Json::array({job(fixture.video("event.mp4"), Json {{"kind", "embedded"}})})}});
    expect_conforms(*fixture.harness, "plan_export", no_chapters);
    test_support::expect_eq(error_code_of(no_chapters),
        std::string {"NO_EMBEDDED_CHAPTERS"},
        "a single video without embedded chapters is an error");

    const Json mixed = call_tool(*fixture.harness,
        "plan_export",
        Json {{"jobs",
            Json::array({job(fixture.video("event.mp4"), Json {{"kind", "embedded"}}),
                job(fixture.video("chaptered.mp4"), Json {{"kind", "embedded"}})})}});
    expect_conforms(*fixture.harness, "plan_export", mixed);
    test_support::expect_true(!mixed["isError"].get<bool>(), "in a batch a video without chapters is skipped");
    test_support::expect_eq(structured(mixed)["data"]["skipped"].size(), size_t {1}, "and reported as skipped");
    test_support::expect_eq(structured(mixed)["data"]["jobs"].size(), size_t {1}, "while the others are planned");
    test_support::expect_eq(structured(mixed)["data"]["jobs"][0]["index"].get<int>(), 1, "keeping the request index");
}

auto test_null_arguments_are_omitted_ones() -> void {
    Fixture fixture;
    const auto chapters = inline_chapters({{"Opening", "00:00:00.000", "00:00:02.500"}});
    auto planned_job = job(fixture.video("event.mp4"), chapters);
    planned_job["output_directory"] = nullptr;
    planned_job["settings"] = Json {{"crf", nullptr}};
    const Json result = call_tool(*fixture.harness,
        "plan_export",
        Json {{"jobs", Json::array({planned_job})},
            {"batch", nullptr},
            {"aggregate_json_path", nullptr},
            {"aggregate_csv_path", nullptr},
            {"include_commands", nullptr},
            {"stop_on_first_error", nullptr}});
    expect_conforms(*fixture.harness, "plan_export", result);
    test_support::expect_true(!result["isError"].get<bool>(), "null optional fields mean absent: " + result.dump());

    // Null in a required place is reported as missing, not accepted.
    const Json missing = call_tool(*fixture.harness, "probe_video", Json {{"source", nullptr}});
    test_support::expect_eq(
        error_code_of(missing), std::string {"INVALID_ARGUMENT"}, "a null required field is refused");
    test_support::expect_true(
        structured(missing)["error"]["message"].get<std::string>().find("source") != std::string::npos, "and named");

    // The text "null" is a relative path, refused like any other, with a hint that optional fields can be left out.
    const Json text = call_tool(
        *fixture.harness, "plan_export", Json {{"jobs", Json::array({planned_job})}, {"aggregate_csv_path", "null"}});
    test_support::expect_eq(error_code_of(text), std::string {"INVALID_ARGUMENT"}, "the text null is not a path");
    test_support::expect_true(
        structured(text)["error"]["hint"].get<std::string>().find("left out") != std::string::npos,
        "the hint says optional fields can be left out");
}

auto test_plan_export_collisions() -> void {
    Fixture fixture;
    const auto chapters =
        inline_chapters({{"Opening", "00:00:00.000", "00:00:02.500"}, {"Closing", "00:00:02.500", "00:00:06.000"}});
    const Path existing = fixture.videos / "event_chapters" / "02 - Closing.mp4";
    write_file(existing, "precious earlier export");
    const auto before = mcp_test::tree_snapshot(fixture.root.path());

    const Json result = call_tool(
        *fixture.harness, "plan_export", Json {{"jobs", Json::array({job(fixture.video("event.mp4"), chapters)})}});
    expect_conforms(*fixture.harness, "plan_export", result);
    test_support::expect_eq(error_code_of(result), std::string {"OUTPUT_COLLISION"}, "an existing clip is a collision");
    test_support::expect_true(structured(result)["error"]["retryable"].get<bool>(), "retryable with another folder");
    const Json& collision = structured(result)["error"]["details"]["collisions"][0];
    test_support::expect_eq(
        collision["path"].get<std::string>(), path_to_utf8(existing), "the colliding path is named");
    test_support::expect_eq(collision["reason"].get<std::string>(), std::string {"target-exists"}, "with the reason");
    test_support::expect_eq(collision["chapter_index"].get<int>(), 1, "and the chapter");
    test_support::expect_true(before == mcp_test::tree_snapshot(fixture.root.path()),
        "the existing file is untouched and nothing was created");

    // Retrying with a new folder works.
    auto retry = job(fixture.video("event.mp4"), chapters);
    retry["output_directory"] = path_to_utf8(fixture.root.path() / "elsewhere");
    test_support::expect_true(
        !call_tool(*fixture.harness, "plan_export", Json {{"jobs", Json::array({retry})}})["isError"].get<bool>(),
        "another destination plans cleanly");

    // A planned clip may not replace an input.
    auto onto_source = job(fixture.video("event.mp4"), chapters);
    onto_source["output_directory"] = path_to_utf8(fixture.videos);
    auto naming = Json::parse(
        R"({"kind":"inline","output":{"namingPattern":"event"},"chapters":[{"name":"x","start":0,"end":2000}]})");
    onto_source["chapter_source"] = naming;
    const Json clobber = call_tool(*fixture.harness, "plan_export", Json {{"jobs", Json::array({onto_source})}});
    expect_conforms(*fixture.harness, "plan_export", clobber);
    test_support::expect_eq(error_code_of(clobber),
        std::string {"OUTPUT_COLLISION"},
        "a clip that would replace the source is a collision");
    test_support::expect_eq(structured(clobber)["error"]["details"]["collisions"][0]["reason"].get<std::string>(),
        std::string {"input-alias"},
        "named as the source it would replace");

    // Two jobs aiming at the same folder with the same names collide inside the plan.
    auto first = job(fixture.video("event.mp4"), chapters);
    auto second = job(fixture.video("plain.mp4"), chapters);
    first["output_directory"] = path_to_utf8(fixture.root.path() / "shared");
    second["output_directory"] = path_to_utf8(fixture.root.path() / "shared");
    auto naming_pattern = Json::parse(
        R"({"kind":"inline","output":{"namingPattern":"clip"},"chapters":[{"name":"x","start":0,"end":2000}]})");
    first["chapter_source"] = naming_pattern;
    second["chapter_source"] = naming_pattern;
    const Json duplicate = call_tool(*fixture.harness, "plan_export", Json {{"jobs", Json::array({first, second})}});
    expect_conforms(*fixture.harness, "plan_export", duplicate);
    test_support::expect_eq(
        error_code_of(duplicate), std::string {"OUTPUT_COLLISION"}, "two clips with one path collide");

    // Aggregate manifests are create-only too.
    write_file(fixture.root.path() / "all.json", "{}");
    const Json aggregate = call_tool(*fixture.harness,
        "plan_export",
        Json {{"jobs", Json::array({retry})}, {"aggregate_json_path", path_to_utf8(fixture.root.path() / "all.json")}});
    test_support::expect_eq(
        error_code_of(aggregate), std::string {"OUTPUT_COLLISION"}, "an existing aggregate manifest is a collision");
    const Json fresh_aggregate = call_tool(*fixture.harness,
        "plan_export",
        Json {{"jobs", Json::array({retry})}, {"aggregate_csv_path", path_to_utf8(fixture.root.path() / "all.csv")}});
    test_support::expect_true(!fresh_aggregate["isError"].get<bool>(), "a new aggregate path is accepted");
    test_support::expect_eq(structured(fresh_aggregate)["data"]["manifests"]["aggregate_csv_path"].get<std::string>(),
        path_to_utf8(fixture.root.path() / "all.csv"),
        "and echoed");
    test_support::expect_true(!std::filesystem::exists(fixture.root.path() / "all.csv"), "without creating it");
}

auto test_plan_export_argument_errors() -> void {
    Fixture fixture;
    const auto chapters = inline_chapters({{"A", "0", "2000"}});
    const auto good_job = job(fixture.video("event.mp4"), chapters);
    const auto expect_code =
        [&](const Json& arguments, const std::string_view code, const std::string_view message) -> void {
        const Json result = call_tool(*fixture.harness, "plan_export", arguments);
        expect_conforms(*fixture.harness, "plan_export", result);
        test_support::expect_eq(
            error_code_of(result), std::string {code}, std::string {message} + ": " + result.dump());
    };

    expect_code(Json::object(), "INVALID_ARGUMENT", "neither jobs nor batch");
    expect_code(Json {{"jobs", Json::array({good_job})},
                    {"batch", Json {{"source", fixture.video("event.mp4")}, {"use_embedded_chapters", true}}}},
        "INVALID_ARGUMENT",
        "both jobs and batch");
    expect_code(Json {{"jobs", Json::array()}}, "INVALID_ARGUMENT", "an empty job list");
    // There is no product limit on the number of jobs: 40 plan, each into its own folder.
    auto many = Json::array();
    for (auto index = 0; index < 40; ++index) {
        auto each = good_job;
        each["output_directory"] = path_to_utf8(fixture.root.path() / std::format("out {}", index));
        many.push_back(std::move(each));
    }
    const Json planned_many = call_tool(*fixture.harness, "plan_export", Json {{"jobs", many}});
    test_support::expect_true(!planned_many["isError"].get<bool>(), "forty jobs plan: " + planned_many.dump());
    test_support::expect_eq(structured(planned_many)["data"]["totals"]["jobs"].get<int>(), 40, "all of them");

    auto bad_settings = good_job;
    bad_settings["settings"] = Json {{"crf", 99}};
    expect_code(Json {{"jobs", Json::array({bad_settings})}}, "INVALID_ARGUMENT", "an out-of-range crf");
    // No shell is involved, so a preset is passed to ffmpeg as one argument whatever characters it has; only a
    // control character, which cannot be passed in an argument list, is refused (as main's settings resolution does).
    auto odd_preset = good_job;
    odd_preset["settings"] = Json {{"preset", "p7 hq; not a shell"}};
    const Json odd = call_tool(*fixture.harness, "plan_export", Json {{"jobs", Json::array({odd_preset})}});
    test_support::expect_true(!odd["isError"].get<bool>(), "any printable preset text is accepted: " + odd.dump());
    test_support::expect_eq(structured(odd)["data"]["jobs"][0]["settings"]["x264_preset"].get<std::string>(),
        std::string {"p7 hq; not a shell"},
        "and passed on unchanged");
    bad_settings["settings"] = Json {{"preset", "slow\nfast"}};
    expect_code(Json {{"jobs", Json::array({bad_settings})}}, "INVALID_SETTINGS", "a preset with a control character");
    bad_settings["settings"] = Json {{"encoder", "av1"}};
    expect_code(Json {{"jobs", Json::array({bad_settings})}}, "INVALID_ARGUMENT", "an unknown encoder");
    bad_settings["settings"] = Json {{"extra_ffmpeg_args", "-y"}};
    expect_code(
        Json {{"jobs", Json::array({bad_settings})}}, "INVALID_ARGUMENT", "raw ffmpeg arguments are not accepted");
    bad_settings["settings"] = Json {{"overwrite", true}};
    expect_code(
        Json {{"jobs", Json::array({bad_settings})}}, "INVALID_ARGUMENT", "an overwrite setting is not accepted");

    auto relative_output = good_job;
    relative_output["output_directory"] = "clips";
    expect_code(Json {{"jobs", Json::array({relative_output})}}, "INVALID_ARGUMENT", "a relative output folder");
    auto url_output = good_job;
    url_output["output_directory"] = "s3://bucket/clips";
    expect_code(Json {{"jobs", Json::array({url_output})}}, "INVALID_ARGUMENT", "a URL as output folder");
    expect_code(Json {{"jobs", Json::array({job(fixture.video("missing.mp4"), chapters)})}},
        "SOURCE_NOT_FOUND",
        "a missing video");
    expect_code(Json {{"jobs", Json::array({job(fixture.video("broken.mp4"), chapters)})}},
        "PROBE_FAILED",
        "an unreadable video");
    expect_code(Json {{"jobs", Json::array({job(fixture.video("event.mp4"), inline_chapters({{"A", "0", "99000"}}))})}},
        "INVALID_CHAPTER_SOURCE",
        "chapters past the end");
    expect_code(Json {{"jobs",
                    Json::array({job(fixture.video("event.mp4"),
                        Json {{"kind", "file"}, {"path", path_to_utf8(fixture.root.path() / "none.json")}})})}},
        "SOURCE_NOT_FOUND",
        "a missing ChapterFile");
    expect_code(Json {{"jobs", Json::array({job(fixture.video("short.mp4"), inline_chapters({{"A", "0", "2000"}}))})}},
        "INVALID_CHAPTER_SOURCE",
        "a chapter past a short video");

    auto traversal = good_job;
    traversal["chapter_source"] = Json::parse(
        R"({"kind":"inline","output":{"folder":"../outside"},"chapters":[{"name":"x","start":0,"end":2000}]})");
    expect_code(Json {{"jobs", Json::array({traversal})}},
        "INVALID_SETTINGS",
        "an output folder name that climbs out of the source folder");
}

auto test_plan_export_options_and_bounds() -> void {
    Fixture fixture;
    const auto chapters = inline_chapters({{"A", "0", "2000"}});
    auto hardware = job(fixture.video("event.mp4"), chapters);
    hardware["settings"] = Json {{"encoder", "hevc_nvenc"}};
    const Json hardware_result = call_tool(
        *fixture.harness, "plan_export", Json {{"jobs", Json::array({hardware})}, {"stop_on_first_error", true}});
    expect_conforms(*fixture.harness, "plan_export", hardware_result);
    test_support::expect_true(!hardware_result["isError"].get<bool>(), "a hardware encoder plans");
    test_support::expect_true(
        structured(hardware_result)["data"]["jobs"][0]["settings"]["stop_on_first_error"].get<bool>(),
        "stop_on_first_error applies");
    test_support::expect_true(!structured(hardware_result)["warnings"].empty(),
        "and the encoder check is flagged as happening at export time");

    // Large plans are listed within the response bound but stored whole.
    Json large_chapters = Json::object();
    large_chapters["kind"] = "inline";
    auto list = Json::array();
    for (auto index = 0; index < 255; ++index) {
        list.push_back(
            Json {{"name", std::format("Part {}", index)}, {"start", index * 1000}, {"end", (index + 1) * 1000}});
    }
    large_chapters["chapters"] = list;
    fixture.ffprobe.add("long.mp4", FakeMedia {.duration = "300.0"});
    fixture.ffprobe.add("long2.mp4", FakeMedia {.duration = "300.0"});
    fixture.ffprobe.add("long3.mp4", FakeMedia {.duration = "300.0"});
    for (const char* const name : {"long.mp4", "long2.mp4", "long3.mp4"}) {
        write_file(fixture.videos / name, "x");
    }
    fixture.harness = mcp_test::make_harness(fixture.ffprobe, fixture.root.path());
    const Json large = call_tool(*fixture.harness,
        "plan_export",
        Json {{"jobs",
            Json::array({job(fixture.video("long.mp4"), large_chapters),
                job(fixture.video("long2.mp4"), large_chapters),
                job(fixture.video("long3.mp4"), large_chapters)})}});
    expect_conforms(*fixture.harness, "plan_export", large);
    test_support::expect_true(!large["isError"].get<bool>(), "a large plan succeeds: " + large.dump().substr(0, 300));
    test_support::expect_eq(structured(large)["data"]["totals"]["clips"].get<int>(), 765, "every clip is counted");
    auto omitted = size_t {0};
    for (const Json& planned : structured(large)["data"]["jobs"]) {
        omitted += planned["segments_omitted"].get<size_t>();
    }
    test_support::expect_eq(
        omitted, size_t {765 - maximum_listed_segments}, "the listing is bounded and says how much is omitted");
    const auto stored = fixture.harness->context->plans->find(structured(large)["data"]["plan_id"].get<std::string>());
    test_support::expect_true(stored != nullptr, "the stored plan exists");
    auto stored_clips = size_t {0};
    for (const ResolvedExportJob& planned : stored->resolution.jobs) {
        stored_clips += planned.segments.size();
    }
    test_support::expect_eq(stored_clips, size_t {765}, "and holds every clip");
}

auto test_plan_export_batch() -> void {
    Fixture fixture;
    const Path batch_sources = fixture.root.path() / "batch videos";
    const Path batch_chapters = fixture.root.path() / "batch chapters";
    for (const char* const name : {"alpha", "beta"}) {
        write_file(batch_sources / (std::string {name} + ".mp4"), "x");
        write_file(batch_chapters / (std::string {name} + ".json"),
            R"({"version":1,"chapters":[{"name":"One","start":0,"end":2000}]})");
        fixture.ffprobe.add(std::string {name} + ".mp4", FakeMedia {});
    }
    fixture.harness = mcp_test::make_harness(fixture.ffprobe, fixture.root.path());

    const Json paired = call_tool(*fixture.harness,
        "plan_export",
        Json {{"batch",
            Json {{"source", path_to_utf8(batch_sources)}, {"chapter_files", path_to_utf8(batch_chapters)}}}});
    expect_conforms(*fixture.harness, "plan_export", paired);
    test_support::expect_true(!paired["isError"].get<bool>(),
        "a folder of videos pairs with a folder of ChapterFiles: " + paired.dump().substr(0, 400));
    test_support::expect_eq(structured(paired)["data"]["jobs"].size(), size_t {2}, "two jobs");
    test_support::expect_eq(structured(paired)["data"]["jobs"][0]["chapter_source"]["kind"].get<std::string>(),
        std::string {"file"},
        "from ChapterFiles");

    write_file(batch_sources / "gamma.mp4", "x");
    fixture.ffprobe.add("gamma.mp4", FakeMedia {});
    fixture.harness = mcp_test::make_harness(fixture.ffprobe, fixture.root.path());
    const Json unpaired = call_tool(*fixture.harness,
        "plan_export",
        Json {{"batch",
            Json {{"source", path_to_utf8(batch_sources)}, {"chapter_files", path_to_utf8(batch_chapters)}}}});
    expect_conforms(*fixture.harness, "plan_export", unpaired);
    test_support::expect_eq(error_code_of(unpaired),
        std::string {"INVALID_BATCH_PAIRING"},
        "a video without a ChapterFile is not guessed at");

    const Json one_file = call_tool(*fixture.harness,
        "plan_export",
        Json {{"batch",
            Json {{"source", fixture.video("event.mp4")},
                {"chapter_files", path_to_utf8(batch_chapters / "alpha.json")}}}});
    expect_conforms(*fixture.harness, "plan_export", one_file);
    test_support::expect_true(!one_file["isError"].get<bool>(), "one video with one ChapterFile plans");

    const Json missing = call_tool(*fixture.harness,
        "plan_export",
        Json {{"batch",
            Json {{"source", path_to_utf8(fixture.root.path() / "nothing")}, {"use_embedded_chapters", true}}}});
    test_support::expect_eq(
        error_code_of(missing), std::string {"SOURCE_NOT_FOUND"}, "a missing batch source is reported");
}

auto test_cancelled_call_is_stopped() -> void {
    Fixture fixture;
    auto stop = std::stop_source {};
    stop.request_stop();
    const ToolDefinition* const tool = fixture.harness->registry.find("plan_export");
    const Json result = fixture.harness->registry.call(*tool,
        Json {{"jobs", Json::array({job(fixture.video("event.mp4"), inline_chapters({{"A", "0", "2000"}}))})}},
        stop.get_token());
    test_support::expect_true(result["isError"].get<bool>(), "a cancelled planning call does not report success");
    test_support::expect_eq(fixture.harness->context->plans->size(), size_t {0}, "and stores no plan");
}

auto test_handler_exception_becomes_internal_error() -> void {
    auto registry = ToolRegistry {};
    registry.add(ToolDefinition {
        .name = "boom",
        .description = "Throws.",
        .input_schema = schema::object_type({}),
        .data_schema = schema::object_type({}),
        .annotations = ToolAnnotations {.title = "Boom"},
        .handler = [](const Json&, const std::stop_token) -> ToolOutcome { throw std::runtime_error("kaboom"); },
    });
    const Json result = registry.call(*registry.find("boom"), Json::object(), std::stop_token {});
    test_support::expect_true(result["isError"].get<bool>(), "a throwing handler is a tool error");
    test_support::expect_eq(result["structuredContent"]["error"]["code"].get<std::string>(),
        std::string {"INTERNAL_ERROR"},
        "with INTERNAL_ERROR");
}

} // namespace

auto main() -> int {
    test_get_capabilities();
    test_default_settings_are_not_written();
    test_probe_video();
    test_misnamed_argument_is_corrected();
    test_home_relative_path_hint();
    test_generate_chapters();
    test_validate_chapters();
    test_read_chapter_file();
    test_read_chapter_file_changes_nothing();
    test_null_arguments_are_omitted_ones();
    test_save_chapter_file();
    test_save_chapter_file_touches_only_its_target();
    test_plan_export_paths_and_settings();
    test_plan_export_explicit_directory_and_embedded();
    test_plan_export_collisions();
    test_plan_export_argument_errors();
    test_plan_export_options_and_bounds();
    test_plan_export_batch();
    test_cancelled_call_is_stopped();
    test_handler_exception_becomes_internal_error();
    return test_links::exit_code();
}
