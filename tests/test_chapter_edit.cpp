#include "core/chapter_edit.hpp"
#include "core/chapter_plan.hpp"
#include "core/timecode.hpp"
#include "test_support.hpp"

#include <string>
#include <vector>

using namespace vidchopper;

namespace {

constexpr auto duration_ms = u64 {60000};
constexpr auto second_ms = u64 {1000};

[[nodiscard]] auto three_chapters() -> std::vector<ChapterSegment> {
    return {
        ChapterSegment {.name = "One", .start_ms = 0, .end_ms = 20000},
        ChapterSegment {.name = "Two", .start_ms = 20000, .end_ms = 40000},
        ChapterSegment {.name = "Three", .start_ms = 45000, .end_ms = 60000},
    };
}

auto test_edges() -> void {
    auto chapters = three_chapters();
    test_support::expect_true(edge_is_shared(chapters, 1, ChapterEdge::Start), "one and two meet in one cut");
    test_support::expect_true(edge_is_shared(chapters, 0, ChapterEdge::End), "from either side");
    test_support::expect_true(!edge_is_shared(chapters, 1, ChapterEdge::End), "two and three have a gap");
    test_support::expect_true(!edge_is_shared(chapters, 0, ChapterEdge::Start), "nothing is before the first");
    test_support::expect_true(!edge_is_shared(chapters, 9, ChapterEdge::Start), "an index outside is not shared");

    const auto shared_limits = EdgeLimits {.minimum_ms = 1000, .maximum_ms = 39000};
    test_support::expect_true(edge_limits(chapters, 1, ChapterEdge::Start, duration_ms, second_ms) == shared_limits,
        "a shared cut leaves both chapters a second");
    const auto gap_limits = EdgeLimits {.minimum_ms = 21000, .maximum_ms = 45000};
    test_support::expect_true(edge_limits(chapters, 1, ChapterEdge::End, duration_ms, second_ms) == gap_limits,
        "an edge beside a gap stops at the next chapter");
    const auto last_limits = EdgeLimits {.minimum_ms = 46000, .maximum_ms = duration_ms};
    test_support::expect_true(edge_limits(chapters, 2, ChapterEdge::End, duration_ms, second_ms) == last_limits,
        "the last end stops at the end of the video");

    move_edge(chapters, 1, ChapterEdge::Start, 25000);
    test_support::expect_eq(chapters[0].end_ms, u64 {25000}, "a shared cut moves the end of the chapter before it");
    move_edge(chapters, 1, ChapterEdge::End, 42000);
    test_support::expect_eq(chapters[2].start_ms, u64 {45000}, "an edge beside a gap moves alone");
}

auto test_split() -> void {
    auto chapters = three_chapters();
    const std::optional<size_t> added = split_chapter(chapters, 30000, second_ms);
    test_support::expect_true(added == size_t {2}, "the second half follows the first");
    test_support::expect_eq(chapters[2].name, std::string {"Two 2"}, "it is named after the chapter it came from");
    test_support::expect_eq(chapters[1].end_ms, u64 {30000}, "the first half ends at the cut");
    test_support::expect_eq(chapters[2].end_ms, u64 {40000}, "the second half keeps the old end");

    static_cast<void>(split_chapter(chapters, 25000, second_ms));
    test_support::expect_eq(chapters[2].name, std::string {"Two 3"}, "a second split does not repeat the name");

    const auto before = chapters;
    test_support::expect_true(!split_chapter(chapters, 20500, second_ms).has_value(), "half a second is too short");
    test_support::expect_true(!split_chapter(chapters, 42000, second_ms).has_value(), "a gap has nothing to split");
    test_support::expect_true(!split_chapter(chapters, 20000, second_ms).has_value(), "a cut is already there");
    test_support::expect_true(chapters == before, "a refused split changes nothing");
}

auto expect_problem(const std::vector<ChapterSegment>& chapters,
    const size_t index,
    const ChapterField field,
    const std::string& message) -> void {
    const auto settings = ExportSettings {};
    const std::vector<ChapterProblem> problems = find_chapter_problems(chapters, duration_ms, settings);
    test_support::expect_true(!problems.empty(), "there is a problem: " + message);
    test_support::expect_eq(problems.front().message, message, "the problem is explained");
    test_support::expect_true(problems.front().chapter_index == index && problems.front().field == field,
        "and placed on the right field: " + message);
    test_support::expect_true(
        !validate_chapters(chapters, duration_ms, settings).ok(), "the exporter refuses it too: " + message);
}

auto test_problems() -> void {
    const auto settings = ExportSettings {};
    test_support::expect_true(
        find_chapter_problems(three_chapters(), duration_ms, settings).empty(), "good chapters have no problem");

    auto chapters = three_chapters();
    chapters[1].name = "  ";
    expect_problem(chapters, 1, ChapterField::Name, "Give this chapter a name. The clip is named after it.");
    chapters = three_chapters();
    chapters[1].end_ms = 20000;
    expect_problem(chapters, 1, ChapterField::End, "This chapter ends before it starts. Choose an end after 0:20.000.");
    chapters = three_chapters();
    chapters[1].start_ms = 15000;
    expect_problem(chapters, 1, ChapterField::Start, "This chapter starts before the one above it ends, at 0:20.000.");
    chapters = three_chapters();
    chapters[2].end_ms = 60001;
    expect_problem(chapters, 2, ChapterField::End, "The video ends at 1:00.000. Choose an earlier end.");
    chapters = three_chapters();
    chapters[1].end_ms = 20999;
    expect_problem(chapters, 1, ChapterField::End, "Chapters must last at least 1 second.");
    expect_problem({}, 0, ChapterField::Name, "Add at least one chapter.");
}

auto test_short_timecodes() -> void {
    for (const auto& [milliseconds, text] : std::vector<std::pair<u64, std::string>> {
             {0, "0:00.000"}, {31548, "0:31.548"}, {601002, "10:01.002"}, {5215000, "1:26:55.000"}}) {
        test_support::expect_eq(format_short_timecode(milliseconds), text, "a short time reads naturally");
        test_support::expect_true(parse_millisecond_timecode(text) == milliseconds, "and can be typed back: " + text);
    }
}

} // namespace

auto main() -> int {
    test_edges();
    test_split();
    test_problems();
    test_short_timecodes();
    return 0;
}
