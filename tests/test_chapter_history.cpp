// The shared document: unit checks, then random sessions against a second, simpler implementation.
//
//   vidchopper_test_chapter_history [--sessions N] [--seed S]
#include "core/chapter_history.hpp"
#include "test_support.hpp"

#include <array>
#include <charconv>
#include <format>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace vidchopper;

namespace {

constexpr auto duration_ms = u64 {60000};

[[nodiscard]] auto three_chapters() -> std::vector<ChapterSegment> {
    return {
        ChapterSegment {.name = "One", .start_ms = 0, .end_ms = 20000},
        ChapterSegment {.name = "Two", .start_ms = 20000, .end_ms = 40000},
        ChapterSegment {.name = "Three", .start_ms = 40000, .end_ms = 60000},
    };
}

[[nodiscard]] auto opened() -> ChapterHistory {
    auto history = ChapterHistory {};
    history.open(three_chapters(), duration_ms);
    return history;
}

const auto agent = EditOrigin {.id = "a", .name = "Agent"};
const auto other_agent = EditOrigin {.id = "b", .name = "Other"};

[[nodiscard]] auto batch(const ChapterHistory& history, std::vector<ChapterOperation> operations) -> ChapterBatch {
    return ChapterBatch {
        .base_revision = history.revision(), .origin = agent, .label = "Batch", .operations = std::move(operations)};
}

auto rename_by_person(ChapterHistory& history, const size_t index, const std::string& name) -> void {
    auto chapters = history.chapters();
    chapters[index].name = name;
    test_support::expect_true(
        history.edit("Rename", chapters, history.ids(), static_cast<int>(index)), "the person's edit applies");
}

auto test_batch_is_one_step() -> void {
    auto history = opened();
    const auto before = history.chapters();
    const auto before_ids = history.ids();
    const Revision revision = history.revision();
    const BatchResult result = history.apply(batch(history,
        {RenameChapter {.id = before_ids[0], .name = "Intro"},
            MoveChapterEdge {.id = before_ids[1], .edge = ChapterEdge::Start, .milliseconds = 25000},
            SplitChapter {.milliseconds = 50000, .name = "End"}}));
    test_support::expect_true(result.status == BatchStatus::Applied, "the batch applies");
    test_support::expect_eq(history.revision(), revision + 1, "it is one revision");
    test_support::expect_eq(history.chapters().size(), size_t {4}, "the split added a chapter");
    test_support::expect_eq(history.chapters()[0].end_ms, u64 {25000}, "a shared cut moves both sides");
    test_support::expect_eq(history.chapters()[3].name, std::string {"End"}, "the second half has the given name");
    test_support::expect_true(history.undo(), "one undo");
    test_support::expect_true(history.chapters() == before && history.ids() == before_ids, "brings everything back");
    test_support::expect_true(history.redo() && history.chapters().size() == 4, "redo brings the batch back");
}

auto test_invalid_batch_changes_nothing() -> void {
    auto history = opened();
    const auto before = history.chapters();
    const auto ids = history.ids();
    const Revision revision = history.revision();
    const BatchResult result = history.apply(
        batch(history, {RenameChapter {.id = ids[0], .name = "Intro"}, RenameChapter {.id = 99, .name = "Nobody"}}));
    test_support::expect_true(result.status == BatchStatus::Invalid, "an unknown chapter is refused");
    test_support::expect_true(result.operation == size_t {1}, "the failing operation is named");
    const BatchResult overlap =
        history.apply(batch(history, {AddChapter {.chapter = {.name = "Extra", .start_ms = 10000, .end_ms = 15000}}}));
    test_support::expect_true(overlap.status == BatchStatus::Invalid, "a chapter over another one is refused");
    const BatchResult blank = history.apply(batch(history, {RenameChapter {.id = ids[1], .name = "  "}}));
    test_support::expect_true(blank.status == BatchStatus::Invalid, "a blank name is refused");
    test_support::expect_true(history.chapters() == before && history.revision() == revision, "nothing changed");
    test_support::expect_true(!history.can_undo(), "and there is nothing to undo");
}

auto test_conflicts() -> void {
    auto history = opened();
    const auto ids = history.ids();
    const ChapterBatch stale_same = batch(history, {RenameChapter {.id = ids[0], .name = "Intro"}});
    const ChapterBatch stale_other = batch(history, {RenameChapter {.id = ids[2], .name = "Outro"}});
    const ChapterBatch stale_cut =
        batch(history, {MoveChapterEdge {.id = ids[1], .edge = ChapterEdge::Start, .milliseconds = 22000}});
    const ChapterBatch stale_list = batch(history, {ReplaceChapters {.chapters = three_chapters()}});
    rename_by_person(history, 0, "Mine");

    const BatchResult refused = history.apply(stale_same);
    test_support::expect_true(refused.status == BatchStatus::Conflict, "an edit of a changed chapter is refused");
    test_support::expect_true(refused.changed_since == std::vector {ids[0]}, "and names it");
    test_support::expect_true(
        history.apply(stale_cut).status == BatchStatus::Conflict, "also when only the shared cut touches it");
    test_support::expect_true(
        history.apply(stale_list).status == BatchStatus::Conflict, "a new list never writes over a change");
    test_support::expect_eq(history.chapters()[0].name, std::string {"Mine"}, "the person's name stays");
    test_support::expect_true(
        history.apply(stale_other).status == BatchStatus::Applied, "an edit somewhere else goes through");

    const ChapterBatch before_removal = batch(history, {RenameChapter {.id = ids[1], .name = "Gone"}});
    auto chapters = history.chapters();
    auto left = history.ids();
    chapters.erase(chapters.begin() + 1);
    left.erase(left.begin() + 1);
    test_support::expect_true(history.edit("Remove", chapters, left, 0), "the person removes a chapter");
    const BatchResult removed = history.apply(before_removal);
    test_support::expect_true(removed.status == BatchStatus::Conflict, "an edit of a removed chapter is a conflict");
    test_support::expect_true(removed.changed_since == std::vector {ids[1]}, "that names the removed chapter");

    const ChapterBatch before_open = batch(history, {SplitChapter {.milliseconds = 10000, .name = {}}});
    history.open(three_chapters(), duration_ms);
    test_support::expect_true(
        history.apply(before_open).status == BatchStatus::Conflict, "an edit meant for another video is a conflict");
}

auto test_existing_mistake_does_not_block() -> void {
    auto history = opened();
    auto chapters = history.chapters();
    chapters[2].end_ms = duration_ms + 5000;
    test_support::expect_true(history.edit("Change time", chapters, history.ids(), 2), "a typed mistake is kept");
    const auto ids = history.ids();
    test_support::expect_true(history.apply(batch(history, {RenameChapter {.id = ids[0], .name = "Intro"}})).ok(),
        "an agent can still edit beside it");
    test_support::expect_true(history.apply(batch(history, {RenameChapter {.id = ids[2], .name = "End"}})).ok(),
        "and rename the chapter that holds it");
}

auto test_undo_belongs_to_its_author() -> void {
    auto history = opened();
    const auto ids = history.ids();
    test_support::expect_true(!history.undo(agent), "nothing to undo");
    test_support::expect_true(
        history.apply(batch(history, {RenameChapter {.id = ids[0], .name = "Intro"}})).ok(), "agent edit");
    test_support::expect_true(!history.undo(other_agent), "another agent cannot undo it");
    test_support::expect_true(history.undo(agent), "its author can");
    rename_by_person(history, 0, "Mine");
    test_support::expect_true(!history.undo(agent), "an agent cannot undo the person");
    test_support::expect_true(history.undo(), "the person can undo everything");
}

auto test_what_the_person_edited() -> void {
    auto history = opened();
    const auto ids = history.ids();
    static_cast<void>(history.apply(batch(history, {RenameChapter {.id = ids[1], .name = "By an agent"}})));
    test_support::expect_true(history.edited_by_person().empty(), "an agent's edit is not the person's");
    rename_by_person(history, 0, "Mine");
    test_support::expect_true(history.edited_by_person() == std::vector {ids[0]}, "the person named the first");
    static_cast<void>(history.apply(batch(history, {RenameChapter {.id = ids[2], .name = "Beside it"}})));
    test_support::expect_true(history.edited_by_person() == std::vector {ids[0]}, "which other edits do not change");
    static_cast<void>(history.undo());
    static_cast<void>(history.undo());
    test_support::expect_true(history.edited_by_person().empty(), "an undone edit does not count");
}

auto test_gestures_and_clean_state() -> void {
    auto history = opened();
    test_support::expect_true(history.is_clean(), "a new video is clean");
    const auto drag = [&history](const u64 time, const int gesture) -> void {
        auto chapters = history.chapters();
        move_edge(chapters, 1, ChapterEdge::Start, time);
        static_cast<void>(history.edit("Move cut", chapters, history.ids(), 1, gesture));
    };
    const Revision opened_at = history.revision();
    drag(21000, 1);
    drag(22000, 1);
    const Revision halfway = history.revision();
    drag(23000, 1);
    const std::vector<ChangeRecord> seen = history.changes_since(opened_at);
    test_support::expect_true(seen.size() == 1 && seen.front().revision == history.revision(), "a drag is one change");
    test_support::expect_eq(history.changes_since(halfway).size(), size_t {1}, "also for who read it halfway");
    test_support::expect_true(history.undo(), "a drag is one step");
    test_support::expect_eq(history.chapters()[1].start_ms, u64 {20000}, "back where it began");
    test_support::expect_true(!history.can_undo() && history.is_clean(), "which is the saved state");
    drag(24000, 2);
    history.set_clean();
    drag(25000, 2);
    test_support::expect_true(history.undo() && history.is_clean(), "a saved state is not merged away");
    rename_by_person(history, 0, "Mine");
    test_support::expect_true(history.undo() && history.undo(), "back before the saved state");
    rename_by_person(history, 0, "Else");
    test_support::expect_true(!history.is_clean(), "a new path from there is not saved");
    test_support::expect_true(history.undo() && !history.is_clean(), "and the saved state is gone");
}

auto test_step_limit() -> void {
    auto history = opened();
    for (auto step = size_t {0}; step < ChapterHistory::maximum_steps + 10; ++step) {
        rename_by_person(history, 0, std::format("Name {}", step));
    }
    auto undone = size_t {0};
    while (history.undo()) {
        ++undone;
    }
    test_support::expect_eq(undone, ChapterHistory::maximum_steps, "the oldest steps go first");
    test_support::expect_eq(history.chapters()[0].name, std::string {"Name 9"}, "the rest is intact");
    test_support::expect_true(!history.is_clean(), "the saved state went with the oldest steps");
}

// ---- Random sessions ----------------------------------------------------------------------------------------

struct State {
    std::vector<ChapterSegment> chapters;
    std::vector<ChapterId> ids;

    [[nodiscard]] auto operator==(const State&) const -> bool = default;
};

[[nodiscard]] auto state_of(const ChapterHistory& history) -> State {
    return State {.chapters = history.chapters(), .ids = history.ids()};
}

[[nodiscard]] auto chapter_in(const State& state, const ChapterId id) -> const ChapterSegment* {
    for (auto index = size_t {0}; index < state.ids.size(); ++index) {
        if (state.ids[index] == id) {
            return &state.chapters[index];
        }
    }
    return nullptr;
}

// Remembers every state in full and knows nothing about stamps, steps or shared snapshots.
struct Model {
    std::map<Revision, State> by_revision;
    std::vector<State> undo;
    std::vector<std::string> undo_authors;
    std::vector<State> redo;
    std::vector<std::string> redo_authors;

    auto record(const State& before, const std::string& author) -> void {
        undo.push_back(before);
        undo_authors.push_back(author);
        redo.clear();
        redo_authors.clear();
    }
};

struct Random {
    std::mt19937_64 engine;

    [[nodiscard]] auto below(const u64 limit) -> u64 {
        return engine() % limit;
    }
};

struct Counts {
    u64 steps {0};
    u64 applied {0};
    u64 conflicts {0};
    u64 invalid {0};
};

[[nodiscard]] auto random_operation(Random& random, const State& seen) -> ChapterOperation {
    const ChapterId id = seen.ids[random.below(seen.ids.size())];
    const u64 time = random.below(61) * 1000;
    switch (random.below(12)) {
    case 0:
    case 1:
    case 2:
        return RenameChapter {.id = id, .name = std::format("A{}", random.below(50))};
    case 3:
    case 4:
    case 5:
        return MoveChapterEdge {
            .id = id, .edge = random.below(2) == 0 ? ChapterEdge::Start : ChapterEdge::End, .milliseconds = time};
    case 6:
    case 7:
        return SplitChapter {.milliseconds = time, .name = random.below(2) == 0 ? "Half" : ""};
    case 8:
    case 9:
        return RemoveChapter {.id = id};
    case 10:
        return AddChapter {.chapter = {.name = "Added", .start_ms = time, .end_ms = time + 2000}};
    default:
        return ReplaceChapters {.chapters = three_chapters()};
    }
}

auto person_edit(Random& random, ChapterHistory& history) -> bool {
    auto chapters = history.chapters();
    auto ids = history.ids();
    const auto index = static_cast<size_t>(random.below(chapters.size()));
    const auto chosen = static_cast<int>(index);
    switch (random.below(4)) {
    case 0:
        chapters[index].name = std::format("P{}", random.below(50));
        return history.edit("Rename", chapters, ids, chosen);
    case 1:
        move_edge(
            chapters, index, random.below(2) == 0 ? ChapterEdge::Start : ChapterEdge::End, random.below(61) * 1000);
        return history.edit("Change time", chapters, ids, chosen);
    case 2:
        if (const auto added = split_chapter(chapters, random.below(61) * 1000, 1000); added.has_value()) {
            ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(*added), 0);
            return history.edit("Split", chapters, ids, chosen);
        }
        return false;
    default:
        if (chapters.size() == 1) {
            return false;
        }
        chapters.erase(chapters.begin() + chosen);
        ids.erase(ids.begin() + chosen);
        return history.edit("Remove", chapters, ids, chosen);
    }
}

auto check_applied(const Model& model, const ChapterBatch& sent, const State& before, const State& after) -> void {
    const State& seen = model.by_revision.at(sent.base_revision);
    for (const ChapterId id : before.ids) {
        const ChapterSegment* was = chapter_in(before, id);
        const ChapterSegment* is = chapter_in(after, id);
        if (is != nullptr && *is == *was) {
            continue;
        }
        const ChapterSegment* known = chapter_in(seen, id);
        test_support::expect_true(
            known != nullptr && *known == *was, "a batch wrote over a chapter its author had not seen");
    }
    const bool replaces = std::holds_alternative<ReplaceChapters>(sent.operations.back());
    test_support::expect_true(!replaces || seen == before, "a new list wrote over a change its author had not seen");
}

auto run_session(const u64 seed, Counts& counts) -> void {
    auto random = Random {.engine = std::mt19937_64 {seed}};
    auto history = ChapterHistory {};
    // Some revisions before this video, so a base from before it can be tried.
    history.open(three_chapters(), duration_ms);
    history.open(three_chapters(), duration_ms);
    auto model = Model {};
    model.by_revision[history.revision()] = state_of(history);
    const std::array<EditOrigin, 2> agents {agent, other_agent};
    auto seen = std::array<Revision, 2> {history.revision(), history.revision()};

    const u64 steps = 10 + random.below(30);
    for (auto step = u64 {0}; step < steps; ++step) {
        ++counts.steps;
        const State before = state_of(history);
        const Revision revision = history.revision();
        const u64 action = random.below(10);
        if (action < 3) {
            if (person_edit(random, history)) {
                model.record(before, "");
            }
        } else if (action < 4) {
            const bool expected = !model.undo.empty();
            test_support::expect_eq(history.undo(), expected, "the person can undo whatever is there");
            if (expected) {
                test_support::expect_true(state_of(history) == model.undo.back(), "undo restores the exact chapters");
                model.redo.push_back(before);
                model.redo_authors.push_back(model.undo_authors.back());
                model.undo.pop_back();
                model.undo_authors.pop_back();
            }
        } else if (action < 5) {
            const bool expected = !model.redo.empty();
            test_support::expect_eq(history.redo(), expected, "redo is there after an undo");
            if (expected) {
                test_support::expect_true(state_of(history) == model.redo.back(), "redo restores the exact chapters");
                model.undo.push_back(before);
                model.undo_authors.push_back(model.redo_authors.back());
                model.redo.pop_back();
                model.redo_authors.pop_back();
            }
        } else if (action < 6) {
            const EditOrigin& author = agents[random.below(2)];
            const bool expected = !model.undo.empty() && model.undo_authors.back() == author.id;
            test_support::expect_eq(history.undo(author), expected, "an agent undoes its own latest step only");
            if (expected) {
                test_support::expect_true(state_of(history) == model.undo.back(), "exactly");
                model.redo.push_back(before);
                model.redo_authors.push_back(author.id);
                model.undo.pop_back();
                model.undo_authors.pop_back();
            }
        } else if (action < 7) {
            seen[random.below(2)] = history.revision();
        } else {
            const u64 who = random.below(2);
            auto sent = ChapterBatch {.base_revision = seen[who], .origin = agents[who], .label = "Batch"};
            const State& known = model.by_revision.at(sent.base_revision);
            const u64 count = 1 + random.below(3);
            for (auto index = u64 {0}; index < count; ++index) {
                sent.operations.push_back(random_operation(random, known));
            }
            const BatchResult result = history.apply(sent);
            switch (result.status) {
            case BatchStatus::Applied:
                ++counts.applied;
                check_applied(model, sent, before, state_of(history));
                model.record(before, agents[who].id);
                // Its reply holds the new revision. Some agents only look later.
                if (random.below(3) != 0) {
                    seen[who] = result.revision;
                }
                break;
            case BatchStatus::Conflict:
                ++counts.conflicts;
                test_support::expect_true(sent.base_revision < revision, "only a stale batch can conflict");
                seen[who] = revision;
                break;
            case BatchStatus::Invalid:
                ++counts.invalid;
                test_support::expect_eq(sent.base_revision, revision, "a stale failure is a conflict");
                break;
            case BatchStatus::Unchanged:
                break;
            }
            if (result.status != BatchStatus::Applied) {
                test_support::expect_true(state_of(history) == before && history.revision() == revision,
                    "a batch that did not apply changed nothing");
            }
        }
        const bool changed = !(state_of(history) == before);
        test_support::expect_true(!changed || history.revision() > revision, "every change is a new revision");
        test_support::expect_true(history.revision() <= revision + 1, "and only one");
        test_support::expect_eq(history.chapters().size(), history.ids().size(), "every chapter has an id");
        test_support::expect_true(
            history.selected() >= 0 && history.selected() < static_cast<int>(history.ids().size()),
            "a chapter is chosen");
        test_support::expect_eq(history.can_undo(), !model.undo.empty(), "undo is offered when it works");
        test_support::expect_eq(history.can_redo(), !model.redo.empty(), "redo too");
        model.by_revision[history.revision()] = state_of(history);
    }
    while (!model.undo.empty()) {
        test_support::expect_true(history.undo() && state_of(history) == model.undo.back(), "undo all the way back");
        model.undo.pop_back();
    }
}

[[nodiscard]] auto number_after(
    const std::vector<std::string>& arguments, const std::string_view name, const u64 fallback) -> u64 {
    for (auto index = size_t {0}; index + 1 < arguments.size(); ++index) {
        if (arguments[index] == name) {
            auto value = fallback;
            const std::string& text = arguments[index + 1];
            std::from_chars(text.data(), text.data() + text.size(), value);
            return value;
        }
    }
    return fallback;
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    const auto arguments = std::vector<std::string> {argv + 1, argv + argc};
    const u64 sessions = number_after(arguments, "--sessions", 20000);
    const u64 first = number_after(arguments, "--seed", 1);
    auto seed = first;
    try {
        test_batch_is_one_step();
        test_invalid_batch_changes_nothing();
        test_conflicts();
        test_existing_mistake_does_not_block();
        test_undo_belongs_to_its_author();
        test_what_the_person_edited();
        test_gestures_and_clean_state();
        test_step_limit();
        auto counts = Counts {};
        for (; seed < first + sessions; ++seed) {
            run_session(seed, counts);
        }
        std::cout << std::format("{} sessions, {} steps: {} batches applied, {} refused as conflicts, {} invalid\n",
            sessions,
            counts.steps,
            counts.applied,
            counts.conflicts,
            counts.invalid);
    } catch (const std::exception& error) {
        std::cerr << "FAILED (seed " << seed << "): " << error.what() << '\n';
        return 1;
    }
    return 0;
}
