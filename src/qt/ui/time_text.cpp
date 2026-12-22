#include "qt/ui/time_text.hpp"

#include "core/timecode.hpp"
#include "qt/path_utils.hpp"

namespace vidchopper {

auto TimeText::format(const u64 milliseconds) const -> QString {
    return utf8_to_qstring(mode == TimestampDisplayMode::Frames ? format_frame_timecode(milliseconds, frame_rate)
                                                                : format_short_timecode(milliseconds));
}

auto TimeText::parse(const QString& text) const -> std::optional<u64> {
    if (mode == TimestampDisplayMode::Frames) {
        return parse_frame_timecode(qstring_to_utf8(text), frame_rate);
    }
    // "31.5" is 31.5 seconds.
    const QString trimmed = text.trimmed();
    return parse_millisecond_timecode(qstring_to_utf8(trimmed.contains(':') ? trimmed : "0:" + trimmed));
}

auto TimeText::widest(const u64 duration_ms) const -> QString {
    auto text = format(duration_ms);
    for (QChar& character : text) {
        if (character.isDigit()) {
            character = '8';
        }
    }
    return text;
}

auto rough_time(const u64 milliseconds) -> QString {
    const QString text = utf8_to_qstring(format_short_timecode(milliseconds));
    return text.left(text.lastIndexOf('.'));
}

} // namespace vidchopper
