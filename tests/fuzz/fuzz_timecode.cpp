// Timestamps as people type them. The first byte picks the frame rate for the frame form.

#include "core/timecode.hpp"
#include "fuzz_support.hpp"

#include <array>

using namespace vidchopper;

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* const data, const size_t size) -> int {
    if (size == 0) {
        return 0;
    }
    constexpr auto rates = std::to_array<FrameRate>({{24000, 1001}, {25, 1}, {30000, 1001}, {60, 1}, {1, 1}, {0, 1}});
    const FrameRate rate = rates[data[0] % rates.size()];
    const std::string text = fuzz_support::text_of(data + 1, size - 1);
    if (const std::optional<u64> parsed = parse_millisecond_timecode(text); parsed.has_value()) {
        fuzz_support::require(parse_millisecond_timecode(format_millisecond_timecode(*parsed)) == parsed,
            "a millisecond timestamp survives being written and read again");
    }
    if (const std::optional<u64> parsed = parse_frame_timecode(text, rate); parsed.has_value()) {
        const std::string written = format_frame_timecode(*parsed, rate);
        const std::optional<u64> again = parse_frame_timecode(written, rate);
        fuzz_support::require(again.has_value(), "a written frame timestamp can be read");
        fuzz_support::require(
            format_frame_timecode(*again, rate) == written, "a frame timestamp is stable once written");
    }
    return 0;
}
