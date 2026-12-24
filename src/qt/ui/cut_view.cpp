#include "qt/ui/cut_view.hpp"

#include "core/frame_time.hpp"
#include "qt/path_utils.hpp"
#include "qt/services/chapter_document.hpp"
#include "qt/services/still_loader.hpp"
#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"

#include <QButtonGroup>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace vidchopper {

namespace {

// Steps that follow each other this closely are one undo step.
constexpr auto step_run_ms = 800;
// How strongly a picture shows while it stands in for the right one.
constexpr auto waiting_opacity = 0.45;

[[nodiscard]] auto fitted(const QRectF& space, const double shape) -> QRectF {
    auto size = QSizeF {space.width(), space.width() / shape};
    if (size.height() > space.height()) {
        size = QSizeF {space.height() * shape, space.height()};
    }
    return QRectF {QPointF {space.center().x() - size.width() / 2, space.center().y() - size.height() / 2}, size};
}

} // namespace

FrameView::FrameView(QWidget* parent)
    : QWidget(parent) {
    auto policy = QSizePolicy {QSizePolicy::Expanding, QSizePolicy::Preferred};
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
}

auto FrameView::show_picture(
    const QImage& image, const double shape, const QString& message, const bool waiting) -> void {
    image_ = image;
    waiting_ = waiting;
    message_ = message;
    if (shape != shape_) {
        shape_ = shape;
        updateGeometry();
    }
    update();
}

auto FrameView::shows_picture() const noexcept -> bool {
    return !image_.isNull();
}

auto FrameView::sizeHint() const -> QSize {
    return {theme::scaled(360), heightForWidth(theme::scaled(360))};
}

auto FrameView::minimumSizeHint() const -> QSize {
    return {theme::scaled(80), theme::scaled(60)};
}

auto FrameView::hasHeightForWidth() const -> bool {
    return true;
}

auto FrameView::heightForWidth(const int width) const -> int {
    return static_cast<int>(static_cast<double>(width) / shape_);
}

void FrameView::paintEvent(QPaintEvent* event) {
    static_cast<void>(event);
    auto painter = QPainter {this};
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF space = fitted(rect(), shape_);
    if (!image_.isNull()) {
        // Halving steps would be sharper still, but these pictures are at most about twice the space.
        painter.setOpacity(waiting_ ? waiting_opacity : 1.0);
        painter.drawImage(space, image_);
        return;
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme::raised);
    painter.drawRoundedRect(space, theme::scaled(4), theme::scaled(4));
    painter.setPen(theme::faint_text);
    painter.drawText(space, Qt::AlignCenter | Qt::TextWordWrap, message_);
}

FrameRow::FrameRow(StillLoader& loader, QWidget* parent)
    : QWidget(parent)
    , loader_ {loader} {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName("Frames beside the cut");
    connect(&loader_, &StillLoader::pictures_changed, this, [this]() { update(); });
}

auto FrameRow::show_cut(const u64 frame, const u64 frame_count, const bool dim_before) -> void {
    frame_ = frame;
    frame_count_ = frame_count;
    dim_before_ = dim_before;
    update();
}

auto FrameRow::set_locked(const bool locked) -> void {
    locked_ = locked;
    update();
}

auto FrameRow::sizeHint() const -> QSize {
    return {theme::scaled(400), theme::scaled(56)};
}

auto FrameRow::tile_rect(const int tile) const -> QRectF {
    constexpr auto count = 2 * frames_each_side;
    const auto gap = static_cast<qreal>(theme::scaled(4));
    const auto cut_gap = static_cast<qreal>(theme::scaled(10));
    const auto overhang = static_cast<qreal>(theme::scaled(3));
    const qreal tile_width = (static_cast<qreal>(width()) - gap * (count - 2) - cut_gap) / count;
    const qreal left = (tile_width + gap) * tile + (tile >= frames_each_side ? cut_gap - gap : 0.0);
    return {left, overhang, tile_width, static_cast<qreal>(height()) - 2 * overhang};
}

auto FrameRow::tile_at(const QPointF& position) const -> int {
    for (auto tile = 0; tile < 2 * frames_each_side; ++tile) {
        if (tile_rect(tile).contains(position)) {
            return tile;
        }
    }
    return -1;
}

auto FrameRow::frame_of(const int tile) const -> std::optional<u64> {
    const auto position = static_cast<i64>(frame_) + tile - frames_each_side;
    if (tile < 0 || position < 0 || position >= static_cast<i64>(frame_count_)) {
        return std::nullopt;
    }
    return static_cast<u64>(position);
}

auto FrameRow::small_picture(const u64 frame, const QSize& size) -> QPixmap {
    if (size != small_size_) {
        small_pictures_.clear();
        small_size_ = size;
    }
    if (const auto found = small_pictures_.constFind(frame); found != small_pictures_.constEnd()) {
        return *found;
    }
    const QImage image = loader_.picture(frame);
    if (image.isNull()) {
        return {};
    }
    if (small_pictures_.size() > 200) {
        small_pictures_.clear();
    }
    const auto pixmap = QPixmap::fromImage(
        image.scaled(size * devicePixelRatioF(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
    small_pictures_.insert(frame, pixmap);
    return pixmap;
}

void FrameRow::paintEvent(QPaintEvent* event) {
    static_cast<void>(event);
    auto painter = QPainter {this};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto radius = static_cast<qreal>(theme::scaled(4));
    for (auto tile = 0; tile < 2 * frames_each_side; ++tile) {
        const std::optional<u64> frame = frame_of(tile);
        if (!frame.has_value()) {
            continue;
        }
        const QRectF space = tile_rect(tile);
        const bool before = tile < frames_each_side;
        const bool dimmed = before == dim_before_;
        const double opacity = locked_ ? 0.4 : (dimmed && tile != hovered_ ? 0.55 : 1.0);
        painter.setOpacity(opacity);
        auto outline = QPainterPath {};
        outline.addRoundedRect(space, radius, radius);
        painter.save();
        painter.setClipPath(outline);
        painter.fillRect(space, theme::raised);
        QPixmap picture = small_picture(*frame, space.size().toSize());
        if (const std::optional<u64> cut = loader_.last_read_cut(); picture.isNull() && cut.has_value()) {
            const i64 stand_in = static_cast<i64>(*cut) + tile - frames_each_side;
            picture = stand_in < 0 ? QPixmap {} : small_picture(static_cast<u64>(stand_in), space.size().toSize());
            painter.setOpacity(opacity * waiting_opacity);
        }
        if (!picture.isNull()) {
            const auto shown = QSizeF {picture.size()}.scaled(space.size(), Qt::KeepAspectRatioByExpanding);
            painter.drawPixmap(
                QRectF {
                    QPointF {space.center().x() - shown.width() / 2, space.center().y() - shown.height() / 2}, shown},
                picture,
                QRectF {picture.rect()});
        }
        painter.restore();
        if (tile == hovered_ && !locked_) {
            painter.setPen(QPen {theme::accent_text, 1.5});
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(space.adjusted(0.75, 0.75, -0.75, -0.75), radius, radius);
        }
    }
    painter.setOpacity(locked_ ? 0.4 : 1.0);
    const qreal middle = (tile_rect(frames_each_side - 1).right() + tile_rect(frames_each_side).left()) / 2;
    const auto width = static_cast<qreal>(theme::scaled(4));
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme::accent_text);
    painter.drawRoundedRect(QRectF {middle - width / 2, 0, width, static_cast<qreal>(height())}, width / 2, width / 2);
}

void FrameRow::mousePressEvent(QMouseEvent* event) {
    const std::optional<u64> frame = frame_of(tile_at(event->position()));
    if (event->button() == Qt::LeftButton && !locked_ && frame.has_value()) {
        emit frame_chosen(*frame);
    }
}

void FrameRow::mouseMoveEvent(QMouseEvent* event) {
    const int tile = frame_of(tile_at(event->position())).has_value() ? tile_at(event->position()) : -1;
    if (tile != hovered_) {
        hovered_ = tile;
        setToolTip(tile < 0 || locked_ ? QString {} : QStringLiteral("Put the cut before this frame"));
        update();
    }
}

void FrameRow::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    hovered_ = -1;
    update();
}

CutView::CutView(ChapterDocument& document, StillLoader& loader, QWidget* parent)
    : QWidget(parent)
    , document_ {document}
    , loader_ {loader} {
    auto* layout = new QVBoxLayout {this};
    layout->setContentsMargins(theme::scaled(16), theme::scaled(8), theme::scaled(16), theme::scaled(12));
    layout->setSpacing(theme::scaled(10));

    auto* top = new QHBoxLayout {};
    heading_ = new TextLabel {{}, {.strong = true, .elide = Qt::ElideRight}, this};
    top->addWidget(heading_, 1);
    auto* segments = new QFrame {this};
    segments->setObjectName("Segments");
    auto* segments_layout = new QHBoxLayout {segments};
    segments_layout->setContentsMargins(theme::scaled(3), theme::scaled(3), theme::scaled(3), theme::scaled(3));
    segments_layout->setSpacing(0);
    start_button_ = make_button("Start", ButtonKind::Segment, segments);
    end_button_ = make_button("End", ButtonKind::Segment, segments);
    auto* group = new QButtonGroup {this};
    for (QPushButton* button : {start_button_, end_button_}) {
        button->setCheckable(true);
        group->addButton(button);
        segments_layout->addWidget(button);
    }
    connect(start_button_, &QPushButton::clicked, this, [this]() { show_edge(ChapterEdge::Start); });
    connect(end_button_, &QPushButton::clicked, this, [this]() { show_edge(ChapterEdge::End); });
    top->addWidget(segments);
    layout->addLayout(top);

    // One grid, so the two captions stay on one line when the pictures differ by a pixel.
    auto* pictures = new QGridLayout {};
    pictures->setHorizontalSpacing(theme::scaled(8));
    pictures->setVerticalSpacing(theme::scaled(6));
    pictures->setRowStretch(0, 1);
    pictures->setRowStretch(3, 1);
    const auto add_side = [this, pictures](
                              const int column, FrameView*& view, TextLabel*& name, TextLabel*& time) -> void {
        view = new FrameView {this};
        name = new TextLabel {{}, {.size = 0.92, .tone = "dim", .elide = Qt::ElideRight}, this};
        time = new TextLabel {{}, {.size = 0.92, .tone = "faint"}, this};
        auto* caption = new QHBoxLayout {};
        caption->setSpacing(theme::scaled(8));
        caption->addWidget(name, 1);
        caption->addWidget(time);
        pictures->addWidget(view, 1, column);
        pictures->addLayout(caption, 2, column);
        pictures->setColumnStretch(column, 1);
    };
    add_side(0, before_, before_name_, before_time_);
    add_side(1, after_, after_name_, after_time_);
    layout->addLayout(pictures, 1);

    failure_ = new TextLabel {{}, {.size = 0.92, .tone = "dim"}, this};
    failure_->setWordWrap(true);
    failure_->hide();
    layout->addWidget(failure_);

    auto* controls = new QHBoxLayout {};
    controls->setSpacing(theme::scaled(2));
    const auto add_step =
        [this, controls](const QString& icon, const QString& label, const QKeySequence& key, const int frames) -> void {
        QToolButton* button = make_icon_button(icon, label, this, key);
        button->setAutoRepeat(true);
        button->setAutoRepeatDelay(400);
        button->setAutoRepeatInterval(60);
        connect(button, &QToolButton::clicked, this, [this, frames]() { step(frames); });
        controls->addWidget(button);
        step_buttons_.push_back(button);
    };
    controls->addStretch(1);
    add_step("chevrons-left", "Back 10 frames", QKeySequence {Qt::Key_Less}, -10);
    add_step("chevron-left", "Back 1 frame", QKeySequence {Qt::Key_Comma}, -1);
    time_ = new InlineEdit {this};
    time_->setProperty("inline", false);
    time_->setAlignment(Qt::AlignCenter);
    time_->setAccessibleName("Cut time");
    controls->addWidget(time_);
    add_step("chevron-right", "Forward 1 frame", QKeySequence {Qt::Key_Period}, 1);
    add_step("chevrons-right", "Forward 10 frames", QKeySequence {Qt::Key_Greater}, 10);
    controls->addStretch(1);
    layout->addLayout(controls);

    frames_ = new FrameRow {loader_, this};
    layout->addWidget(frames_);

    connect(time_, &InlineEdit::committed, this, [this](const QString& text) {
        const auto times = TimeText {.mode = mode_, .frame_rate = document_.frame_rate()};
        if (const std::optional<u64> time = times.parse(text); time.has_value()) {
            document_.set_edge(document_.index_of(typed_chapter_), typed_edge_, *time);
        }
        time_->restore();
    });
    connect(time_, &InlineEdit::focused, this, [this]() {
        typed_chapter_ = document_.selected_id();
        typed_edge_ = edge_;
    });
    connect(frames_, &FrameRow::frame_chosen, this, &CutView::choose_frame);
    connect(&document_, &ChapterDocument::changed, this, &CutView::refresh);
    connect(&document_, &ChapterDocument::selection_changed, this, [this]() {
        choose_edge_for_selection();
        refresh();
    });
    connect(&loader_, &StillLoader::pictures_changed, this, &CutView::refresh);
}

auto CutView::edge() const noexcept -> ChapterEdge {
    return edge_;
}

auto CutView::shows_pictures() const noexcept -> bool {
    return before_->shows_picture() || after_->shows_picture();
}

auto CutView::set_display_mode(const TimestampDisplayMode mode) -> void {
    mode_ = mode;
    refresh();
}

auto CutView::set_locked(const bool locked) -> void {
    locked_ = locked;
    time_->setReadOnly(locked);
    for (QToolButton* button : step_buttons_) {
        button->setEnabled(!locked);
    }
    frames_->set_locked(locked);
}

auto CutView::show_edge(const ChapterEdge edge) -> void {
    preferred_edge_ = edge;
    edge_ = edge;
    refresh();
}

auto CutView::is_typing() const -> bool {
    return time_->hasFocus() && time_->isModified();
}

auto CutView::choose_edge_for_selection() -> void {
    edge_ = preferred_edge_;
    const int last = document_.count() - 1;
    if (last > 0 && document_.selected() == 0) {
        edge_ = ChapterEdge::End;
    } else if (last > 0 && document_.selected() == last) {
        edge_ = ChapterEdge::Start;
    }
}

auto CutView::cut_frame() const -> u64 {
    const ChapterSegment* chapter = document_.selected_chapter();
    if (chapter == nullptr) {
        return 0;
    }
    return frame_at_or_after(edge_ == ChapterEdge::Start ? chapter->start_ms : chapter->end_ms, document_.frame_rate());
}

auto CutView::frame_count() const -> u64 {
    return frame_at_or_after(document_.duration_ms(), document_.frame_rate());
}

auto CutView::step(const int frames) -> void {
    if (locked_ || document_.selected_chapter() == nullptr) {
        return;
    }
    if (!last_step_.isValid() || last_step_.elapsed() > step_run_ms) {
        gesture_ = document_.next_gesture();
    }
    last_step_.start();
    const auto target = static_cast<i64>(cut_frame()) + frames;
    const FrameRate rate = document_.frame_rate();
    document_.move_cut(
        document_.selected(), edge_, frame_start_ms(static_cast<u64>((std::max)(target, i64 {0})), rate), gesture_);
}

auto CutView::choose_frame(const u64 frame) -> void {
    last_step_.invalidate();
    document_.move_cut(
        document_.selected(), edge_, frame_start_ms(frame, document_.frame_rate()), document_.next_gesture());
}

auto CutView::refresh() -> void {
    const ChapterSegment* chapter = document_.selected_chapter();
    if (chapter == nullptr) {
        return;
    }
    if (!is_typing()) {
        typed_chapter_ = document_.selected_id();
        typed_edge_ = edge_;
    }
    const bool at_start = edge_ == ChapterEdge::Start;
    const auto index = static_cast<size_t>(document_.selected());
    const std::vector<ChapterSegment>& chapters = document_.chapters();
    const bool shared = edge_is_shared(chapters, index, edge_);
    const QString name = utf8_to_qstring(chapter->name);
    heading_->set_text(QStringLiteral("%1 of %2").arg(at_start ? "Start" : "End", name));
    (at_start ? start_button_ : end_button_)->setChecked(true);

    const u64 frame = cut_frame();
    const u64 count = frame_count();
    const FrameRate rate = document_.frame_rate();
    const auto times = TimeText {.mode = mode_, .frame_rate = rate};
    const QString waiting = loader_.failure().isEmpty() ? QString {} : QStringLiteral("No picture");
    const double shape = loader_.picture_shape();

    const bool has_before = frame > 0;
    const auto show_frame = [this, shape, &waiting](FrameView& view, const u64 wanted, const bool before_cut) -> void {
        const QImage picture = loader_.picture(wanted);
        const std::optional<u64> cut = loader_.last_read_cut();
        if (!picture.isNull() || !loader_.failure().isEmpty() || !cut.has_value() || (before_cut && *cut == 0)) {
            view.show_picture(picture, shape, waiting);
            return;
        }
        view.show_picture(loader_.picture(before_cut ? *cut - 1 : *cut), shape, waiting, true);
    };
    if (has_before) {
        show_frame(*before_, frame - 1, true);
    } else {
        before_->show_picture({}, shape, QStringLiteral("The video starts here"));
    }
    const bool has_after = frame < count;
    if (has_after) {
        show_frame(*after_, frame, false);
    } else {
        after_->show_picture({}, shape, QStringLiteral("The video ends here"));
    }

    const auto neighbour_name = [&chapters, index](const int offset) -> QString {
        return utf8_to_qstring(chapters[static_cast<size_t>(static_cast<i64>(index) + offset)].name);
    };
    const QString outside = QStringLiteral("Not in this clip");
    const QString before_chapter = at_start ? (shared ? neighbour_name(-1) : QString {}) : name;
    const QString after_chapter = at_start ? name : (shared ? neighbour_name(1) : QString {});
    before_name_->set_text(!has_before ? QString {}
            : before_chapter.isEmpty() ? outside
                                       : QStringLiteral("Last frame of %1").arg(before_chapter));
    after_name_->set_text(!has_after  ? QString {}
            : after_chapter.isEmpty() ? outside
                                      : QStringLiteral("First frame of %1").arg(after_chapter));
    before_time_->set_text(has_before ? times.format(frame_start_ms(frame - 1, rate)) : QString {});
    after_time_->set_text(has_after ? times.format(frame_start_ms(frame, rate)) : QString {});
    before_->setAccessibleName(before_name_->text());
    after_->setAccessibleName(after_name_->text());

    time_->set_value(times.format(at_start ? chapter->start_ms : chapter->end_ms));
    time_->setFixedWidth(
        time_->fontMetrics().horizontalAdvance(times.widest(document_.duration_ms())) + theme::scaled(32));
    frames_->show_cut(frame, count, at_start);

    failure_->setVisible(!loader_.failure().isEmpty());
    failure_->set_text(loader_.failure().isEmpty()
            ? QString {}
            : QStringLiteral("Pictures can't be shown for this video. You can still set times and export. (%1)")
                  .arg(loader_.failure()));
    loader_.request_around(frame);
}

} // namespace vidchopper
