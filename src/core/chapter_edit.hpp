#pragma once

#include "core/models.hpp"

#include <optional>
#include <string>
#include <vector>

namespace vidchopper {

enum class ChapterEdge : bool {
    Start = false,
    End = true,
};

struct EdgeLimits {
    u64 minimum_ms {0};
    u64 maximum_ms {0};

    [[nodiscard]] auto operator==(const EdgeLimits&) const -> bool = default;
};

// True when the neighbour on that side starts or ends at exactly this time, so both sides are one cut.
[[nodiscard]] auto edge_is_shared(const std::vector<ChapterSegment>& chapters, size_t index, ChapterEdge edge) -> bool;

// The times an edge can move to while this chapter, and the neighbour that shares the cut, stay at least
// `minimum_length_ms` long and in order.
[[nodiscard]] auto edge_limits(const std::vector<ChapterSegment>& chapters,
    size_t index,
    ChapterEdge edge,
    u64 duration_ms,
    u64 minimum_length_ms) -> EdgeLimits;

// Moves one edge, and the neighbour's edge with it when they are one cut. The time is taken as it is, so a typed
// mistake stays visible and find_chapter_problems() explains it.
auto move_edge(std::vector<ChapterSegment>& chapters, size_t index, ChapterEdge edge, u64 milliseconds) -> void;

// Splits the chapter that contains the time. Returns the index of the new second half, or nothing when either half
// would be shorter than `minimum_length_ms` or the time is outside every chapter.
[[nodiscard]] auto split_chapter(
    std::vector<ChapterSegment>& chapters, u64 milliseconds, u64 minimum_length_ms) -> std::optional<size_t>;

enum class ChapterField : u8 {
    Name = 0,
    Start = 1,
    End = 2,
};

struct ChapterProblem {
    size_t chapter_index {0};
    ChapterField field {ChapterField::Name};
    std::string message;

    [[nodiscard]] auto operator==(const ChapterProblem&) const -> bool = default;
};

// What stops these chapters from being exported: at most one problem per chapter, naming the field that has to change.
// Empty exactly when validate_chapters() accepts the same input.
[[nodiscard]] auto find_chapter_problems(const std::vector<ChapterSegment>& chapters,
    u64 duration_ms,
    const ExportSettings& settings) -> std::vector<ChapterProblem>;

} // namespace vidchopper
