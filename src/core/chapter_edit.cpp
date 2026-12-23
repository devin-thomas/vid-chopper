#include "core/chapter_edit.hpp"

#include "core/string_utils.hpp"
#include "core/timecode.hpp"

#include <algorithm>
#include <cstddef>
#include <format>

namespace vidchopper {

namespace {

[[nodiscard]] auto edge_time(const ChapterSegment& chapter, const ChapterEdge edge) -> u64 {
    return edge == ChapterEdge::Start ? chapter.start_ms : chapter.end_ms;
}

[[nodiscard]] auto neighbour_index(
    const std::vector<ChapterSegment>& chapters, const size_t index, const ChapterEdge edge) -> std::optional<size_t> {
    if (index >= chapters.size()) {
        return std::nullopt;
    }
    if (edge == ChapterEdge::Start) {
        return index > 0 ? std::optional<size_t> {index - 1} : std::nullopt;
    }
    return index + 1 < chapters.size() ? std::optional<size_t> {index + 1} : std::nullopt;
}

[[nodiscard]] auto opposite(const ChapterEdge edge) -> ChapterEdge {
    return edge == ChapterEdge::Start ? ChapterEdge::End : ChapterEdge::Start;
}

[[nodiscard]] auto second_half_name(
    const std::vector<ChapterSegment>& chapters, const std::string& name) -> std::string {
    for (auto number = u32 {2};; ++number) {
        const std::string candidate = std::format("{} {}", name, number);
        const bool taken = std::ranges::any_of(
            chapters, [&candidate](const ChapterSegment& chapter) -> bool { return chapter.name == candidate; });
        if (!taken) {
            return candidate;
        }
    }
}

} // namespace

auto edge_is_shared(const std::vector<ChapterSegment>& chapters, const size_t index, const ChapterEdge edge) -> bool {
    const std::optional<size_t> neighbour = neighbour_index(chapters, index, edge);
    return neighbour.has_value() && edge_time(chapters[*neighbour], opposite(edge)) == edge_time(chapters[index], edge);
}

auto edge_limits(const std::vector<ChapterSegment>& chapters,
    const size_t index,
    const ChapterEdge edge,
    const u64 duration_ms,
    const u64 minimum_length_ms) -> EdgeLimits {
    if (index >= chapters.size()) {
        return {};
    }
    const ChapterSegment& chapter = chapters[index];
    const std::optional<size_t> neighbour = neighbour_index(chapters, index, edge);
    const bool shared = edge_is_shared(chapters, index, edge);

    auto limits = EdgeLimits {.minimum_ms = 0, .maximum_ms = duration_ms};
    if (edge == ChapterEdge::Start) {
        limits.maximum_ms = chapter.end_ms > minimum_length_ms ? chapter.end_ms - minimum_length_ms : 0;
        if (neighbour.has_value()) {
            const ChapterSegment& before = chapters[*neighbour];
            limits.minimum_ms = shared ? before.start_ms + minimum_length_ms : before.end_ms;
        }
    } else {
        limits.minimum_ms = chapter.start_ms + minimum_length_ms;
        if (neighbour.has_value()) {
            const ChapterSegment& after = chapters[*neighbour];
            const u64 room = after.end_ms > minimum_length_ms ? after.end_ms - minimum_length_ms : 0;
            limits.maximum_ms = shared ? room : after.start_ms;
        }
    }
    // A chapter that is already too short has no room at all: keep the range valid and let it stay where it is.
    if (limits.maximum_ms < limits.minimum_ms) {
        const u64 current = edge_time(chapter, edge);
        return EdgeLimits {.minimum_ms = current, .maximum_ms = current};
    }
    return limits;
}

auto move_edge(
    std::vector<ChapterSegment>& chapters, const size_t index, const ChapterEdge edge, const u64 milliseconds) -> void {
    if (index >= chapters.size()) {
        return;
    }
    const std::optional<size_t> neighbour = neighbour_index(chapters, index, edge);
    const bool shared = edge_is_shared(chapters, index, edge);
    const auto assign = [milliseconds](ChapterSegment& chapter, const ChapterEdge side) -> void {
        (side == ChapterEdge::Start ? chapter.start_ms : chapter.end_ms) = milliseconds;
    };
    assign(chapters[index], edge);
    if (neighbour.has_value() && shared) {
        assign(chapters[*neighbour], opposite(edge));
    }
}

auto split_chapter(std::vector<ChapterSegment>& chapters,
    const u64 milliseconds,
    const u64 minimum_length_ms) -> std::optional<size_t> {
    const auto found = std::ranges::find_if(chapters, [milliseconds](const ChapterSegment& chapter) -> bool {
        return milliseconds > chapter.start_ms && milliseconds < chapter.end_ms;
    });
    if (found == chapters.end() || milliseconds - found->start_ms < minimum_length_ms
        || found->end_ms - milliseconds < minimum_length_ms) {
        return std::nullopt;
    }

    auto second = ChapterSegment {
        .name = second_half_name(chapters, found->name),
        .start_ms = milliseconds,
        .end_ms = found->end_ms,
    };
    found->end_ms = milliseconds;
    const auto inserted = chapters.insert(found + 1, std::move(second));
    return static_cast<size_t>(inserted - chapters.begin());
}

auto find_chapter_problems(const std::vector<ChapterSegment>& chapters,
    const u64 duration_ms,
    const ExportSettings& settings) -> std::vector<ChapterProblem> {
    auto problems = std::vector<ChapterProblem> {};
    const u64 minimum_length_ms = u64 {settings.min_chapter_seconds} * 1000;

    if (chapters.empty()) {
        problems.push_back(ChapterProblem {.message = "Add at least one chapter."});
        return problems;
    }

    for (auto index = size_t {0}; index < chapters.size(); ++index) {
        const ChapterSegment& chapter = chapters[index];
        const auto add = [&problems, index](const ChapterField field, std::string message) -> void {
            problems.push_back(ChapterProblem {.chapter_index = index, .field = field, .message = std::move(message)});
        };

        if (index >= settings.max_chapters) {
            add(ChapterField::Name, std::format("A video can have {} chapters at most.", settings.max_chapters));
        } else if (trim_copy(chapter.name).empty()) {
            add(ChapterField::Name, "Give this chapter a name. The clip is named after it.");
        } else if (chapter.end_ms <= chapter.start_ms) {
            add(ChapterField::End,
                std::format("This chapter ends before it starts. Choose an end after {}.",
                    format_short_timecode(chapter.start_ms)));
        } else if (index > 0 && chapter.start_ms < chapters[index - 1].end_ms) {
            add(ChapterField::Start,
                std::format("This chapter starts before the one above it ends, at {}.",
                    format_short_timecode(chapters[index - 1].end_ms)));
        } else if (chapter.end_ms > duration_ms) {
            add(ChapterField::End,
                std::format("The video ends at {}. Choose an earlier end.", format_short_timecode(duration_ms)));
        } else if (chapter.end_ms - chapter.start_ms < minimum_length_ms) {
            add(ChapterField::End,
                std::format("Chapters must last at least {} second{}.",
                    settings.min_chapter_seconds,
                    settings.min_chapter_seconds == 1 ? "" : "s"));
        }
    }
    return problems;
}

} // namespace vidchopper
