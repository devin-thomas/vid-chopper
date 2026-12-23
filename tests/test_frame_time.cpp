#include "core/frame_time.hpp"
#include "test_support.hpp"

#include <array>

using namespace vidchopper;

auto main() -> int {
    const auto ntsc = FrameRate {.numerator = 60000, .denominator = 1001};
    test_support::expect_eq(frame_start_ms(1891, ntsc), u64 {31548}, "frame 1891 starts at 31.54818 seconds");
    test_support::expect_eq(frame_at_or_after(31548, ntsc), u64 {1891}, "and that time leads back to it");
    test_support::expect_eq(frame_at_or_after(31549, ntsc), u64 {1892}, "one millisecond later is the next frame");
    test_support::expect_eq(frame_at_or_after(0, ntsc), u64 {0}, "a video starts on frame 0");

    const auto rates = std::array {
        ntsc,
        FrameRate {.numerator = 24000, .denominator = 1001},
        FrameRate {.numerator = 24, .denominator = 1},
        FrameRate {.numerator = 25, .denominator = 1},
        FrameRate {.numerator = 30, .denominator = 1},
        FrameRate {.numerator = 2997, .denominator = 50},
        FrameRate {.numerator = 240, .denominator = 1},
    };
    for (const FrameRate& rate : rates) {
        // Every frame of the first minutes, then a stretch around ten hours in.
        for (const u64 base : {u64 {0}, u64 {36000} * rate.numerator / rate.denominator}) {
            for (auto frame = base; frame < base + 20000; ++frame) {
                const u64 start = frame_start_ms(frame, rate);
                if (frame_at_or_after(start, rate) != frame) {
                    test_support::fail("a frame's time should lead back to the same frame");
                }
            }
        }
    }

    const auto fallback = FrameRate {.numerator = 25, .denominator = 1};
    test_support::expect_true(stepping_frame_rate(FrameRate {}) == fallback, "an unknown rate steps by 40 ms");
    test_support::expect_eq(frame_start_ms(2, FrameRate {}), u64 {80}, "and frame times use it");
    const auto absurd = FrameRate {.numerator = 90000, .denominator = 1};
    test_support::expect_true(stepping_frame_rate(absurd) == fallback, "a timebase reported as a rate is not used");
    return 0;
}
