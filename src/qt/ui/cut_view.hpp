#pragma once

#include "core/chapter_history.hpp"
#include "qt/ui/time_text.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QPixmap>
#include <QWidget>

#include <optional>
#include <vector>

class QPushButton;
class QToolButton;

namespace vidchopper {

class ChapterDocument;
class InlineEdit;
class StillLoader;
class TextLabel;

// One picture, as large as it fits in its own shape.
class FrameView final : public QWidget {
public:
    explicit FrameView(QWidget* parent);

    // `waiting` fades a picture that stands in for one still being read.
    auto show_picture(const QImage& image, double shape, const QString& message, bool waiting = false) -> void;
    [[nodiscard]] auto shows_picture() const noexcept -> bool;

    [[nodiscard]] auto sizeHint() const -> QSize override;
    [[nodiscard]] auto minimumSizeHint() const -> QSize override;
    [[nodiscard]] auto hasHeightForWidth() const -> bool override;
    [[nodiscard]] auto heightForWidth(int width) const -> int override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QImage image_;
    QString message_;
    double shape_ {16.0 / 9.0};
    bool waiting_ {false};
};

// The frames beside the cut. A click puts the cut in front of that frame.
class FrameRow final : public QWidget {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(FrameRow)

public:
    static constexpr auto frames_each_side = 6;

    FrameRow(StillLoader& loader, QWidget* parent);

    // Fades the side that is not part of the chosen chapter: the frames before the cut, or the ones after it.
    auto show_cut(u64 frame, u64 frame_count, bool dim_before) -> void;
    auto set_locked(bool locked) -> void;

    [[nodiscard]] auto sizeHint() const -> QSize override;

signals:
    void frame_chosen(quint64 frame);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    [[nodiscard]] auto tile_rect(int tile) const -> QRectF;
    [[nodiscard]] auto tile_at(const QPointF& position) const -> int;
    [[nodiscard]] auto frame_of(int tile) const -> std::optional<u64>;
    [[nodiscard]] auto small_picture(u64 frame, const QSize& size) -> QPixmap;

    StillLoader& loader_;
    QHash<u64, QPixmap> small_pictures_;
    QSize small_size_;
    u64 frame_ {0};
    u64 frame_count_ {0};
    int hovered_ {-1};
    bool dim_before_ {true};
    bool locked_ {false};
};

// The last frame before a cut beside the first frame after it, with everything that moves the cut.
class CutView final : public QWidget {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(CutView)

public:
    CutView(ChapterDocument& document, StillLoader& loader, QWidget* parent = nullptr);

    auto set_display_mode(TimestampDisplayMode mode) -> void;
    auto set_locked(bool locked) -> void;
    auto show_edge(ChapterEdge edge) -> void;
    auto step(int frames) -> void;

    [[nodiscard]] auto edge() const noexcept -> ChapterEdge;
    [[nodiscard]] auto shows_pictures() const noexcept -> bool;

private:
    [[nodiscard]] auto is_typing() const -> bool;
    [[nodiscard]] auto cut_frame() const -> u64;
    [[nodiscard]] auto frame_count() const -> u64;
    auto choose_frame(u64 frame) -> void;
    auto choose_edge_for_selection() -> void;
    auto refresh() -> void;

    ChapterDocument& document_;
    StillLoader& loader_;
    TextLabel* heading_ {nullptr};
    QPushButton* start_button_ {nullptr};
    QPushButton* end_button_ {nullptr};
    FrameView* before_ {nullptr};
    FrameView* after_ {nullptr};
    TextLabel* before_name_ {nullptr};
    TextLabel* after_name_ {nullptr};
    TextLabel* before_time_ {nullptr};
    TextLabel* after_time_ {nullptr};
    InlineEdit* time_ {nullptr};
    std::vector<QToolButton*> step_buttons_;
    FrameRow* frames_ {nullptr};
    TextLabel* failure_ {nullptr};
    QElapsedTimer last_step_;
    int gesture_ {0};
    // The cut whose time is being typed. The view can move on to another one before the typing is done.
    ChapterId typed_chapter_ {0};
    ChapterEdge typed_edge_ {ChapterEdge::Start};
    TimestampDisplayMode mode_ {TimestampDisplayMode::Milliseconds};
    // What the person last chose, and what is shown: the first chapter shows its end, because nothing is before it.
    ChapterEdge preferred_edge_ {ChapterEdge::Start};
    ChapterEdge edge_ {ChapterEdge::Start};
    bool locked_ {false};
};

} // namespace vidchopper
