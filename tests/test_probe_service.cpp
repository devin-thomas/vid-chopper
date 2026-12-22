#include "core/path_utils.hpp"
#include "services/probe_service.hpp"
#include "test_support.hpp"

#include <clocale>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>

using namespace vidchopper;

namespace {

[[nodiscard]] auto fixture_text() -> std::string {
    const Path fixture = Path {__FILE__}.parent_path() / "dummy" / "mock_data" / "mock_ffprobe_embedded_chapters.json";
    auto stream = std::ifstream {fixture};
    auto output = std::ostringstream {};
    output << stream.rdbuf();
    return output.str();
}

[[nodiscard]] auto failed(ProcessExitState state, std::string error) -> ProcessResult {
    return ProcessResult {.state = state, .standard_error = std::move(error)};
}

[[nodiscard]] auto contains(const std::string_view text, const std::string_view needle) -> bool {
    return text.find(needle) != std::string_view::npos;
}

[[nodiscard]] auto oversized_stream_output() -> std::string {
    auto output = std::string {R"({"format":{"duration":"1"},"streams":[)"};
    for (auto index = size_t {0}; index <= maximum_probe_streams; ++index) {
        if (index != 0) {
            output += ',';
        }
        output += index == 0 ? R"({"index":0,"codec_type":"video","codec_name":"h264","avg_frame_rate":"30/1"})"
                             : R"({"index":1,"codec_type":"audio","codec_name":"aac"})";
    }
    output += "]}";
    return output;
}

} // namespace

auto main() -> int {
    const Path fixture_root = std::filesystem::temp_directory_path() / path_from_utf8("vidchopper probe fixtures");
    const Path executable = fixture_root / path_from_utf8("tool dir/ffprobe fixture");
    const Path source = fixture_root / path_from_utf8("match clips/源 视频 🎬.mkv");
    const auto success_process = ProcessResult {
        .state = ProcessExitState::Success,
        .standard_output = fixture_text(),
    };
    const ProbeResult valid = parse_probe_output(executable, source, success_process);
    test_support::expect_true(valid.ok(), "valid ffprobe fixture should parse");
    test_support::expect_eq(valid.metadata.duration_ms, u64 {180000}, "duration should parse in milliseconds");
    test_support::expect_eq(valid.metadata.frame_rate,
        FrameRate {.numerator = 30000, .denominator = 1001},
        "average frame rate should parse as a rational");
    test_support::expect_eq(valid.metadata.source_path, source, "source path identity should be preserved");
    test_support::expect_eq(valid.metadata.source_extension, std::string {".mkv"}, "extension should be normalized");
    test_support::expect_eq(valid.metadata.streams.size(), size_t {2}, "ordered stream metadata should parse");
    test_support::expect_eq(valid.metadata.streams[0],
        StreamMetadata {.index = 0, .codec_type = "video", .codec_name = "h264"},
        "video stream identity should be preserved");
    test_support::expect_eq(valid.metadata.streams[1],
        StreamMetadata {.index = 1, .codec_type = "audio", .codec_name = "aac"},
        "audio stream identity should be preserved");
    test_support::expect_eq(valid.metadata.embedded_chapters.size(), size_t {3}, "ordered chapters should parse");
    test_support::expect_eq(
        valid.metadata.embedded_chapters[1].name, std::string {"Main Segment"}, "chapter order should be preserved");

    const auto malformed = ProcessResult {.state = ProcessExitState::Success, .standard_output = "{"};
    test_support::expect_true(
        !parse_probe_output(executable, source, malformed).ok(), "malformed JSON should be rejected");

    const auto missing_fields =
        ProcessResult {.state = ProcessExitState::Success, .standard_output = R"({"format":{}})"};
    test_support::expect_true(
        !parse_probe_output(executable, source, missing_fields).ok(), "missing required fields should be rejected");

    const auto unknown_frame_rate = ProcessResult {
        .state = ProcessExitState::Success,
        .standard_output = R"({"format":{"duration":"1"},"streams":[{"codec_type":"video","avg_frame_rate":"0/0"}]})",
    };
    const ProbeResult unknown_rate = parse_probe_output(executable, source, unknown_frame_rate);
    test_support::expect_true(unknown_rate.ok(), "a valid duration should not require a known frame rate");
    test_support::expect_eq(
        unknown_rate.metadata.duration_ms, u64 {1000}, "duration should survive an unknown frame rate");
    test_support::expect_eq(
        unknown_rate.metadata.frame_rate, FrameRate {}, "an unknown frame rate should use the empty value");

    const auto with_dimensions = ProcessResult {
        .state = ProcessExitState::Success,
        .standard_output = R"({"format":{"duration":"1"},"streams":[)"
                           R"({"index":0,"codec_type":"video","codec_name":"h264","width":1920,"height":1080},)"
                           R"({"index":1,"codec_type":"video","codec_name":"h264","width":-5,"height":"tall"},)"
                           R"({"index":2,"codec_type":"audio","codec_name":"aac"}]})",
    };
    const ProbeResult dimensions = parse_probe_output(executable, source, with_dimensions);
    test_support::expect_true(dimensions.ok(), "stream dimensions should not make a probe fail");
    test_support::expect_eq(dimensions.metadata.streams[0].width, u32 {1920}, "video width should parse");
    test_support::expect_eq(dimensions.metadata.streams[0].height, u32 {1080}, "video height should parse");
    test_support::expect_eq(dimensions.metadata.streams[1].width, u32 {0}, "a negative width should be ignored");
    test_support::expect_eq(dimensions.metadata.streams[1].height, u32 {0}, "a non-numeric height should be ignored");
    test_support::expect_eq(dimensions.metadata.streams[2].width, u32 {0}, "audio streams have no dimensions");

    const auto with_duration = [](const std::string_view duration) -> ProcessResult {
        return ProcessResult {
            .state = ProcessExitState::Success,
            .standard_output = std::format(R"({{"format":{{"duration":{}}},"streams":[]}})", duration),
        };
    };
    for (const std::string_view unusable : {"1e999", "1e300", "\"1e300\"", "\"nan\"", "\"inf\"", "\"12.5x\"", "\"\""}) {
        test_support::expect_true(!parse_probe_output(executable, source, with_duration(unusable)).ok(),
            "a duration no file can have should be refused, not converted");
    }
    // Qt applies the user's locale to the whole process on Linux and macOS, and many use a decimal comma.
    for (const char* const locale : {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8"}) {
        if (std::setlocale(LC_ALL, locale) != nullptr) {
            break;
        }
    }
    const ProbeResult decimal_comma = parse_probe_output(executable, source, with_duration("\"12.345000\""));
    static_cast<void>(std::setlocale(LC_ALL, "C"));
    test_support::expect_true(decimal_comma.ok(), "ffprobe's decimal point should parse in every locale");
    test_support::expect_eq(decimal_comma.metadata.duration_ms, u64 {12345}, "the duration keeps its milliseconds");

    const auto with_markers = ProcessResult {
        .state = ProcessExitState::Success,
        .standard_output = R"({"format":{"duration":"9"},"streams":[],"chapters":[)"
                           R"({"start_time":"0","end_time":"4","tags":{"title":""}},)"
                           R"({"start_time":"4","end_time":"4","tags":{"title":"Marker"}},)"
                           R"({"start_time":"4","end_time":"9","tags":{"title":"End"}}]})",
    };
    const ProbeResult markers = parse_probe_output(executable, source, with_markers);
    test_support::expect_true(markers.ok(), "a chapter with no length should not make the video unreadable");
    test_support::expect_eq(markers.metadata.embedded_chapters,
        std::vector<ChapterSegment> {
            {.name = "Chapter 1", .start_ms = 0, .end_ms = 4000}, {.name = "End", .start_ms = 4000, .end_ms = 9000}},
        "an untitled chapter should get a name and a marker should be left out");

    const auto oversized =
        ProcessResult {.state = ProcessExitState::Success, .standard_output = oversized_stream_output()};
    test_support::expect_true(
        !parse_probe_output(executable, source, oversized).ok(), "unbounded stream metadata should be rejected");

    for (const ProcessExitState state : {ProcessExitState::FailedStart,
             ProcessExitState::TimedOut,
             ProcessExitState::Crashed,
             ProcessExitState::NonzeroExit,
             ProcessExitState::Cancelled}) {
        const ProbeResult failure = parse_probe_output(executable, source, failed(state, "bounded stderr"));
        test_support::expect_true(!failure.ok(), "process failure should reject probing");
        test_support::expect_true(contains(failure.error_message, path_to_utf8(executable)),
            "probe error should include the executable path");
        test_support::expect_true(
            contains(failure.error_message, path_to_utf8(source)), "probe error should include the source path");
        test_support::expect_true(contains(failure.error_message, process_exit_state_name(state)),
            "probe error should identify the exit state");
        test_support::expect_true(
            contains(failure.error_message, "bounded stderr"), "probe error should include bounded stderr context");
    }

    auto observed_request = ProcessRequest {};
    const auto fake = [&observed_request, success_process](const ProcessRequest& request) -> ProcessResult {
        observed_request = request;
        return success_process;
    };
    auto stop_source = std::stop_source {};
    const ProbeResult injected = ProbeService {fake}.probe(executable, source, stop_source.get_token());
    test_support::expect_true(injected.ok(), "injected process executor should support deterministic probing");
    test_support::expect_eq(observed_request.executable, executable, "probe should preserve the executable path");
    test_support::expect_eq(
        observed_request.arguments.back(), path_to_utf8(source), "probe should preserve the source path");
    test_support::expect_true(
        observed_request.stop_token.stop_possible(), "probe should forward cancellation to the runner");

    const Path unicode_source = fixture_root / path_from_utf8("match clips/视频 source 🎬.mkv");
    const Path unicode_executable = fixture_root / path_from_utf8("tool dir/ffprobe 工具");
    const ProbeResult unicode = ProbeService {fake}.probe(unicode_executable, unicode_source);
    test_support::expect_true(unicode.ok(), "probing should accept a native Unicode source path");
    test_support::expect_eq(observed_request.executable,
        unicode_executable,
        "the process request should preserve a native executable path");
    test_support::expect_eq(observed_request.arguments.back(),
        path_to_utf8(unicode_source),
        "the process request should preserve a native Unicode source path as UTF-8");

    return 0;
}
