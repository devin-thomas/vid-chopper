#pragma once

#include "core/chapter_edit.hpp"

#include <QObject>
#include <QUndoStack>

#include <optional>
#include <vector>

namespace vidchopper {

// The chapters being edited, the chosen one, and every step back. Each edit is one undo step; a drag is one step from
// where it began to where it ended.
class ChapterDocument final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ChapterDocument)

public:
    explicit ChapterDocument(QObject* parent = nullptr);

    // Starts over with another video. The undo history goes with the old one.
    auto open(std::vector<ChapterSegment> chapters, u64 duration_ms, FrameRate frame_rate) -> void;
    auto clear() -> void;

    [[nodiscard]] auto chapters() const noexcept -> const std::vector<ChapterSegment>&;
    [[nodiscard]] auto count() const noexcept -> int;
    [[nodiscard]] auto selected() const noexcept -> int;
    [[nodiscard]] auto selected_chapter() const -> const ChapterSegment*;
    [[nodiscard]] auto duration_ms() const noexcept -> u64;
    [[nodiscard]] auto frame_rate() const noexcept -> FrameRate;
    [[nodiscard]] auto undo_stack() noexcept -> QUndoStack&;

    auto set_minimum_length_ms(u64 milliseconds) -> void;
    auto select(int index) -> void;

    auto rename(int index, const QString& name) -> void;
    // Takes a typed time as it is, even when it breaks a rule: the problem is shown beside it.
    auto set_edge(int index, ChapterEdge edge, u64 milliseconds) -> void;
    // Moves a cut by dragging or stepping. It stops where a chapter would become too short. Moves that share a
    // `gesture` become one undo step.
    auto move_cut(int index, ChapterEdge edge, u64 milliseconds, int gesture) -> void;
    [[nodiscard]] auto next_gesture() noexcept -> int;
    // Returns false, and changes nothing, when either half would be too short.
    auto split_at(u64 milliseconds) -> bool;
    // The last chapter cannot be removed.
    auto remove(int index) -> bool;
    auto replace_all(std::vector<ChapterSegment> chapters, const QString& description) -> void;

signals:
    void changed();
    void selection_changed(int index);

private:
    struct Snapshot;
    class EditCommand;

    auto push(const QString& description, std::vector<ChapterSegment> chapters, int selected, int gesture) -> void;
    auto apply(const std::vector<ChapterSegment>& chapters, int selected) -> void;

    std::vector<ChapterSegment> chapters_;
    QUndoStack undo_stack_;
    FrameRate frame_rate_;
    u64 duration_ms_ {0};
    u64 minimum_length_ms_ {1000};
    int selected_ {-1};
    int last_gesture_ {0};
};

} // namespace vidchopper
