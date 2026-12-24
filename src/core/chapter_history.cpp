#include "core/chapter_history.hpp"

#include "core/string_utils.hpp"
#include "core/timecode.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <iterator>
#include <type_traits>
#include <utility>

namespace vidchopper {

namespace {

template <typename... Handlers>
struct Overloaded : Handlers... {
    using Handlers::operator()...;
};
template <typename... Handlers>
Overloaded(Handlers...) -> Overloaded<Handlers...>;

auto add_once(std::vector<ChapterId>& ids, const ChapterId id) -> void {
    if (std::ranges::find(ids, id) == ids.end()) {
        ids.push_back(id);
    }
}

[[nodiscard]] auto position_of(const std::vector<ChapterId>& ids, const ChapterId id) -> std::optional<size_t> {
    const auto found = std::ranges::find(ids, id);
    return found == ids.end() ? std::nullopt : std::optional<size_t> {static_cast<size_t>(found - ids.begin())};
}

[[nodiscard]] auto as_offset(const size_t index) -> std::ptrdiff_t {
    return static_cast<std::ptrdiff_t>(index);
}

// The chapters that are in only one of the two lists, or differ between them.
[[nodiscard]] auto differences(const std::vector<ChapterSegment>& before,
    const std::vector<ChapterId>& before_ids,
    const std::vector<ChapterSegment>& after,
    const std::vector<ChapterId>& after_ids) -> std::vector<ChapterId> {
    auto earlier = std::unordered_map<ChapterId, const ChapterSegment*> {};
    earlier.reserve(before_ids.size());
    for (auto index = size_t {0}; index < before_ids.size(); ++index) {
        earlier.emplace(before_ids[index], &before[index]);
    }
    auto result = std::vector<ChapterId> {};
    for (auto index = size_t {0}; index < after_ids.size(); ++index) {
        const auto found = earlier.find(after_ids[index]);
        if (found == earlier.end()) {
            result.push_back(after_ids[index]);
            continue;
        }
        if (*found->second != after[index]) {
            result.push_back(after_ids[index]);
        }
        earlier.erase(found);
    }
    for (const ChapterId id : before_ids) {
        if (earlier.contains(id)) {
            result.push_back(id);
        }
    }
    return result;
}

} // namespace

auto ChapterHistory::open(std::vector<ChapterSegment> chapters, const u64 duration_ms) -> void {
    auto next = Snapshot {.chapters = std::move(chapters)};
    next.ids.reserve(next.chapters.size());
    for (auto index = size_t {0}; index < next.chapters.size(); ++index) {
        next.ids.push_back(++last_id_);
    }
    next.selected = next.chapters.empty() ? -1 : 0;
    current_ = std::make_shared<const Snapshot>(std::move(next));
    steps_.clear();
    position_ = 0;
    clean_position_ = 0;
    changed_in_.clear();
    changes_.clear();
    duration_ms_ = duration_ms;
    opened_revision_ = ++revision_;
}

auto ChapterHistory::set_rules(const u64 minimum_length_ms, const u8 maximum_chapters) -> void {
    minimum_length_ms_ = minimum_length_ms;
    maximum_chapters_ = maximum_chapters;
}

auto ChapterHistory::chapters() const noexcept -> const std::vector<ChapterSegment>& {
    return current_->chapters;
}

auto ChapterHistory::ids() const noexcept -> const std::vector<ChapterId>& {
    return current_->ids;
}

auto ChapterHistory::selected() const noexcept -> int {
    return current_->selected;
}

auto ChapterHistory::revision() const noexcept -> Revision {
    return revision_;
}

auto ChapterHistory::opened_revision() const noexcept -> Revision {
    return opened_revision_;
}

auto ChapterHistory::duration_ms() const noexcept -> u64 {
    return duration_ms_;
}

auto ChapterHistory::minimum_length_ms() const noexcept -> u64 {
    return minimum_length_ms_;
}

auto ChapterHistory::index_of(const ChapterId id) const -> std::optional<size_t> {
    return position_of(current_->ids, id);
}

auto ChapterHistory::select(const int index) -> bool {
    if (index < 0 || index >= static_cast<int>(current_->chapters.size()) || index == current_->selected) {
        return false;
    }
    auto next = Snapshot {*current_};
    next.selected = index;
    current_ = std::make_shared<const Snapshot>(std::move(next));
    return true;
}

auto ChapterHistory::edit(std::string label,
    std::vector<ChapterSegment> chapters,
    std::vector<ChapterId> ids,
    const int selected,
    const int gesture) -> bool {
    if (chapters.size() != ids.size() || (chapters == current_->chapters && ids == current_->ids)) {
        return false;
    }
    for (ChapterId& id : ids) {
        if (id == 0) {
            id = ++last_id_;
        }
    }
    const int last = static_cast<int>(chapters.size()) - 1;
    const int chosen = last < 0 ? -1 : std::clamp(selected, 0, last);
    push(std::make_shared<const Snapshot>(
             Snapshot {.chapters = std::move(chapters), .ids = std::move(ids), .selected = chosen}),
        ChangeRecord {.label = std::move(label)},
        gesture);
    return true;
}

auto ChapterHistory::perform(
    const ChapterOperation& operation, Snapshot& next, std::vector<ChapterId>& named) -> std::string {
    const auto locate = [&next, &named](const ChapterId id) -> std::optional<size_t> {
        const std::optional<size_t> index = position_of(next.ids, id);
        add_once(named, id);
        return index;
    };
    const auto missing = [](const ChapterId id) -> std::string { return std::format("There is no chapter c{}.", id); };

    return std::visit(
        Overloaded {
            [&](const RenameChapter& rename) -> std::string {
                const std::optional<size_t> index = locate(rename.id);
                if (!index.has_value()) {
                    return missing(rename.id);
                }
                const std::string name = trim_copy(rename.name);
                ChapterSegment& chapter = next.chapters[*index];
                if (name != chapter.name) {
                    chapter.name = name;
                    // A chapter file can name the clip separately. The new name is the one that was chosen.
                    chapter.output_name.clear();
                }
                return {};
            },
            [&](const MoveChapterEdge& move) -> std::string {
                const std::optional<size_t> index = locate(move.id);
                if (!index.has_value()) {
                    return missing(move.id);
                }
                move_edge(next.chapters, *index, move.edge, move.milliseconds);
                return {};
            },
            [&](const SplitChapter& split) -> std::string {
                const std::optional<size_t> added =
                    split_chapter(next.chapters, split.milliseconds, minimum_length_ms_);
                if (!added.has_value()) {
                    return std::format("A split at {} is outside every chapter or leaves one half shorter than {} s.",
                        format_millisecond_timecode(split.milliseconds),
                        minimum_length_ms_ / 1000);
                }
                next.ids.insert(next.ids.begin() + as_offset(*added), ++last_id_);
                if (const std::string name = trim_copy(split.name); !name.empty()) {
                    next.chapters[*added].name = name;
                }
                return {};
            },
            [&](const RemoveChapter& remove) -> std::string {
                const std::optional<size_t> index = locate(remove.id);
                if (!index.has_value()) {
                    return missing(remove.id);
                }
                if (next.chapters.size() == 1) {
                    return "A video needs at least one chapter.";
                }
                next.chapters.erase(next.chapters.begin() + as_offset(*index));
                next.ids.erase(next.ids.begin() + as_offset(*index));
                return {};
            },
            [&](const AddChapter& add) -> std::string {
                const auto after = std::ranges::find_if(next.chapters,
                    [&add](const ChapterSegment& chapter) -> bool { return chapter.start_ms > add.chapter.start_ms; });
                const std::ptrdiff_t offset = after - next.chapters.begin();
                next.chapters.insert(after, add.chapter);
                next.ids.insert(next.ids.begin() + offset, ++last_id_);
                return {};
            },
            [&](const ReplaceChapters& replace) -> std::string {
                if (replace.chapters.empty()) {
                    return "A video needs at least one chapter.";
                }
                next.chapters = replace.chapters;
                next.ids.clear();
                for (auto index = size_t {0}; index < next.chapters.size(); ++index) {
                    next.ids.push_back(++last_id_);
                }
                return {};
            },
        },
        operation);
}

auto ChapterHistory::changed_after(const ChapterId id, const Revision revision) const -> bool {
    const auto found = changed_in_.find(id);
    return found != changed_in_.end() && found->second > revision;
}

auto ChapterHistory::apply(const ChapterBatch& batch) -> BatchResult {
    auto result = BatchResult {.revision = revision_};
    if (batch.base_revision > revision_) {
        result.message = "This revision does not exist yet.";
        return result;
    }
    const auto conflict = [&](std::vector<ChapterId> changed, std::string message) -> BatchResult {
        result.status = BatchStatus::Conflict;
        result.changed_since = std::move(changed);
        result.message = std::move(message);
        result.operation.reset();
        return result;
    };
    if (batch.base_revision < opened_revision_) {
        return conflict({}, "Another video was opened since.");
    }
    if (batch.operations.empty()) {
        result.message = "The batch holds no operation.";
        return result;
    }

    const bool stale = batch.base_revision < revision_;
    auto next = Snapshot {*current_};
    auto named = std::vector<ChapterId> {};
    auto replaces = false;
    for (auto index = size_t {0}; index < batch.operations.size(); ++index) {
        replaces = replaces || std::holds_alternative<ReplaceChapters>(batch.operations[index]);
        std::string problem = perform(batch.operations[index], next, named);
        if (problem.empty()) {
            continue;
        }
        // The operation may have been right for what its author saw.
        if (stale) {
            auto changed = std::vector<ChapterId> {};
            std::ranges::copy_if(named, std::back_inserter(changed), [&](const ChapterId id) -> bool {
                return changed_after(id, batch.base_revision);
            });
            return conflict(std::move(changed), "The chapters changed since. " + problem);
        }
        result.operation = index;
        result.message = std::move(problem);
        return result;
    }

    const std::vector<ChapterId> changes = differences(current_->chapters, current_->ids, next.chapters, next.ids);
    result.touched = changes;
    for (const ChapterId id : named) {
        add_once(result.touched, id);
    }
    if (stale) {
        auto changed = std::vector<ChapterId> {};
        std::ranges::copy_if(result.touched, std::back_inserter(changed), [&](const ChapterId id) -> bool {
            return changed_after(id, batch.base_revision);
        });
        // A new list writes over everything, so any change since is one its author has not seen.
        if (!changed.empty() || replaces) {
            return conflict(std::move(changed), "The chapters changed since.");
        }
    }

    // A mistake the person left in a chapter does not stop an edit beside it, but a batch may not add one.
    const auto rules = ExportSettings {
        .max_chapters = maximum_chapters_,
        .min_chapter_seconds = static_cast<u8>(minimum_length_ms_ / 1000),
    };
    const std::vector<ChapterProblem> earlier = find_chapter_problems(current_->chapters, duration_ms_, rules);
    for (const ChapterProblem& problem : find_chapter_problems(next.chapters, duration_ms_, rules)) {
        const ChapterId id = next.ids[problem.chapter_index];
        const bool known = std::ranges::any_of(earlier, [&](const ChapterProblem& before) -> bool {
            return current_->ids[before.chapter_index] == id && before.field == problem.field
                && before.message == problem.message;
        });
        if (known) {
            continue;
        }
        std::string message = std::format("Chapter {} (\"{}\"): {}",
            problem.chapter_index + 1,
            next.chapters[problem.chapter_index].name,
            problem.message);
        if (stale) {
            return conflict({}, "The chapters changed since. " + message);
        }
        result.message = std::move(message);
        return result;
    }

    if (changes.empty()) {
        result.status = BatchStatus::Unchanged;
        return result;
    }

    // The person keeps looking at the same chapter, or at the one that took its place.
    const std::optional<size_t> kept = current_->selected < 0
        ? std::nullopt
        : position_of(next.ids, current_->ids[static_cast<size_t>(current_->selected)]);
    next.selected = kept.has_value() ? static_cast<int>(*kept)
                                     : std::clamp(current_->selected, 0, static_cast<int>(next.chapters.size()) - 1);
    if (batch.select_touched) {
        for (auto index = size_t {0}; index < next.ids.size(); ++index) {
            if (std::ranges::find(changes, next.ids[index]) != changes.end()) {
                next.selected = static_cast<int>(index);
                break;
            }
        }
    }
    push(std::make_shared<const Snapshot>(std::move(next)),
        ChangeRecord {.origin = batch.origin, .label = batch.label},
        no_gesture);
    result.status = BatchStatus::Applied;
    result.revision = revision_;
    return result;
}

auto ChapterHistory::show(SnapshotPointer next, const EditOrigin& origin, const std::string& label) -> void {
    ++revision_;
    for (const ChapterId id : differences(current_->chapters, current_->ids, next->chapters, next->ids)) {
        changed_in_[id] = revision_;
    }
    current_ = std::move(next);
    changes_.push_back(ChangeRecord {.revision = revision_, .origin = origin, .label = label});
    if (changes_.size() > maximum_change_records) {
        changes_.pop_front();
    }
}

auto ChapterHistory::push(SnapshotPointer next, ChangeRecord record, const int gesture) -> void {
    const SnapshotPointer before = current_;
    show(next, record.origin, record.label);
    record.revision = revision_;

    if (position_ < steps_.size()) {
        steps_.erase(steps_.begin() + as_offset(position_), steps_.end());
        if (clean_position_.has_value() && *clean_position_ > position_) {
            clean_position_.reset();
        }
    }
    // A saved state stays a step of its own, so undo can come back to it.
    const bool merges = gesture != no_gesture && position_ > 0 && steps_.back().gesture == gesture
        && clean_position_ != std::optional<size_t> {position_};
    if (merges) {
        // Dragging a cut is one change to whoever reads what happened, however many revisions it took.
        if (changes_.size() > 1 && changes_[changes_.size() - 2].revision == steps_.back().record.revision) {
            changes_.erase(changes_.end() - 2);
        }
        steps_.back().after = std::move(next);
        steps_.back().record.revision = record.revision;
        return;
    }
    steps_.push_back(
        Step {.record = std::move(record), .before = before, .after = std::move(next), .gesture = gesture});
    ++position_;
    if (steps_.size() > maximum_steps) {
        steps_.pop_front();
        --position_;
        if (clean_position_.has_value()) {
            clean_position_ = *clean_position_ == 0 ? std::nullopt : std::optional<size_t> {*clean_position_ - 1};
        }
    }
}

auto ChapterHistory::can_undo() const noexcept -> bool {
    return position_ > 0;
}

auto ChapterHistory::can_redo() const noexcept -> bool {
    return position_ < steps_.size();
}

auto ChapterHistory::undo_step() const -> const ChangeRecord* {
    return can_undo() ? &steps_[position_ - 1].record : nullptr;
}

auto ChapterHistory::redo_step() const -> const ChangeRecord* {
    return can_redo() ? &steps_[position_].record : nullptr;
}

auto ChapterHistory::undo(const EditOrigin& by) -> bool {
    if (!can_undo() || (!by.is_person() && steps_[position_ - 1].record.origin.id != by.id)) {
        return false;
    }
    const Step& step = steps_[--position_];
    show(step.before, by, "Undo " + step.record.label);
    return true;
}

auto ChapterHistory::redo() -> bool {
    if (!can_redo()) {
        return false;
    }
    const Step& step = steps_[position_++];
    show(step.after, {}, "Redo " + step.record.label);
    return true;
}

auto ChapterHistory::is_clean() const noexcept -> bool {
    return clean_position_ == std::optional<size_t> {position_};
}

auto ChapterHistory::set_clean() -> void {
    clean_position_ = position_;
}

auto ChapterHistory::changes_since(const Revision revision) const -> std::vector<ChangeRecord> {
    auto result = std::vector<ChangeRecord> {};
    std::ranges::copy_if(changes_, std::back_inserter(result), [revision](const ChangeRecord& change) -> bool {
        return change.revision > revision;
    });
    return result;
}

auto ChapterHistory::edited_by_person() const -> std::vector<ChapterId> {
    auto result = std::vector<ChapterId> {};
    for (auto index = size_t {0}; index < position_; ++index) {
        const Step& step = steps_[index];
        if (step.record.origin.is_person()) {
            const std::vector<ChapterId> changed =
                differences(step.before->chapters, step.before->ids, step.after->chapters, step.after->ids);
            result.insert(result.end(), changed.begin(), changed.end());
        }
    }
    return result;
}

} // namespace vidchopper
