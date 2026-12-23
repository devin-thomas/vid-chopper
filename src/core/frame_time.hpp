#pragma once

#include "core/models.hpp"

namespace vidchopper {

// Chapter times are whole milliseconds, and most frames start between two of them. A frame's time is rounded down, so
// it is after the previous frame and not after the frame itself: FFmpeg, asked for the first frame at or after that
// time, returns exactly this frame. Rounding to the nearest millisecond would skip to the next one half of the time.
[[nodiscard]] auto frame_start_ms(u64 frame, const FrameRate& frame_rate) -> u64;

// The first frame at or after a time: the first frame of a clip that starts there. The frame before it is the last
// frame of a clip that ends there.
[[nodiscard]] auto frame_at_or_after(u64 milliseconds, const FrameRate& frame_rate) -> u64;

// The frame rate to step by. A source without a usable rate steps by 40 ms.
[[nodiscard]] auto stepping_frame_rate(const FrameRate& frame_rate) -> FrameRate;

} // namespace vidchopper
