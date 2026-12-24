#pragma once

#include "core/chapter_history.hpp"
#include "qt/services/export_coordinator.hpp"
#include "qt/ui/time_text.hpp"

#include <QFrame>
#include <QScrollArea>

#include <vector>

class QLabel;
class QToolButton;
class QVBoxLayout;

namespace vidchopper {

class ChapterDocument;
class InlineEdit;
class TextLabel;

// One chapter: its name across the whole width, its times under it, and what is wrong with it, if anything.
class ChapterRow final : public QFrame {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ChapterRow)

public:
    struct Content {
        int number {0};
        ChapterSegment chapter;
        bool chosen {false};
        bool locked {false};
        bool removable {true};
        std::optional<ChapterProblem> problem;
        // Set while and after an export.
        std::optional<ClipState> clip;
        int percent {0};

        [[nodiscard]] auto operator==(const Content&) const -> bool = default;
    };

    explicit ChapterRow(QWidget* parent);

    // The chapter this row shows. 0 while the row is spare.
    [[nodiscard]] auto chapter_id() const noexcept -> ChapterId;
    auto set_chapter_id(ChapterId id) -> void;
    // Marks a change that an agent made.
    auto set_agent_mark(bool marked) -> void;
    // In the order Tab takes.
    [[nodiscard]] auto tab_stops() const -> std::vector<QWidget*>;

    auto show_content(const Content& content, const TimeText& times, const QString& widest_time) -> void;

signals:
    void chosen();
    void renamed(const QString& name);
    void time_entered(ChapterEdge edge, const QString& text);
    void remove_requested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    auto show_clip_state(const Content& content) -> void;
    // The columns have the same width in every row.
    auto fit_columns() -> void;
    auto update_remove_button() -> void;

    TextLabel* number_ {nullptr};
    InlineEdit* name_ {nullptr};
    InlineEdit* start_ {nullptr};
    InlineEdit* end_ {nullptr};
    TextLabel* length_ {nullptr};
    QToolButton* remove_ {nullptr};
    QWidget* clip_ {nullptr};
    QLabel* clip_icon_ {nullptr};
    TextLabel* clip_text_ {nullptr};
    TextLabel* problem_ {nullptr};
    bool chosen_ {false};
    // What show_content() drew last. With 255 chapters, drawing only what changed is what makes an edit feel instant.
    std::optional<Content> shown_;
    QString shown_width_;
    int shown_zoom_ {0};
    ChapterId chapter_id_ {0};
    bool can_remove_ {false};
    bool agent_mark_ {false};
};

class ChapterList final : public QScrollArea {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ChapterList)

public:
    explicit ChapterList(ChapterDocument& document, QWidget* parent = nullptr);

    auto set_display_mode(TimestampDisplayMode mode) -> void;
    auto set_problems(std::vector<ChapterProblem> problems) -> void;
    // `working_percent` is how much of the clip being written is done.
    auto set_clips(const std::vector<ClipState>& clips, int working_percent, bool locked) -> void;
    // Chapters an agent just changed.
    auto set_agent_marks(std::vector<ChapterId> marks) -> void;

signals:
    void remove_requested(int index);

private:
    auto sync() -> void;
    [[nodiscard]] auto new_row() -> ChapterRow*;
    // Gives every chapter its row, and keeps the row of a chapter that stays.
    auto match_rows() -> void;
    [[nodiscard]] auto time_text() const -> TimeText;

    ChapterDocument& document_;
    QVBoxLayout* rows_layout_ {nullptr};
    // One for each chapter, in order, then the spare ones.
    std::vector<ChapterRow*> rows_;
    std::vector<ChapterId> agent_marks_;
    std::vector<ChapterProblem> problems_;
    std::vector<ClipState> clips_;
    TimestampDisplayMode mode_ {TimestampDisplayMode::Milliseconds};
    int working_percent_ {0};
    bool locked_ {false};
};

} // namespace vidchopper
