#include "qt/ui/notice.hpp"

#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"

#include <QEvent>
#include <QHBoxLayout>

#include <algorithm>

namespace vidchopper {

namespace {

constexpr auto shown_for_ms = 8000;

} // namespace

Notice::Notice(QWidget& window, QWidget& anchor)
    : QFrame(&window)
    , window_ {window}
    , anchor_ {anchor} {
    setObjectName("Notice");
    auto* layout = new QHBoxLayout {this};
    layout->setContentsMargins(theme::scaled(12), theme::scaled(6), theme::scaled(6), theme::scaled(6));
    text_ = new TextLabel {{}, {.elide = Qt::ElideMiddle}, this};
    layout->addWidget(text_);
    undo_ = make_button("Undo", ButtonKind::Normal, this);
    connect(undo_, &QPushButton::clicked, this, [this]() {
        hide();
        emit undo_requested();
    });
    layout->addWidget(undo_);
    auto* dismiss = make_icon_button("x", "Dismiss", this);
    connect(dismiss, &QToolButton::clicked, this, &QWidget::hide);
    layout->addWidget(dismiss);
    hide_timer_.setSingleShot(true);
    hide_timer_.setInterval(shown_for_ms);
    connect(&hide_timer_, &QTimer::timeout, this, [this]() {
        // Not while someone is reaching for it.
        if (underMouse() || isAncestorOf(focusWidget())) {
            hide_timer_.start();
            return;
        }
        hide();
    });
    window_.installEventFilter(this);
    hide();
}

auto Notice::show_message(const QString& text, const bool can_undo) -> void {
    text_->set_text(text);
    setAccessibleName(text);
    undo_->setVisible(can_undo);
    show();
    raise();
    place();
    hide_timer_.start();
}

auto Notice::eventFilter(QObject* watched, QEvent* event) -> bool {
    if (watched == &window_ && event->type() == QEvent::Resize && isVisible()) {
        place();
    }
    return QFrame::eventFilter(watched, event);
}

auto Notice::place() -> void {
    adjustSize();
    resize((std::min)(sizeHint().width(), window_.width() / 2), sizeHint().height());
    const int top = anchor_.mapTo(&window_, QPoint {0, 0}).y();
    move((window_.width() - width()) / 2, top - theme::scaled(2));
}

} // namespace vidchopper
