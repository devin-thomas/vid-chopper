#pragma once

#include "core/chapter_edit.hpp"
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
    };

    explicit ChapterRow(QWidget* parent);

    auto show_content(const Content& content, const TimeText& times, const QString& widest_time) -> void;

signals:
    void chosen();
    void renamed(const QString& name);
    void time_entered(ChapterEdge edge, const QString& text);
    void remove_requested();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    auto show_clip_state(const Content& content) -> void;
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
    bool can_remove_ {false};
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

signals:
    void remove_requested(int index);

private:
    auto sync() -> void;
    auto add_row() -> void;
    [[nodiscard]] auto time_text() const -> TimeText;

    ChapterDocument& document_;
    QVBoxLayout* rows_layout_ {nullptr};
    std::vector<ChapterRow*> rows_;
    std::vector<ChapterProblem> problems_;
    std::vector<ClipState> clips_;
    TimestampDisplayMode mode_ {TimestampDisplayMode::Milliseconds};
    int working_percent_ {0};
    bool locked_ {false};
};

} // namespace vidchopper
