#include "qt/services/chapter_document.hpp"

#include "core/string_utils.hpp"
#include "qt/path_utils.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace vidchopper {

ChapterDocument::ChapterDocument(QObject* parent)
    : QObject(parent) {
}

auto ChapterDocument::open(
    std::vector<ChapterSegment> chapters, const u64 duration_ms, const FrameRate frame_rate) -> void {
    frame_rate_ = frame_rate;
    history_.open(std::move(chapters), duration_ms);
    emit changed();
    emit selection_changed(selected());
}

auto ChapterDocument::clear() -> void {
    open({}, 0, FrameRate {});
}

auto ChapterDocument::history() const noexcept -> const ChapterHistory& {
    return history_;
}

auto ChapterDocument::chapters() const noexcept -> const std::vector<ChapterSegment>& {
    return history_.chapters();
}

auto ChapterDocument::ids() const noexcept -> const std::vector<ChapterId>& {
    return history_.ids();
}

auto ChapterDocument::index_of(const ChapterId id) const -> int {
    const std::optional<size_t> index = history_.index_of(id);
    return index.has_value() ? static_cast<int>(*index) : -1;
}

auto ChapterDocument::count() const noexcept -> int {
    return static_cast<int>(history_.chapters().size());
}

auto ChapterDocument::selected() const noexcept -> int {
    return history_.selected();
}

auto ChapterDocument::selected_id() const noexcept -> ChapterId {
    return selected() < 0 ? 0 : history_.ids()[static_cast<size_t>(selected())];
}

auto ChapterDocument::selected_chapter() const -> const ChapterSegment* {
    return selected() < 0 ? nullptr : &history_.chapters()[static_cast<size_t>(selected())];
}

auto ChapterDocument::duration_ms() const noexcept -> u64 {
    return history_.duration_ms();
}

auto ChapterDocument::frame_rate() const noexcept -> FrameRate {
    return frame_rate_;
}

auto ChapterDocument::set_rules(const u64 minimum_length_ms, const u8 maximum_chapters) -> void {
    history_.set_rules(minimum_length_ms, maximum_chapters);
}

auto ChapterDocument::select(const int index) -> void {
    if (history_.select(index)) {
        emit selection_changed(selected());
    }
}

auto ChapterDocument::rename(const int index, const QString& name) -> void {
    if (index < 0 || index >= count()) {
        return;
    }
    auto chapters = history_.chapters();
    ChapterSegment& chapter = chapters[static_cast<size_t>(index)];
    const std::string text = trim_copy(qstring_to_utf8(name));
    if (text == chapter.name) {
        return;
    }
    chapter.name = text;
    // A chapter file can name the clip separately. The new name is the one the person chose.
    chapter.output_name.clear();
    edit(QStringLiteral("Rename"), std::move(chapters), history_.ids(), index);
}

auto ChapterDocument::set_edge(const int index, const ChapterEdge edge, const u64 milliseconds) -> void {
    if (index < 0 || index >= count()) {
        return;
    }
    auto chapters = history_.chapters();
    move_edge(chapters, static_cast<size_t>(index), edge, milliseconds);
    this->edit(QStringLiteral("Change time"), std::move(chapters), history_.ids(), index);
}

auto ChapterDocument::move_cut(
    const int index, const ChapterEdge edge, const u64 milliseconds, const int gesture) -> void {
    if (index < 0 || index >= count()) {
        return;
    }
    auto chapters = history_.chapters();
    const EdgeLimits limits =
        edge_limits(chapters, static_cast<size_t>(index), edge, duration_ms(), history_.minimum_length_ms());
    move_edge(
        chapters, static_cast<size_t>(index), edge, std::clamp(milliseconds, limits.minimum_ms, limits.maximum_ms));
    this->edit(QStringLiteral("Move cut"), std::move(chapters), history_.ids(), selected(), gesture);
}

auto ChapterDocument::next_gesture() noexcept -> int {
    return ++last_gesture_;
}

auto ChapterDocument::split_at(const u64 milliseconds) -> bool {
    auto chapters = history_.chapters();
    const std::optional<size_t> added = split_chapter(chapters, milliseconds, history_.minimum_length_ms());
    if (!added.has_value()) {
        return false;
    }
    auto ids = history_.ids();
    ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(*added), ChapterId {0});
    edit(QStringLiteral("Split"), std::move(chapters), std::move(ids), static_cast<int>(*added));
    return true;
}

auto ChapterDocument::remove(const int index) -> bool {
    if (index < 0 || index >= count() || count() == 1) {
        return false;
    }
    auto chapters = history_.chapters();
    auto ids = history_.ids();
    chapters.erase(chapters.begin() + index);
    ids.erase(ids.begin() + index);
    edit(QStringLiteral("Remove"), std::move(chapters), std::move(ids), index);
    return true;
}

auto ChapterDocument::replace_all(std::vector<ChapterSegment> chapters, const QString& description) -> void {
    auto ids = std::vector<ChapterId>(chapters.size(), ChapterId {0});
    // The same list again is not an edit, although its chapters have no ids yet.
    if (chapters != history_.chapters()) {
        edit(description, std::move(chapters), std::move(ids), 0);
    }
}

auto ChapterDocument::undo() -> void {
    const int before = selected();
    if (history_.undo()) {
        announce(before);
    }
}

auto ChapterDocument::redo() -> void {
    const int before = selected();
    if (history_.redo()) {
        announce(before);
    }
}

auto ChapterDocument::is_clean() const noexcept -> bool {
    return history_.is_clean();
}

auto ChapterDocument::set_clean() -> void {
    history_.set_clean();
}

auto ChapterDocument::apply(const ChapterBatch& batch) -> BatchResult {
    const int before = selected();
    BatchResult result = history_.apply(batch);
    if (result.status == BatchStatus::Applied) {
        announce(before);
        emit edited_by_agent(result);
    }
    return result;
}

auto ChapterDocument::undo_by(const EditOrigin& origin) -> bool {
    const int before = selected();
    const bool done = history_.undo(origin);
    if (done) {
        announce(before);
    }
    return done;
}

auto ChapterDocument::set_held(const bool held) -> void {
    if (held != held_) {
        held_ = held;
        emit held_changed(held);
    }
}

auto ChapterDocument::is_held() const noexcept -> bool {
    return held_;
}

auto ChapterDocument::edit(const QString& description,
    std::vector<ChapterSegment> chapters,
    std::vector<ChapterId> ids,
    const int selected_after,
    const int gesture) -> void {
    const int before = selected();
    if (history_.edit(qstring_to_utf8(description), std::move(chapters), std::move(ids), selected_after, gesture)) {
        announce(before);
    }
}

auto ChapterDocument::announce(const int selected_before) -> void {
    emit changed();
    if (selected() != selected_before) {
        emit selection_changed(selected());
    }
}

} // namespace vidchopper
