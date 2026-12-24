#include "qt/ui/filmstrip.hpp"

#include "core/frame_time.hpp"
#include "qt/services/chapter_document.hpp"
#include "qt/services/still_loader.hpp"
#include "qt/theme.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto film_height = 64;
constexpr auto handle_overhang = 4;
constexpr auto handle_reach = 9;
// Pictures after the first one of a chapter sit on a fixed grid over the video, so moving a cut asks for one new
// picture instead of a whole row.
constexpr auto grid_steps = u64 {60};

} // namespace

Filmstrip::Filmstrip(ChapterDocument& document, StillLoader& loader, QWidget* parent)
    : QWidget(parent)
    , document_ {document}
    , loader_ {loader} {
    setMouseTracking(true);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName("Filmstrip");
    setAccessibleDescription("The chapters on the video. Left and Right choose a chapter.");
    settle_timer_.setSingleShot(true);
    settle_timer_.setInterval(150);
    connect(&settle_timer_, &QTimer::timeout, this, &Filmstrip::request_thumbnails);
    connect(&document_, &ChapterDocument::changed, this, [this]() {
        settle_timer_.start();
        update();
    });
    connect(&document_, &ChapterDocument::selection_changed, this, [this]() { update(); });
    connect(&loader_, &StillLoader::thumbnails_changed, this, [this]() { update(); });
}

auto Filmstrip::set_locked(const bool locked) -> void {
    // Every edit asks for this, also the ones a drag makes. Only a change may end the drag.
    if (locked == locked_) {
        return;
    }
    locked_ = locked;
    end_drag();
    unsetCursor();
}

auto Filmstrip::set_agent_marks(std::vector<ChapterId> marks) -> void {
    agent_marks_ = std::move(marks);
    update();
}

auto Filmstrip::end_drag() -> void {
    if (drag_.has_value()) {
        drag_.reset();
        document_.set_held(false);
    }
}

auto Filmstrip::sizeHint() const -> QSize {
    return {theme::scaled(640), theme::scaled(film_height + 2 * handle_overhang)};
}

auto Filmstrip::minimumSizeHint() const -> QSize {
    return {theme::scaled(200), sizeHint().height()};
}

auto Filmstrip::film_rect() const -> QRectF {
    const auto overhang = static_cast<qreal>(theme::scaled(handle_overhang));
    return QRectF {rect()}.adjusted(0, overhang, 0, -overhang);
}

auto Filmstrip::x_of(const u64 milliseconds) const -> qreal {
    const QRectF film = film_rect();
    const auto duration = static_cast<qreal>((std::max)(document_.duration_ms(), u64 {1}));
    return film.left() + film.width() * static_cast<qreal>(milliseconds) / duration;
}

auto Filmstrip::time_at(const qreal x) const -> u64 {
    const QRectF film = film_rect();
    const qreal share = std::clamp((x - film.left()) / (std::max)(film.width(), 1.0), 0.0, 1.0);
    return static_cast<u64>(std::llround(share * static_cast<qreal>(document_.duration_ms())));
}

auto Filmstrip::cut_at(const qreal x) const -> std::optional<int> {
    auto best = std::optional<int> {};
    auto best_distance = static_cast<qreal>(theme::scaled(handle_reach));
    for (auto index = 1; index < document_.count(); ++index) {
        const auto position = static_cast<size_t>(index);
        if (!edge_is_shared(document_.chapters(), position, ChapterEdge::Start)) {
            continue;
        }
        const qreal distance = std::abs(x_of(document_.chapters()[position].start_ms) - x);
        // The chosen chapter's own cut wins when two are close together.
        if (distance < best_distance || (distance == best_distance && index == document_.selected())) {
            best = index;
            best_distance = distance;
        }
    }
    return best;
}

auto Filmstrip::tile_frames(const int chapter) const -> QList<u64> {
    const ChapterSegment& segment = document_.chapters()[static_cast<size_t>(chapter)];
    auto frames = QList<u64> {};
    if (segment.end_ms <= segment.start_ms) {
        return frames;
    }
    const FrameRate rate = document_.frame_rate();
    const qreal tile_width = film_rect().height() * loader_.picture_shape();
    const qreal width = x_of(segment.end_ms) - x_of(segment.start_ms);
    const u64 grid = (std::max)(document_.duration_ms() / grid_steps, u64 {1});
    const auto count = static_cast<int>(std::ceil(width / (std::max)(tile_width, 1.0)));
    for (auto tile = 0; tile < (std::max)(count, 1); ++tile) {
        if (tile == 0) {
            frames.push_back(frame_at_or_after(segment.start_ms, rate));
            continue;
        }
        const u64 time = time_at(x_of(segment.start_ms) + tile_width * tile);
        const u64 on_grid = ((time + grid / 2) / grid) * grid;
        const bool inside = on_grid > segment.start_ms && on_grid < segment.end_ms;
        frames.push_back(frame_at_or_after(inside ? on_grid : time, rate));
    }
    return frames;
}

auto Filmstrip::request_thumbnails() -> void {
    if (document_.count() == 0 || width() == 0) {
        return;
    }
    // First pictures first: they say what each chapter is.
    auto first = QList<u64> {};
    auto rest = QList<u64> {};
    for (auto index = 0; index < document_.count(); ++index) {
        const QList<u64> frames = tile_frames(index);
        if (!frames.isEmpty()) {
            first.push_back(frames.front());
            rest.append(frames.sliced(1));
        }
    }
    loader_.request_thumbnails(first + rest);
}

auto Filmstrip::nearest_thumbnail(const u64 frame, const u64 first, const u64 end) const -> QImage {
    if (const QImage exact = loader_.thumbnail(frame); !exact.isNull()) {
        return exact;
    }
    // While the right picture is on its way, another one from the same chapter; never one from beyond a cut.
    const u64 grid = (std::max)(document_.duration_ms() / grid_steps, u64 {1});
    const FrameRate rate = document_.frame_rate();
    for (auto step = u64 {0}; step <= grid_steps; ++step) {
        const u64 candidate = frame_at_or_after(step * grid, rate);
        if (candidate >= first && candidate < end) {
            if (const QImage image = loader_.thumbnail(candidate); !image.isNull()) {
                return image;
            }
        }
    }
    return {};
}

void Filmstrip::paintEvent(QPaintEvent* event) {
    static_cast<void>(event);
    auto painter = QPainter {this};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF film = film_rect();
    const auto radius = static_cast<qreal>(theme::scaled(6));
    auto outline = QPainterPath {};
    outline.addRoundedRect(film, radius, radius);
    painter.save();
    painter.setClipPath(outline);
    painter.fillRect(film, Qt::black);

    const qreal tile_width = film.height() * loader_.picture_shape();
    const FrameRate rate = document_.frame_rate();
    auto chosen_rect = QRectF {};
    for (auto index = 0; index < document_.count(); ++index) {
        const ChapterSegment& segment = document_.chapters()[static_cast<size_t>(index)];
        if (segment.end_ms <= segment.start_ms) {
            continue;
        }
        const auto block =
            QRectF {QPointF {x_of(segment.start_ms), film.top()}, QPointF {x_of(segment.end_ms), film.bottom()}};
        painter.save();
        painter.setClipRect(block, Qt::IntersectClip);
        painter.fillRect(block, theme::raised);
        const u64 first = frame_at_or_after(segment.start_ms, rate);
        const u64 end = frame_at_or_after(segment.end_ms, rate);
        const QList<u64> frames = tile_frames(index);
        for (auto tile = qsizetype {0}; tile < frames.size(); ++tile) {
            const QImage image = nearest_thumbnail(frames[tile], first, end);
            if (!image.isNull()) {
                painter.drawImage(
                    QRectF {
                        block.left() + tile_width * static_cast<qreal>(tile), film.top(), tile_width, film.height()},
                    image);
            }
        }
        if (index != document_.selected()) {
            painter.fillRect(block, QColor {0, 0, 0, 140});
        } else {
            chosen_rect = block;
        }
        if (std::ranges::find(agent_marks_, document_.ids()[static_cast<size_t>(index)]) != agent_marks_.end()) {
            const auto mark = static_cast<qreal>(theme::scaled(4));
            painter.fillRect(QRectF {block.left(), block.bottom() - mark, block.width(), mark}, theme::agent);
        }
        painter.restore();
    }
    painter.restore();

    if (!chosen_rect.isNull()) {
        const auto border = static_cast<qreal>(theme::scaled(2));
        painter.setPen(QPen {theme::accent_text, border});
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(
            chosen_rect.adjusted(border / 2, border / 2, -border / 2, -border / 2), radius / 2, radius / 2);
    }

    for (auto index = 1; index < document_.count(); ++index) {
        const auto position = static_cast<size_t>(index);
        if (!edge_is_shared(document_.chapters(), position, ChapterEdge::Start)) {
            continue;
        }
        const bool chosen = index == document_.selected();
        const bool active = hovered_cut_ == index || (drag_.has_value() && drag_->chapter == index);
        const auto width = static_cast<qreal>(theme::scaled(chosen || active ? 4 : 2));
        const auto line =
            QRectF {x_of(document_.chapters()[position].start_ms) - width / 2, 0, width, static_cast<qreal>(height())};
        painter.setPen(QPen {QColor {0, 0, 0, 110}, 1});
        painter.setBrush(chosen ? theme::accent_text : theme::text);
        painter.drawRoundedRect(line, width / 2, width / 2);
    }

    if (hasFocus() && shows_focus_) {
        painter.setPen(QPen {theme::accent_text, 1});
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }
}

void Filmstrip::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    settle_timer_.start();
}

void Filmstrip::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        return;
    }
    const qreal x = event->position().x();
    if (const std::optional<int> cut = cut_at(x); cut.has_value() && !locked_) {
        const u64 start = document_.chapters()[static_cast<size_t>(*cut)].start_ms;
        drag_ = Drag {.chapter = *cut, .gesture = document_.next_gesture(), .offset = x - x_of(start)};
        document_.set_held(true);
        document_.select(*cut);
        return;
    }
    const u64 time = time_at(x);
    for (auto index = 0; index < document_.count(); ++index) {
        const ChapterSegment& segment = document_.chapters()[static_cast<size_t>(index)];
        if (time >= segment.start_ms && time < segment.end_ms) {
            document_.select(index);
            return;
        }
    }
}

void Filmstrip::mouseMoveEvent(QMouseEvent* event) {
    const qreal x = event->position().x();
    if (drag_.has_value()) {
        const u64 time = time_at(x - drag_->offset);
        const FrameRate rate = document_.frame_rate();
        document_.move_cut(
            drag_->chapter, ChapterEdge::Start, frame_start_ms(frame_at_or_after(time, rate), rate), drag_->gesture);
        return;
    }
    const std::optional<int> cut = locked_ ? std::nullopt : cut_at(x);
    if (cut != hovered_cut_) {
        hovered_cut_ = cut;
        if (cut.has_value()) {
            setCursor(Qt::SplitHCursor);
        } else {
            unsetCursor();
        }
        update();
    }
}

void Filmstrip::mouseReleaseEvent(QMouseEvent* event) {
    static_cast<void>(event);
    end_drag();
    update();
}

void Filmstrip::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    hovered_cut_.reset();
    update();
}

void Filmstrip::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    end_drag();
}

void Filmstrip::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    shows_focus_ = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason;
    update();
}

void Filmstrip::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
        document_.select(document_.selected() + (event->key() == Qt::Key_Left ? -1 : 1));
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace vidchopper
