#include "qt/ui/controls.hpp"

#include "qt/theme.hpp"

#include <QApplication>
#include <QEvent>
#include <QFrame>
#include <QKeyEvent>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionFrame>

#include <utility>

namespace vidchopper {

namespace {

[[nodiscard]] auto kind_name(const ButtonKind kind) -> QString {
    switch (kind) {
    case ButtonKind::Normal:
        return {};
    case ButtonKind::Primary:
        return QStringLiteral("primary");
    case ButtonKind::Quiet:
        return QStringLiteral("quiet");
    case ButtonKind::Danger:
        return QStringLiteral("danger");
    case ButtonKind::Segment:
        return QStringLiteral("segment");
    case ButtonKind::Link:
        return QStringLiteral("link");
    }
    return {};
}

} // namespace

auto set_style_property(QWidget& widget, const char* name, const QVariant& value) -> void {
    if (widget.property(name) == value) {
        return;
    }
    widget.setProperty(name, value);
    // This gives the widget the font back that it had when it was styled first. It may have been zoomed since.
    const qreal size = widget.font().pointSizeF();
    widget.style()->unpolish(&widget);
    widget.style()->polish(&widget);
    if (widget.font().pointSizeF() != size) {
        auto font = widget.font();
        font.setPointSizeF(size);
        widget.setFont(font);
    }
    widget.update();
}

auto set_kind(QWidget& widget, const ButtonKind kind) -> void {
    set_style_property(widget, "kind", kind_name(kind));
}

auto make_button(const QString& text, const ButtonKind kind, QWidget* parent) -> QPushButton* {
    auto* button = new QPushButton {text, parent};
    button->setAutoDefault(false);
    button->setFocusPolicy(Qt::TabFocus);
    button->setIconSize(QSize {theme::scaled(16), theme::scaled(16)});
    set_kind(*button, kind);
    return button;
}

auto set_button_icon(QPushButton& button, const QString& icon, const QColor& color) -> void {
    // Qt has no setting for the space between an icon and the text.
    button.setAccessibleName(button.text());
    button.setText(" " + button.text());
    button.setIcon(theme::icon(icon, color));
}

auto make_icon_button(
    const QString& icon, const QString& label, QWidget* parent, const QKeySequence& shortcut) -> QToolButton* {
    auto* button = new QToolButton {parent};
    button->setIcon(theme::icon(icon, theme::dim_text));
    button->setIconSize(QSize {theme::scaled(16), theme::scaled(16)});
    button->setAccessibleName(label);
    button->setToolTip(
        shortcut.isEmpty() ? label : QStringLiteral("%1 (%2)").arg(label, shortcut.toString(QKeySequence::NativeText)));
    button->setFocusPolicy(Qt::TabFocus);
    set_kind(*button, ButtonKind::Quiet);
    return button;
}

auto make_rule(const Qt::Orientation orientation, QWidget* parent) -> QFrame* {
    auto* rule = new QFrame {parent};
    rule->setObjectName("Rule");
    if (orientation == Qt::Horizontal) {
        rule->setFixedHeight(1);
    } else {
        rule->setFixedWidth(1);
    }
    return rule;
}

TextLabel::TextLabel(const QString& text, LabelStyle style, QWidget* parent)
    : QLabel(text, parent)
    , style_ {std::move(style)} {
    if (!style_.tone.isEmpty()) {
        setProperty("tone", style_.tone);
    }
    setTextFormat(Qt::PlainText);
    if (style_.elide != Qt::ElideNone) {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    update_font();
}

auto TextLabel::set_text(const QString& text) -> void {
    if (text == QLabel::text()) {
        return;
    }
    setText(text);
    updateGeometry();
}

auto TextLabel::minimumSizeHint() const -> QSize {
    return style_.elide == Qt::ElideNone ? QLabel::minimumSizeHint() : QSize {0, QLabel::minimumSizeHint().height()};
}

void TextLabel::paintEvent(QPaintEvent* event) {
    if (style_.elide == Qt::ElideNone) {
        QLabel::paintEvent(event);
        return;
    }
    const QString shown = fontMetrics().elidedText(text(), style_.elide, contentsRect().width());
    setToolTip(shown == text() ? QString {} : text());
    auto painter = QPainter {this};
    painter.setPen(palette().color(QPalette::WindowText));
    painter.drawText(contentsRect(), static_cast<int>(alignment()) | Qt::TextSingleLine, shown);
}

void TextLabel::changeEvent(QEvent* event) {
    // Zooming changes the application's font and then its style sheet. Only the second reaches a label in a window.
    if (event->type() == QEvent::StyleChange) {
        update_font();
    }
    QLabel::changeEvent(event);
}

auto TextLabel::update_font() -> void {
    auto scaled_font = QApplication::font();
    scaled_font.setPointSizeF(scaled_font.pointSizeF() * style_.size);
    if (style_.strong) {
        scaled_font.setWeight(QFont::DemiBold);
    }
    if (scaled_font != font()) {
        setFont(scaled_font);
    }
}

InlineEdit::InlineEdit(QWidget* parent)
    : QLineEdit(parent) {
    setProperty("inline", true);
    connect(this, &QLineEdit::editingFinished, this, &InlineEdit::commit);
}

auto InlineEdit::set_value(const QString& value) -> void {
    value_ = value;
    if (hasFocus() && isModified()) {
        return;
    }
    if (text() != value) {
        setText(value);
        // A long name shows its beginning, not its end.
        setCursorPosition(0);
    }
    setModified(false);
}

auto InlineEdit::set_problem(const bool problem) -> void {
    set_style_property(*this, "problem", problem);
}

auto InlineEdit::fit_width(const QString& widest) -> void {
    ensurePolished();
    const auto frame = QRect {0, 0, 1000, height()};
    setFixedWidth(fontMetrics().horizontalAdvance(widest) + frame.width() - text_space(frame).width());
}

auto InlineEdit::text_space(const QRect& frame) const -> QRect {
    auto option = QStyleOptionFrame {};
    initStyleOption(&option);
    option.rect = frame;
    // QLineEdit keeps this much room beside its text.
    constexpr auto text_margin = 2;
    return style()
        ->subElementRect(QStyle::SE_LineEditContents, &option, this)
        .adjusted(text_margin, 0, -text_margin, 0);
}

auto InlineEdit::restore() -> void {
    setModified(false);
    set_value(value_);
}

void InlineEdit::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && isModified()) {
        restore();
        return;
    }
    QLineEdit::keyPressEvent(event);
    // Done after a click. Someone who came with Tab stays, to go on from here.
    if (clicked_ && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        clearFocus();
    }
}

void InlineEdit::focusInEvent(QFocusEvent* event) {
    QLineEdit::focusInEvent(event);
    clicked_ = event->reason() == Qt::MouseFocusReason;
    emit focused();
}

void InlineEdit::paintEvent(QPaintEvent* event) {
    const QRect space = text_space(rect());
    if (hasFocus() || fontMetrics().horizontalAdvance(text()) <= space.width()) {
        QLineEdit::paintEvent(event);
        return;
    }
    auto option = QStyleOptionFrame {};
    initStyleOption(&option);
    auto painter = QPainter {this};
    style()->drawPrimitive(QStyle::PE_PanelLineEdit, &option, &painter, this);
    painter.setPen(palette().color(QPalette::Text));
    painter.drawText(space,
        static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter) | Qt::TextSingleLine,
        fontMetrics().elidedText(text(), Qt::ElideRight, space.width()));
}

auto InlineEdit::commit() -> void {
    if (!isModified()) {
        return;
    }
    setModified(false);
    if (text() != value_) {
        emit committed(text());
    }
}

} // namespace vidchopper
