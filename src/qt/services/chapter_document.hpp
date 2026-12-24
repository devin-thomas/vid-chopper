#pragma once

#include "core/chapter_history.hpp"

#include <QObject>
#include <QString>

#include <vector>

namespace vidchopper {

// The chapters being edited, the chosen one, and every step back, for the views. The person's edits come in through
// the named functions and an agent's through apply(). Each edit is one undo step; a drag is one step from where it
// began to where it ended.
class ChapterDocument final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ChapterDocument)

public:
    explicit ChapterDocument(QObject* parent = nullptr);

    // Starts over with another video. The undo history goes with the old one.
    auto open(std::vector<ChapterSegment> chapters, u64 duration_ms, FrameRate frame_rate) -> void;
    auto clear() -> void;

    [[nodiscard]] auto history() const noexcept -> const ChapterHistory&;
    [[nodiscard]] auto chapters() const noexcept -> const std::vector<ChapterSegment>&;
    [[nodiscard]] auto ids() const noexcept -> const std::vector<ChapterId>&;
    // The place of a chapter in the list, or -1 when it is gone.
    [[nodiscard]] auto index_of(ChapterId id) const -> int;
    [[nodiscard]] auto count() const noexcept -> int;
    [[nodiscard]] auto selected() const noexcept -> int;
    [[nodiscard]] auto selected_id() const noexcept -> ChapterId;
    [[nodiscard]] auto selected_chapter() const -> const ChapterSegment*;
    [[nodiscard]] auto duration_ms() const noexcept -> u64;
    [[nodiscard]] auto frame_rate() const noexcept -> FrameRate;

    auto set_rules(u64 minimum_length_ms, u8 maximum_chapters) -> void;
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

    auto undo() -> void;
    auto redo() -> void;
    [[nodiscard]] auto is_clean() const noexcept -> bool;
    auto set_clean() -> void;

    [[nodiscard]] auto apply(const ChapterBatch& batch) -> BatchResult;
    auto undo_by(const EditOrigin& origin) -> bool;

    // While the person holds a cut, nobody else may change the chapters.
    auto set_held(bool held) -> void;
    [[nodiscard]] auto is_held() const noexcept -> bool;

signals:
    // Also when only the way back changed, for example after saving.
    void changed();
    void selection_changed(int index);
    void held_changed(bool held);
    // After changed(), for an edit that did not come from the person.
    void edited_by_agent(const vidchopper::BatchResult& result);

private:
    // Tells the views what an edit did.
    auto announce(int selected_before) -> void;
    auto edit(const QString& description,
        std::vector<ChapterSegment> chapters,
        std::vector<ChapterId> ids,
        int selected,
        int gesture = ChapterHistory::no_gesture) -> void;

    ChapterHistory history_;
    FrameRate frame_rate_;
    int last_gesture_ {0};
    bool held_ {false};
};

} // namespace vidchopper
