#include "qt/services/chapter_document.hpp"

#include "core/string_utils.hpp"
#include "qt/path_utils.hpp"

#include <QUndoCommand>

#include <algorithm>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto edit_command_id = 1;
constexpr auto no_gesture = 0;

} // namespace

struct ChapterDocument::Snapshot {
    std::vector<ChapterSegment> chapters;
    int selected {-1};
};

class ChapterDocument::EditCommand final : public QUndoCommand {
public:
    EditCommand(
        ChapterDocument& document, const QString& description, Snapshot before, Snapshot after, const int gesture)
        : QUndoCommand {description}
        , document_ {document}
        , before_ {std::move(before)}
        , after_ {std::move(after)}
        , gesture_ {gesture} {
    }

    void undo() override {
        document_.apply(before_.chapters, before_.selected);
    }

    void redo() override {
        document_.apply(after_.chapters, after_.selected);
    }

    [[nodiscard]] auto id() const -> int override {
        return edit_command_id;
    }

    [[nodiscard]] auto mergeWith(const QUndoCommand* other) -> bool override {
        const auto* next = static_cast<const EditCommand*>(other);
        if (gesture_ == no_gesture || next->gesture_ != gesture_) {
            return false;
        }
        after_ = next->after_;
        return true;
    }

private:
    ChapterDocument& document_;
    Snapshot before_;
    Snapshot after_;
    int gesture_ {no_gesture};
};

ChapterDocument::ChapterDocument(QObject* parent)
    : QObject(parent) {
}

auto ChapterDocument::open(
    std::vector<ChapterSegment> chapters, const u64 duration_ms, const FrameRate frame_rate) -> void {
    undo_stack_.clear();
    duration_ms_ = duration_ms;
    frame_rate_ = frame_rate;
    chapters_.clear();
    selected_ = -1;
    apply(std::move(chapters), 0);
}

auto ChapterDocument::clear() -> void {
    open({}, 0, FrameRate {});
}

auto ChapterDocument::chapters() const noexcept -> const std::vector<ChapterSegment>& {
    return chapters_;
}

auto ChapterDocument::count() const noexcept -> int {
    return static_cast<int>(chapters_.size());
}

auto ChapterDocument::selected() const noexcept -> int {
    return selected_;
}

auto ChapterDocument::selected_chapter() const -> const ChapterSegment* {
    return selected_ >= 0 && selected_ < count() ? &chapters_[static_cast<size_t>(selected_)] : nullptr;
}

auto ChapterDocument::duration_ms() const noexcept -> u64 {
    return duration_ms_;
}

auto ChapterDocument::frame_rate() const noexcept -> FrameRate {
    return frame_rate_;
}

auto ChapterDocument::undo_stack() noexcept -> QUndoStack& {
    return undo_stack_;
}

auto ChapterDocument::set_minimum_length_ms(const u64 milliseconds) -> void {
    minimum_length_ms_ = milliseconds;
}

auto ChapterDocument::select(const int index) -> void {
    if (index < 0 || index >= count() || index == selected_) {
        return;
    }
    selected_ = index;
    emit selection_changed(selected_);
}

auto ChapterDocument::rename(const int index, const QString& name) -> void {
    if (index < 0 || index >= count()) {
        return;
    }
    auto chapters = chapters_;
    ChapterSegment& chapter = chapters[static_cast<size_t>(index)];
    const std::string text = trim_copy(qstring_to_utf8(name));
    if (text == chapter.name) {
        return;
    }
    chapter.name = text;
    // A chapter file can name the clip separately. The new name is the one the person chose.
    chapter.output_name.clear();
    push(QStringLiteral("Rename"), std::move(chapters), index, no_gesture);
}

auto ChapterDocument::set_edge(const int index, const ChapterEdge edge, const u64 milliseconds) -> void {
    if (index < 0 || index >= count()) {
        return;
    }
    auto chapters = chapters_;
    move_edge(chapters, static_cast<size_t>(index), edge, milliseconds);
    push(QStringLiteral("Change time"), std::move(chapters), index, no_gesture);
}

auto ChapterDocument::move_cut(
    const int index, const ChapterEdge edge, const u64 milliseconds, const int gesture) -> void {
    if (index < 0 || index >= count()) {
        return;
    }
    auto chapters = chapters_;
    const EdgeLimits limits = edge_limits(chapters, static_cast<size_t>(index), edge, duration_ms_, minimum_length_ms_);
    move_edge(
        chapters, static_cast<size_t>(index), edge, std::clamp(milliseconds, limits.minimum_ms, limits.maximum_ms));
    push(QStringLiteral("Move cut"), std::move(chapters), selected_, gesture);
}

auto ChapterDocument::next_gesture() noexcept -> int {
    return ++last_gesture_;
}

auto ChapterDocument::split_at(const u64 milliseconds) -> bool {
    auto chapters = chapters_;
    const std::optional<size_t> added = split_chapter(chapters, milliseconds, minimum_length_ms_);
    if (!added.has_value()) {
        return false;
    }
    push(QStringLiteral("Split"), std::move(chapters), static_cast<int>(*added), no_gesture);
    return true;
}

auto ChapterDocument::remove(const int index) -> bool {
    if (index < 0 || index >= count() || count() == 1) {
        return false;
    }
    auto chapters = chapters_;
    chapters.erase(chapters.begin() + index);
    push(QStringLiteral("Remove"), std::move(chapters), (std::min)(index, count() - 2), no_gesture);
    return true;
}

auto ChapterDocument::replace_all(std::vector<ChapterSegment> chapters, const QString& description) -> void {
    push(description, std::move(chapters), 0, no_gesture);
}

auto ChapterDocument::push(
    const QString& description, std::vector<ChapterSegment> chapters, const int selected, const int gesture) -> void {
    if (chapters == chapters_) {
        return;
    }
    undo_stack_.push(new EditCommand {*this,
        description,
        Snapshot {.chapters = chapters_, .selected = selected_},
        Snapshot {.chapters = std::move(chapters), .selected = selected},
        gesture});
}

auto ChapterDocument::apply(const std::vector<ChapterSegment>& chapters, const int selected) -> void {
    chapters_ = chapters;
    const int bounded = chapters_.empty() ? -1 : std::clamp(selected, 0, count() - 1);
    const bool moved = bounded != selected_;
    selected_ = bounded;
    emit changed();
    if (moved) {
        emit selection_changed(selected_);
    }
}

} // namespace vidchopper
