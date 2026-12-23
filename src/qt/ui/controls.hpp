#pragma once

#include "core/types.hpp"

#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QToolButton>

class QFrame;

namespace vidchopper {

enum class ButtonKind : u8 {
    Normal = 0,
    Primary = 1,
    Quiet = 2,
    Danger = 3,
    Segment = 4,
    Link = 5,
};

// Buttons take the keyboard focus from Tab, not from a click, so a click leaves no outline behind.
[[nodiscard]] auto make_button(const QString& text, ButtonKind kind, QWidget* parent) -> QPushButton*;
// `label` is what a screen reader says and the tooltip shows, with the shortcut when there is one.
[[nodiscard]] auto make_icon_button(
    const QString& icon, const QString& label, QWidget* parent, const QKeySequence& shortcut = {}) -> QToolButton*;
// Adds an icon before the text, with room between them.
auto set_button_icon(QPushButton& button, const QString& icon, const QColor& color) -> void;
[[nodiscard]] auto make_rule(Qt::Orientation orientation, QWidget* parent) -> QFrame*;
auto set_kind(QWidget& widget, ButtonKind kind) -> void;
// Changes a property the style sheet looks at, and restyles the widget when it is a new value.
auto set_style_property(QWidget& widget, const char* name, const QVariant& value) -> void;

struct LabelStyle {
    // Relative to the app's font, so it follows the zoom.
    qreal size {1.0};
    bool strong {false};
    // "dim", "faint", "good", "bad", or empty for the normal text colour.
    QString tone;
    // When set, text that does not fit ends in "…" and the tooltip has all of it.
    Qt::TextElideMode elide {Qt::ElideNone};
};

class TextLabel final : public QLabel {
public:
    TextLabel(const QString& text, LabelStyle style, QWidget* parent);

    auto set_text(const QString& text) -> void;

    [[nodiscard]] auto minimumSizeHint() const -> QSize override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    auto update_font() -> void;

    LabelStyle style_;
};

// Text that is also a field. Enter and leaving it save, Escape puts the old text back.
class InlineEdit final : public QLineEdit {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(InlineEdit)

public:
    explicit InlineEdit(QWidget* parent);

    // Does not touch text that is being typed.
    auto set_value(const QString& value) -> void;
    auto set_problem(bool problem) -> void;
    // As wide as `widest` needs with the box around it, at any zoom.
    auto fit_width(const QString& widest) -> void;
    // The value goes back when what was typed was refused.
    auto restore() -> void;

signals:
    void committed(const QString& text);
    void focused();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    // Text that does not fit ends in "…" until it is being edited.
    void paintEvent(QPaintEvent* event) override;

private:
    auto commit() -> void;
    // Where the text is drawn in a box with this frame.
    [[nodiscard]] auto text_space(const QRect& frame) const -> QRect;

    QString value_;
    bool clicked_ {false};
};

} // namespace vidchopper
