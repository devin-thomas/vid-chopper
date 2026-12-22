#include "core/frame_time.hpp"

namespace vidchopper {

namespace {

constexpr auto fallback_frame_rate = FrameRate {.numerator = 25, .denominator = 1};

} // namespace

auto stepping_frame_rate(const FrameRate& frame_rate) -> FrameRate {
    // Above 1000 fps two frames can share a millisecond, and a step would not move.
    return frame_rate.valid() && frame_rate.as_f64() <= 1000.0 ? frame_rate : fallback_frame_rate;
}

auto frame_start_ms(const u64 frame, const FrameRate& frame_rate) -> u64 {
    const FrameRate rate = stepping_frame_rate(frame_rate);
    return (frame * 1000 * rate.denominator) / rate.numerator;
}

auto frame_at_or_after(const u64 milliseconds, const FrameRate& frame_rate) -> u64 {
    const FrameRate rate = stepping_frame_rate(frame_rate);
    const u64 divisor = u64 {1000} * rate.denominator;
    return ((milliseconds * rate.numerator) + divisor - 1) / divisor;
}

} // namespace vidchopper
