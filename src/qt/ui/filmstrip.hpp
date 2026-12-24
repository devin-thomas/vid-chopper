#pragma once

#include "core/chapter_history.hpp"

#include <QTimer>
#include <QWidget>

#include <optional>
#include <vector>

namespace vidchopper {

class ChapterDocument;
class StillLoader;

// The whole video as a strip of small pictures, one block per chapter. A click chooses a chapter; the line between
// two chapters drags their cut. Parts that belong to no chapter are black: they are not exported.
class Filmstrip final : public QWidget {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(Filmstrip)

public:
    Filmstrip(ChapterDocument& document, StillLoader& loader, QWidget* parent = nullptr);

    auto set_locked(bool locked) -> void;
    // Chapters an agent just changed.
    auto set_agent_marks(std::vector<ChapterId> marks) -> void;

    [[nodiscard]] auto sizeHint() const -> QSize override;
    [[nodiscard]] auto minimumSizeHint() const -> QSize override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;

private:
    struct Drag {
        int chapter {0};
        int gesture {0};
        // Where in the handle it was picked up, so the cut does not jump to the pointer.
        qreal offset {0.0};
        bool moved {false};
    };

    [[nodiscard]] auto film_rect() const -> QRectF;
    [[nodiscard]] auto x_of(u64 milliseconds) const -> qreal;
    [[nodiscard]] auto time_at(qreal x) const -> u64;
    // The chapter whose start is the cut under this position.
    [[nodiscard]] auto cut_at(qreal x) const -> std::optional<int>;
    [[nodiscard]] auto tile_frames(int chapter) const -> QList<u64>;
    [[nodiscard]] auto nearest_thumbnail(u64 frame, u64 first, u64 end) const -> QImage;
    auto request_thumbnails() -> void;
    auto end_drag() -> void;

    ChapterDocument& document_;
    StillLoader& loader_;
    QTimer settle_timer_;
    std::optional<Drag> drag_;
    std::optional<int> hovered_cut_;
    std::vector<ChapterId> agent_marks_;
    bool locked_ {false};
    // Reached with Tab, so the outline helps. After a click or on opening a video it would only be noise.
    bool shows_focus_ {false};
};

} // namespace vidchopper
