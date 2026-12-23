#pragma once

#include "core/models.hpp"

#include <QString>

#include <optional>

namespace vidchopper {

// How times are written and read in the window: 0:31.548, or 00:00:31:33 when the person works in frames.
struct TimeText {
    TimestampDisplayMode mode {TimestampDisplayMode::Milliseconds};
    FrameRate frame_rate;

    [[nodiscard]] auto format(u64 milliseconds) const -> QString;
    [[nodiscard]] auto parse(const QString& text) const -> std::optional<u64>;
    // The widest time this video needs, for sizing a field.
    [[nodiscard]] auto widest(u64 duration_ms) const -> QString;
};

// Hours, minutes and seconds without a fraction, for lengths that are only read: 2:12, 3:09:51.
[[nodiscard]] auto rough_time(u64 milliseconds) -> QString;

} // namespace vidchopper
