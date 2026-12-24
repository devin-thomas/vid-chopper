#include "qt/services/chapter_document.hpp"
#include "test_support.hpp"

#include <QCoreApplication>
#include <QSignalSpy>

using namespace vidchopper;

namespace {

constexpr auto rate = FrameRate {.numerator = 30, .denominator = 1};

auto fill(ChapterDocument& document) -> void {
    document.open(
        {
            ChapterSegment {.name = "One", .start_ms = 0, .end_ms = 20000},
            ChapterSegment {.name = "Two", .start_ms = 20000, .end_ms = 40000, .output_name = "second"},
            ChapterSegment {.name = "Three", .start_ms = 40000, .end_ms = 60000},
        },
        60000,
        rate);
}

// Undoes and redoes to count the steps, and leaves the document as it was.
[[nodiscard]] auto step_count(ChapterDocument& document) -> int {
    auto steps = 0;
    while (document.history().can_undo()) {
        document.undo();
        ++steps;
    }
    for (auto step = 0; step < steps; ++step) {
        document.redo();
    }
    return steps;
}

auto test_dragging_is_one_undo_step() -> void {
    ChapterDocument document;
    fill(document);
    const auto original = document.chapters();
    const int drag = document.next_gesture();
    for (const u64 time : {u64 {21000}, u64 {24000}, u64 {29000}}) {
        document.move_cut(1, ChapterEdge::Start, time, drag);
    }
    test_support::expect_eq(document.chapters()[0].end_ms, u64 {29000}, "both sides of the cut follow the drag");
    test_support::expect_eq(step_count(document), 1, "a drag is one step");
    document.undo();
    test_support::expect_true(document.chapters() == original, "undoing it goes back to where it began");

    document.move_cut(1, ChapterEdge::Start, 21000, document.next_gesture());
    document.move_cut(1, ChapterEdge::Start, 22000, document.next_gesture());
    test_support::expect_eq(step_count(document), 2, "two drags are two steps");
    document.move_cut(1, ChapterEdge::Start, 100, document.next_gesture());
    test_support::expect_eq(document.chapters()[1].start_ms, u64 {1000}, "a drag leaves the shorter chapter a second");
}

auto test_typed_times_are_taken_as_typed() -> void {
    ChapterDocument document;
    fill(document);
    document.set_edge(1, ChapterEdge::End, 15000);
    test_support::expect_eq(document.chapters()[1].end_ms, u64 {15000}, "a wrong time stays, to be explained");
    document.undo();
    test_support::expect_eq(document.chapters()[1].end_ms, u64 {40000}, "and can be undone");
}

auto test_selection_follows_edits() -> void {
    ChapterDocument document;
    fill(document);
    auto selections = QSignalSpy {&document, &ChapterDocument::selection_changed};
    test_support::expect_eq(document.selected(), 0, "a video opens on its first chapter");
    document.select(2);
    test_support::expect_true(document.remove(2), "a chapter can be removed");
    test_support::expect_eq(document.selected(), 1, "the one before the removed last chapter is chosen");
    document.undo();
    test_support::expect_eq(document.selected(), 2, "undo brings back the chapter and the choice");
    test_support::expect_true(document.split_at(50000), "a chapter can be split");
    test_support::expect_eq(document.selected(), 3, "the new half is chosen");
    test_support::expect_eq(selections.count(), 4, "each move of the choice is told once");
    document.select(99);
    test_support::expect_eq(document.selected(), 3, "a chapter that does not exist can't be chosen");
}

auto test_limits() -> void {
    ChapterDocument document;
    document.open({ChapterSegment {.name = "Only", .start_ms = 0, .end_ms = 1500}}, 1500, rate);
    test_support::expect_true(!document.remove(0), "the last chapter stays");
    test_support::expect_true(!document.split_at(750), "halves under a second are refused");
    test_support::expect_eq(step_count(document), 0, "a refused edit is not a step");

    fill(document);
    test_support::expect_eq(step_count(document), 0, "another video starts with no history");
    document.rename(1, "  Two  ");
    test_support::expect_eq(step_count(document), 0, "the same name is not an edit");
    document.rename(1, "Second half");
    test_support::expect_true(document.chapters()[1].output_name.empty(), "a new name also names the clip");
}

auto test_agent_edits() -> void {
    ChapterDocument document;
    fill(document);
    document.select(2);
    auto changes = QSignalSpy {&document, &ChapterDocument::changed};
    auto agent_edits = 0;
    QObject::connect(&document, &ChapterDocument::edited_by_agent, &document, [&agent_edits]() { ++agent_edits; });
    auto batch = ChapterBatch {
        .base_revision = document.history().revision(),
        .origin = {.id = "agent", .name = "Agent"},
        .label = "Rename",
        .operations = {RenameChapter {.id = document.ids()[0], .name = "Intro"}},
    };
    test_support::expect_true(document.apply(batch).status == BatchStatus::Applied, "an agent can edit");
    test_support::expect_true(changes.count() == 1 && agent_edits == 1, "the views hear about it once");
    test_support::expect_eq(document.selected(), 2, "the person keeps looking at the same chapter");
    test_support::expect_true(document.apply(batch).status == BatchStatus::Conflict, "a stale edit is refused");
    test_support::expect_true(changes.count() == 1 && agent_edits == 1, "and nothing is announced");
    batch.base_revision = document.history().revision();
    batch.operations = {RenameChapter {.id = document.ids()[1], .name = "Middle"}};
    batch.select_touched = true;
    static_cast<void>(document.apply(batch));
    test_support::expect_eq(document.selected(), 1, "unless the view follows the agent");
    document.undo();
    document.undo();
    test_support::expect_eq(document.chapters()[0].name, std::string {"One"}, "the person can undo both");
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    auto application = QCoreApplication {argc, argv};
    test_dragging_is_one_undo_step();
    test_typed_times_are_taken_as_typed();
    test_selection_follows_edits();
    test_limits();
    test_agent_edits();
    static_cast<void>(application);
    return 0;
}
