#include "request/chapter_config.hpp"
#include "test_support.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

using namespace vidchopper;

namespace {

[[nodiscard]] auto read_text(const Path& path) -> std::string {
    auto stream = std::ifstream {path, std::ios::binary};
    test_support::expect_true(stream.is_open(), "the fixture should be readable");
    auto buffer = std::ostringstream {};
    buffer << stream.rdbuf();
    return buffer.str();
}

[[nodiscard]] auto contains(const std::string& text, const std::string_view needle) -> bool {
    return text.find(needle) != std::string::npos;
}

[[nodiscard]] auto parse_json_text(
    const std::string_view text, const u64 duration_ms = 10000) -> ChapterConfigLoadResult {
    return parse_chapter_config(text, ChapterFileFormat::Json, "inline chapters", duration_ms, ExportSettings {});
}

auto expect_rejected(
    const ChapterConfigLoadResult& result, const RequestErrorCode code, const std::string_view detail) -> void {
    test_support::expect_true(!result.ok(), "the document should be rejected");
    test_support::expect_true(!result.diagnostics.entries.empty(), "a rejection should carry diagnostics");
    test_support::expect_eq(
        result.diagnostics.entries.front().code, code, "the first diagnostic should carry its code");
    test_support::expect_true(contains(result.error_message, detail), "the message should name the problem");
    test_support::expect_true(result.error_message.starts_with("inline chapters: "), "the origin should lead");
    test_support::expect_eq(
        result.diagnostics.entries.front().message, result.error_message, "the legacy message is the first diagnostic");
}

} // namespace

auto main() -> int {
    const Path fixture_path =
        Path {__FILE__}.parent_path() / "fixtures" / "chapterbuilder" / "tns-2xko-36-chapters.json";
    const std::string fixture_text = read_text(fixture_path);
    const auto fixture_duration_ms = u64 {11391756};

    const ChapterConfigLoadResult from_file = load_chapter_config(fixture_path, fixture_duration_ms, ExportSettings {});
    const ChapterConfigLoadResult from_memory =
        parse_chapter_config(fixture_text, ChapterFileFormat::Json, "fixture", fixture_duration_ms, ExportSettings {});
    test_support::expect_true(from_file.ok(), "the ChapterBuilder fixture should load from a path");
    test_support::expect_true(from_memory.ok(), "the ChapterBuilder fixture should parse from memory");
    test_support::expect_true(from_file.config == from_memory.config, "memory and path parsing should agree");
    const auto fixture_chapters = size_t {16};
    test_support::expect_eq(from_memory.config.chapters.size(), fixture_chapters, "fixture chapter count");
    const auto digest_length = size_t {16};
    test_support::expect_eq(from_memory.document_digest.size(), digest_length, "the digest is 16 hex characters");
    test_support::expect_eq(from_file.document_digest, from_memory.document_digest, "same text, same digest");

    const auto yaml_text = std::string_view {
        "version: 1\nencoder:\n  crf: 20\nchapters:\n  - name: Opening\n    start: 0\n    end: 2000\n"};
    const auto json_text =
        std::string_view {R"({"version":1,"encoder":{"crf":20},"chapters":[{"name":"Opening","start":0,"end":2000}]})"};
    const ChapterConfigLoadResult yaml =
        parse_chapter_config(yaml_text, ChapterFileFormat::Yaml, "inline chapters", 5000, ExportSettings {});
    const ChapterConfigLoadResult json = parse_json_text(json_text, 5000);
    test_support::expect_true(yaml.ok() && json.ok(), "equivalent YAML and JSON should both parse");
    test_support::expect_true(yaml.config == json.config, "equivalent YAML and JSON should agree");
    test_support::expect_true(yaml.document_digest != json.document_digest, "different text, different digest");
    test_support::expect_eq(json.config.settings.x264_crf, u8 {20}, "ChapterFile encoder values apply");

    expect_rejected(parse_json_text(R"({"version":1,"chapters":[{"name":"A","start":0,"end":2000}],"extra":1})"),
        RequestErrorCode::InvalidChapterSource,
        "unknown top-level field 'extra'");
    expect_rejected(parse_json_text(R"({"version":2,"chapters":[{"name":"A","start":0,"end":2000}]})"),
        RequestErrorCode::InvalidChapterSource,
        "version must be 1");
    expect_rejected(parse_json_text("{not json"), RequestErrorCode::InvalidChapterSource, "malformed JSON");
    expect_rejected(parse_json_text(R"({"version":1,"chapters":[{"name":"A","start":0,"end":1e999}]})"),
        RequestErrorCode::InvalidChapterSource,
        "malformed JSON");
    const auto repeated_list = std::string_view {
        "chapters:\n  - {name: A, start: 0, end: 2000}\nchapters:\n  - {name: B, start: 2000, end: 4000}\n"};
    expect_rejected(
        parse_chapter_config(repeated_list, ChapterFileFormat::Yaml, "inline chapters", 5000, ExportSettings {}),
        RequestErrorCode::InvalidChapterSource,
        "top-level field 'chapters' appears more than once");
    expect_rejected(parse_json_text(R"({"version":1,"chapters":[{"name":"A","start":0,"end":20000}]})", 5000),
        RequestErrorCode::InvalidChapterSource,
        "exceeds the source duration");
    expect_rejected(parse_json_text(R"({"version":1,"chapters":[{"name":"A","start":0,"end":500}]})"),
        RequestErrorCode::InvalidChapterSource,
        "at least one second");
    expect_rejected(
        parse_json_text(
            R"({"version":1,"output":{"folder":"../escape"},"chapters":[{"name":"A","start":0,"end":2000}]})"),
        RequestErrorCode::InvalidSettings,
        "output.folder");

    auto too_many = std::string {R"({"version":1,"chapters":[)"};
    for (auto index = 0; index < 256; ++index) {
        too_many += index == 0 ? "" : ",";
        too_many += R"({"name":"C","start":0,"end":2000})";
    }
    too_many += "]}";
    const ChapterConfigLoadResult count = parse_json_text(too_many, 600000);
    test_support::expect_true(!count.ok(), "more than 255 chapters should be rejected");
    test_support::expect_true(contains(count.error_message, "255 chapter limit"), "the count limit should be named");

    auto many_issues = std::string {R"({"version":1,"chapters":[)"};
    for (auto index = 0; index < 100; ++index) {
        many_issues += index == 0 ? "" : ",";
        many_issues += R"({"name":"C","start":5,"end":5})";
    }
    many_issues += "]}";
    const auto small_bounds = DiagnosticBounds {.max_entries = 5, .max_message_bytes = 64};
    const ChapterConfigLoadResult bounded = parse_chapter_config(
        many_issues, ChapterFileFormat::Json, "inline chapters", 600000, ExportSettings {}, small_bounds);
    test_support::expect_true(!bounded.ok(), "invalid chapters should be rejected");
    test_support::expect_eq(bounded.diagnostics.entries.size(), small_bounds.max_entries, "diagnostics are bounded");
    test_support::expect_true(bounded.diagnostics.omitted_count > 0, "omitted diagnostics are counted");
    test_support::expect_true(bounded.diagnostics.entries.front().chapter_index.has_value(), "chapter index is kept");
    for (const RequestDiagnostic& entry : bounded.diagnostics.entries) {
        test_support::expect_true(entry.message.size() <= small_bounds.max_message_bytes, "messages are bounded");
    }
    const std::string& first_message = bounded.diagnostics.entries.front().message;
    test_support::expect_true(
        bounded.error_message.size() > small_bounds.max_message_bytes, "the legacy message is whole");
    test_support::expect_true(bounded.error_message.ends_with("start time."), "the legacy message is not cut");
    test_support::expect_true(first_message.ends_with("..."), "a bounded diagnostic message shows its cut");
    return 0;
}
