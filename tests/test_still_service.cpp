#include "core/path_utils.hpp"
#include "services/still_service.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace vidchopper;

namespace {

[[nodiscard]] auto fake_bmp(const char fill, const size_t size) -> std::string {
    auto picture = std::string(size, fill);
    picture[0] = 'B';
    picture[1] = 'M';
    for (auto index = size_t {0}; index < 4; ++index) {
        picture[2 + index] = static_cast<char>((size >> (8 * index)) & 0xFF);
    }
    return picture;
}

[[nodiscard]] auto argument_after(const std::vector<std::string>& arguments, const std::string& name) -> std::string {
    const auto found = std::ranges::find(arguments, name);
    return found == arguments.end() || found + 1 == arguments.end() ? std::string {} : *(found + 1);
}

} // namespace

auto main() -> int {
    const std::string first = fake_bmp('a', 300);
    const std::string second = fake_bmp('b', 70000);
    const auto both = std::vector<std::string> {first, second};
    test_support::expect_true(split_bmp_stream(first + second) == both, "pictures are cut at the size they state");
    const std::string cut_short = first + second.substr(0, 5000);
    test_support::expect_eq(split_bmp_stream(cut_short).size(), size_t {1}, "a picture that is cut short is dropped");
    test_support::expect_true(split_bmp_stream("not a picture at all").empty(), "other output has no pictures");
    test_support::expect_true(split_bmp_stream({}).empty(), "nothing has no pictures");

    auto seen = ProcessRequest {};
    auto reply = ProcessResult {.state = ProcessExitState::Success, .standard_output = first + second};
    auto service = StillService {Path {"ffmpeg"}, [&seen, &reply](const ProcessRequest& request) -> ProcessResult {
                                     seen = request;
                                     return reply;
                                 }};
    const auto request = StillRequest {.source_path = Path {"clip.mp4"}, .start_ms = 31548, .count = 2};
    const StillResult read = service.read(request);
    test_support::expect_true(read.ok() && read.pictures == both, "the pictures come back in order");
    test_support::expect_eq(argument_after(seen.arguments, "-ss"), std::string {"00:00:31.548"}, "from the start time");
    test_support::expect_eq(argument_after(seen.arguments, "-frames:v"), std::string {"2"}, "as many as asked for");
    test_support::expect_eq(argument_after(seen.arguments, "-fps_mode"), std::string {"passthrough"}, "one per frame");
    test_support::expect_true(std::ranges::find(seen.arguments, "-ss") < std::ranges::find(seen.arguments, "-i"),
        "seeking before the input, so a cut three hours in is as quick as one at the start");

    reply = ProcessResult {.state = ProcessExitState::NonzeroExit, .exit_code = 1, .standard_error = "broken file"};
    test_support::expect_true(!service.read(request).ok(), "a failed run is a failure");
    reply = ProcessResult {.state = ProcessExitState::Success};
    test_support::expect_eq(service.read(request).error_message,
        std::string {"FFmpeg found no picture at this time."},
        "a run without pictures says so");
    return 0;
}
