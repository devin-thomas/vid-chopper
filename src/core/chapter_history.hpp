#pragma once

#include "core/chapter_edit.hpp"
#include "core/models.hpp"

#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace vidchopper {

// Names one chapter for as long as the video is open, wherever it moves in the list. Never used twice.
using ChapterId = u64;
// Counts the changes to the open chapters, undo and redo included. It only goes up.
using Revision = u64;

// Who made a change. An empty id is the person at the window.
struct EditOrigin {
    std::string id;
    std::string name;

    [[nodiscard]] auto is_person() const noexcept -> bool {
        return id.empty();
    }
    [[nodiscard]] auto operator==(const EditOrigin&) const -> bool = default;
};

struct RenameChapter {
    ChapterId id {0};
    std::string name;
};

// Moves one edge, and the neighbour's edge with it when they are one cut, as in the window.
struct MoveChapterEdge {
    ChapterId id {0};
    ChapterEdge edge {ChapterEdge::Start};
    u64 milliseconds {0};
};

// Splits the chapter that contains the time. An empty name numbers the second half after the first.
struct SplitChapter {
    u64 milliseconds {0};
    std::string name;
};

struct RemoveChapter {
    ChapterId id {0};
};

// Puts a chapter into a gap, in order of time.
struct AddChapter {
    ChapterSegment chapter;
};

struct ReplaceChapters {
    std::vector<ChapterSegment> chapters;
};

using ChapterOperation =
    std::variant<RenameChapter, MoveChapterEdge, SplitChapter, RemoveChapter, AddChapter, ReplaceChapters>;

// Several operations that all apply or none do. They are one step of the undo history.
struct ChapterBatch {
    // The revision the author last read. The batch is refused when a chapter it touches has changed since.
    Revision base_revision {0};
    EditOrigin origin;
    std::string label;
    std::vector<ChapterOperation> operations;
    // Choose the first chapter the batch touched, so the window shows it.
    bool select_touched {false};
};

enum class BatchStatus : u8 {
    Applied = 0,
    // Every operation was valid and none changed anything. The revision stays.
    Unchanged = 1,
    // Something the batch depends on changed after base_revision.
    Conflict = 2,
    Invalid = 3,
};

struct BatchResult {
    BatchStatus status {BatchStatus::Invalid};
    // The revision after the call, whatever its outcome.
    Revision revision {0};
    // What the batch changed or named, for Applied and Conflict.
    std::vector<ChapterId> touched;
    // For Conflict: the touched chapters that changed after base_revision.
    std::vector<ChapterId> changed_since;
    // For Invalid: the operation that failed, when one did.
    std::optional<size_t> operation;
    std::string message;

    [[nodiscard]] auto ok() const noexcept -> bool {
        return status == BatchStatus::Applied || status == BatchStatus::Unchanged;
    }
};

struct ChangeRecord {
    Revision revision {0};
    EditOrigin origin;
    std::string label;
};

// The open chapters with their ids, their revision and every step back.
//
// The person's own edits always apply: the views show the newest state and act on it. Everyone else edits through
// apply(ChapterBatch), which refuses a batch that would write over a change its author has not seen.
class ChapterHistory final {
public:
    // Steps kept. The oldest goes first.
    static constexpr auto maximum_steps = size_t {1000};
    static constexpr auto maximum_change_records = size_t {200};
    static constexpr auto no_gesture = 0;

    // Starts over with other chapters. The steps of the old ones are gone and the revision goes up.
    auto open(std::vector<ChapterSegment> chapters, u64 duration_ms) -> void;
    auto set_rules(u64 minimum_length_ms, u8 maximum_chapters) -> void;

    [[nodiscard]] auto chapters() const noexcept -> const std::vector<ChapterSegment>&;
    [[nodiscard]] auto ids() const noexcept -> const std::vector<ChapterId>&;
    [[nodiscard]] auto selected() const noexcept -> int;
    [[nodiscard]] auto revision() const noexcept -> Revision;
    // The revision open() made. A batch based on an earlier one was meant for another video.
    [[nodiscard]] auto opened_revision() const noexcept -> Revision;
    [[nodiscard]] auto duration_ms() const noexcept -> u64;
    [[nodiscard]] auto minimum_length_ms() const noexcept -> u64;
    [[nodiscard]] auto index_of(ChapterId id) const -> std::optional<size_t>;

    // Choosing a chapter is not a change.
    auto select(int index) -> bool;

    // An edit by the person at the window. `ids` names the chapters in `chapters`; 0 stands for a new one. Edits that
    // share a gesture become one step. Returns false when nothing changed.
    auto edit(std::string label,
        std::vector<ChapterSegment> chapters,
        std::vector<ChapterId> ids,
        int selected,
        int gesture = no_gesture) -> bool;
    [[nodiscard]] auto apply(const ChapterBatch& batch) -> BatchResult;

    [[nodiscard]] auto can_undo() const noexcept -> bool;
    [[nodiscard]] auto can_redo() const noexcept -> bool;
    // The step that undo() takes back, and the one redo() brings back.
    [[nodiscard]] auto undo_step() const -> const ChangeRecord*;
    [[nodiscard]] auto redo_step() const -> const ChangeRecord*;
    auto undo(const EditOrigin& by = {}) -> bool;
    auto redo() -> bool;

    // Clean means that everything is saved or exported.
    [[nodiscard]] auto is_clean() const noexcept -> bool;
    auto set_clean() -> void;

    // The changes after `revision`, oldest first. Only the last ones are kept.
    [[nodiscard]] auto changes_since(Revision revision) const -> std::vector<ChangeRecord>;
    // The chapters that hold an edit of the person which was not undone, in no order.
    [[nodiscard]] auto edited_by_person() const -> std::vector<ChapterId>;

private:
    struct Snapshot {
        std::vector<ChapterSegment> chapters;
        std::vector<ChapterId> ids;
        int selected {-1};
    };
    using SnapshotPointer = std::shared_ptr<const Snapshot>;
    struct Step {
        ChangeRecord record;
        SnapshotPointer before;
        SnapshotPointer after;
        int gesture {no_gesture};
    };

    auto show(SnapshotPointer next, const EditOrigin& origin, const std::string& label) -> void;
    auto push(SnapshotPointer next, ChangeRecord record, int gesture) -> void;
    // An empty result means the operation is done; otherwise it says what is wrong.
    [[nodiscard]] auto perform(
        const ChapterOperation& operation, Snapshot& next, std::vector<ChapterId>& named) -> std::string;
    [[nodiscard]] auto changed_after(ChapterId id, Revision revision) const -> bool;

    SnapshotPointer current_ {std::make_shared<const Snapshot>()};
    std::deque<Step> steps_;
    // Steps before this index are done; the rest can be redone.
    size_t position_ {0};
    std::optional<size_t> clean_position_ {0};
    // When each chapter last changed, removed ones included.
    std::unordered_map<ChapterId, Revision> changed_in_;
    std::deque<ChangeRecord> changes_;
    ChapterId last_id_ {0};
    Revision revision_ {0};
    Revision opened_revision_ {0};
    u64 duration_ms_ {0};
    u64 minimum_length_ms_ {1000};
    u8 maximum_chapters_ {255};
};

} // namespace vidchopper
