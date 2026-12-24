#include "qt/theme.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QIconEngine>
#include <QLayout>
#include <QPainter>
#include <QPalette>
#include <QPixmap>

#include <algorithm>
#include <array>
#include <utility>

namespace vidchopper::theme {

namespace {

int zoom_percent {100};

class TintedIconEngine final : public QIconEngine {
public:
    TintedIconEngine(QString name, const QColor& color)
        : name_ {std::move(name)}
        , color_ {color} {
    }

    void paint(QPainter* painter, const QRect& rect, const QIcon::Mode mode, const QIcon::State state) override {
        const qreal ratio = painter->device()->devicePixelRatioF();
        painter->drawPixmap(rect, scaledPixmap(rect.size() * ratio, mode, state, ratio));
    }

    [[nodiscard]] auto pixmap(const QSize& size, const QIcon::Mode mode, const QIcon::State state) -> QPixmap override {
        return scaledPixmap(size, mode, state, 1.0);
    }

    [[nodiscard]] auto scaledPixmap(
        const QSize& size, const QIcon::Mode mode, const QIcon::State, const qreal ratio) -> QPixmap override {
        auto color = color_;
        if (mode == QIcon::Disabled) {
            color.setAlphaF(0.4F);
        }
        const auto side = static_cast<int>(static_cast<qreal>((std::min)(size.width(), size.height())) / ratio);
        return icon_pixmap(name_, color, side, ratio);
    }

    [[nodiscard]] auto clone() const -> QIconEngine* override {
        return new TintedIconEngine {*this};
    }

private:
    QString name_;
    QColor color_;
};

[[nodiscard]] auto style_sheet() -> QString {
    auto sheet = QStringLiteral(R"(
QWidget { background-color: @window; color: @text; }
QLabel, QCheckBox, QRadioButton { background: transparent; }
QLabel[tone="dim"] { color: @dim; }
QLabel[tone="faint"] { color: @faint; }
QLabel[tone="bad"] { color: @bad; }
QLabel[tone="good"] { color: @good; }
QWidget:disabled { color: #77757f; }

QMenuBar { background-color: @window; padding: 0 {4}px; }
QMenuBar::item { padding: {4}px {10}px; border-radius: {4}px; background: transparent; color: @dim; }
QMenuBar::item:selected { background-color: @raised; color: @text; }
QMenu { background-color: @raised; border: 1px solid @line; padding: {4}px; }
QMenu::item { padding: {5}px {24}px {5}px {12}px; border-radius: {4}px; background: transparent; }
QMenu::item:selected { background-color: @accent; color: white; }
QMenu::item:disabled { color: #77757f; }
QMenu::separator { height: 1px; background: @line; margin: {4}px 0; }
QToolTip { background-color: @raised; color: @text; border: 1px solid @line; padding: {4}px; }

QPushButton, QToolButton { background-color: @raised; border: 1px solid #4a4953; border-radius: {6}px; padding: {5}px {12}px; }
QPushButton:hover, QToolButton:hover { background-color: @hover; }
QPushButton:pressed, QToolButton:pressed { background-color: @panel; }
QPushButton:focus, QToolButton:focus { border: 1px solid @accentText; }
QPushButton:disabled, QToolButton:disabled { background-color: @panel; border-color: @line; }
QPushButton[kind="primary"] { background-color: @accent; border-color: @accent; color: white; font-weight: 600; }
QPushButton[kind="primary"]:hover { background-color: #8759ea; }
QPushButton[kind="primary"]:pressed { background-color: #6f42d2; }
QPushButton[kind="primary"]:focus { border-color: white; }
QPushButton[kind="danger"] { background-color: #b8323d; border-color: #b8323d; color: white; font-weight: 600; }
QPushButton[kind="danger"]:hover { background-color: #c8404b; }
QPushButton[kind="danger"]:focus { border-color: white; }
QPushButton[kind="quiet"], QToolButton[kind="quiet"] { background-color: transparent; border-color: transparent; color: @dim; padding: {5}px {8}px; }
QPushButton[kind="quiet"]:hover, QToolButton[kind="quiet"]:hover { background-color: @raised; color: @text; }
QPushButton[kind="quiet"]:focus, QToolButton[kind="quiet"]:focus { border-color: @accentText; }
QToolButton[kind="quiet"] { padding: {5}px; }
QToolButton[kind="quiet"]:checked { background-color: @raised; }
QToolButton::menu-indicator { image: none; }
QPushButton[kind="segment"] { background-color: transparent; border: 1px solid transparent; color: @dim; padding: {3}px {12}px; border-radius: {5}px; }
QPushButton[kind="segment"]:hover { color: @text; }
QPushButton[kind="segment"]:checked { background-color: @hover; color: @text; }
QPushButton[kind="segment"]:focus { border-color: @accentText; }
QPushButton[kind="link"] { background: transparent; border: 1px solid transparent; color: @text; text-align: left; padding: {6}px {8}px; }
QPushButton[kind="link"]:hover { background-color: @raised; }
QPushButton[kind="link"]:focus { border-color: @accentText; }

QLineEdit, QPlainTextEdit, QComboBox, QSpinBox, QListWidget, QTableView { background-color: #121115; border: 1px solid #4a4953; border-radius: {6}px; selection-background-color: @accent; selection-color: white; }
QLineEdit, QComboBox, QSpinBox { padding: {4}px {8}px; }
QLineEdit:hover, QComboBox:hover, QSpinBox:hover { border-color: @strongLine; }
QLineEdit:focus, QPlainTextEdit:focus, QComboBox:focus, QSpinBox:focus, QListWidget:focus, QTableView:focus { border-color: @accentText; }
QLineEdit[problem="true"] { border-color: @bad; }
QLineEdit[inline="true"] { background: transparent; border: 1px solid transparent; border-radius: {4}px; padding: 0 {6}px; }
QLineEdit[inline="true"]:hover { border-color: #55545f; }
QLineEdit[inline="true"]:focus { background-color: #121115; border-color: @accentText; }
QLineEdit[inline="true"][problem="true"] { border-color: @bad; }
QLineEdit[inline="true"]:read-only:hover { border-color: transparent; }
QComboBox::drop-down { border: 0; width: {24}px; }
QComboBox::down-arrow { image: url(:/icons/ui/chevron-down.png); width: {14}px; height: {14}px; }
QComboBox QAbstractItemView { background-color: @raised; border: 1px solid @line; outline: 0; padding: {4}px; }
QSpinBox::up-button, QSpinBox::down-button { border: 0; width: {20}px; background: transparent; }
QSpinBox::up-arrow { image: url(:/icons/ui/chevron-up.png); width: {12}px; height: {12}px; }
QSpinBox::down-arrow { image: url(:/icons/ui/chevron-down.png); width: {12}px; height: {12}px; }
QPlainTextEdit { font-family: 'Cascadia Mono','Consolas','Menlo','Courier New',monospace; padding: {4}px; }
QCheckBox, QRadioButton { spacing: {8}px; padding: {2}px; }
QCheckBox::indicator, QRadioButton::indicator { width: {16}px; height: {16}px; border: 1px solid @strongLine; background-color: #121115; }
QCheckBox::indicator { border-radius: {4}px; }
QRadioButton::indicator { border-radius: {9}px; }
QCheckBox::indicator:checked { background-color: @accent; border-color: @accent; image: url(:/icons/ui/check.png); }
QRadioButton::indicator:checked { border: {5}px solid @accent; width: {8}px; height: {8}px; background-color: white; }
QCheckBox::indicator:focus, QRadioButton::indicator:focus { border-color: @accentText; }
QSlider:horizontal { min-height: {18}px; }
QSlider::groove:horizontal { height: {4}px; border-radius: {2}px; background: @hover; }
QSlider::handle:horizontal { width: {16}px; height: {16}px; margin: -{6}px 0; border-radius: {8}px; background: @accentText; }

QScrollArea { border: 0; }
QScrollBar:vertical { width: {10}px; background: transparent; margin: 0; }
QScrollBar::handle:vertical { background: #4a4953; min-height: {32}px; border-radius: {3}px; margin: {2}px; }
QScrollBar::handle:vertical:hover { background: @strongLine; }
QScrollBar:horizontal { height: {10}px; background: transparent; margin: 0; }
QScrollBar::handle:horizontal { background: #4a4953; min-width: {32}px; border-radius: {3}px; margin: {2}px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QHeaderView::section { background-color: @panel; color: @dim; border: 0; border-bottom: 1px solid @line; padding: {6}px; }
QTableView { gridline-color: @line; }
QListWidget { outline: 0; padding: {4}px; }
QListWidget::item { padding: {6}px {8}px; border-radius: {4}px; }
QListWidget::item:selected { background-color: @hover; color: @text; }
QListWidget#SettingsPages { background-color: @window; border: 0; border-right: 1px solid @line; border-radius: 0; padding: {8}px; }

QWidget#Footer, QWidget#Footer QWidget { background-color: @panel; }
QWidget#Footer QPushButton, QWidget#Footer QToolButton { background-color: @raised; }
QWidget#Footer QPushButton[kind="primary"] { background-color: @accent; }
QWidget#Footer QPushButton[kind="primary"]:hover { background-color: #8759ea; }
QWidget#Footer QPushButton[kind="quiet"], QWidget#Footer QToolButton[kind="quiet"] { background-color: transparent; }
QWidget#Footer QPushButton[kind="quiet"]:hover, QWidget#Footer QToolButton[kind="quiet"]:hover { background-color: @raised; }
QFrame#Rule { background-color: @line; border: 0; }
QFrame#Segments { background-color: @panel; border: 1px solid @line; border-radius: {8}px; }
QFrame#Segments QPushButton { background-color: transparent; }
QFrame#Segments QPushButton:checked { background-color: @hover; }
QFrame#ChapterRow { background: transparent; border: 0; border-radius: {6}px; }
QFrame#ChapterRow QWidget { background: transparent; }
QFrame#ChapterRow QLineEdit:focus { background-color: #121115; }
QFrame#ChapterRow[chosen="true"] { background-color: @accentSoft; }
QFrame#ChapterRow[chosen="false"]:hover { background-color: @panel; }
QFrame#AgentBar { background-color: @panel; border: 1px solid @line; border-radius: {8}px; }
QFrame#AgentBar QWidget { background: transparent; }
QFrame#AgentBar QPushButton:hover { background-color: @raised; }
QFrame#AgentBar QPushButton:checked { color: @agent; }
QLabel[tone="agent"] { color: @agent; }
QFrame#Notice { background-color: @raised; border: 1px solid #4a4953; border-radius: {8}px; }
QFrame#Notice QLabel { background: transparent; }
QFrame#DropZone { border: 1px dashed @strongLine; border-radius: {10}px; }
QFrame#DropZone[over="true"] { border: 1px solid @accentText; background-color: @accentSoft; }
QFrame#DropZone[over="true"] QWidget { background: transparent; }
QFrame#CodeBox { background-color: #0d0c10; border: 1px solid @line; border-radius: {8}px; }
QFrame#CodeBox QWidget { background: transparent; }
QFrame#FileList { background-color: #121115; border: 0; border-radius: {6}px; }
QProgressBar { background-color: @hover; border: 0; border-radius: {2}px; max-height: {4}px; min-height: {4}px; }
QProgressBar::chunk { background-color: @accentText; border-radius: {2}px; }
)");
    const auto colors = std::to_array<std::pair<const char*, QColor>>({
        {"@window", window},
        {"@panel", panel},
        {"@raised", raised},
        {"@hover", hover},
        {"@strongLine", strong_line},
        {"@line", line},
        {"@text", text},
        {"@dim", dim_text},
        {"@faint", faint_text},
        {"@accentSoft", accent_soft},
        {"@accentText", accent_text},
        {"@accent", accent},
        {"@agent", agent},
        {"@good", good},
        {"@bad", bad},
    });
    for (const auto& [token, color] : colors) {
        sheet.replace(QLatin1String {token}, color.name());
    }
    for (auto pixels = 2; pixels <= 32; ++pixels) {
        sheet.replace(QStringLiteral("{%1}").arg(pixels), QString::number(scaled(pixels)));
    }
    return sheet;
}

} // namespace

auto paint_on_one_thread() -> void {
    if (!qEnvironmentVariableIsSet("QT_NO_GUI_THREADPOOL")) {
        qputenv("QT_NO_GUI_THREADPOOL", "1");
    }
}

auto apply(QApplication& app) -> void {
    auto palette = QPalette {};
    palette.setColor(QPalette::Window, window);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Base, QColor {0x12, 0x11, 0x15});
    palette.setColor(QPalette::AlternateBase, panel);
    palette.setColor(QPalette::ToolTipBase, raised);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::PlaceholderText, faint_text);
    palette.setColor(QPalette::Button, raised);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::BrightText, bad);
    palette.setColor(QPalette::Link, accent_text);
    palette.setColor(QPalette::Highlight, accent);
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor {0x77, 0x75, 0x7f});
    palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor {0x77, 0x75, 0x7f});
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor {0x77, 0x75, 0x7f});
    app.setPalette(palette);
    app.setStyleSheet(style_sheet());
}

auto set_zoom(QApplication& app, const int percent) -> void {
    zoom_percent = percent;
    app.setStyleSheet(style_sheet());
}

auto zoom() -> int {
    return zoom_percent;
}

auto rescale(QWidget& root, const int from_percent, const int to_percent) -> void {
    if (from_percent == to_percent) {
        return;
    }
    // Works from the size at 100 % that is stored the first time, so zooming in and out again ends where it began.
    const auto fit = [from_percent, to_percent](QObject& object, const char* key, const int current) -> int {
        QVariant base = object.property(key);
        if (!base.isValid()) {
            base = static_cast<double>(current) * 100.0 / from_percent;
            object.setProperty(key, base);
        }
        return qRound(base.toDouble() * to_percent / 100.0);
    };
    for (QLayout* layout : root.findChildren<QLayout*>()) {
        const QMargins margins = layout->contentsMargins();
        layout->setContentsMargins(fit(*layout, "base_left", margins.left()),
            fit(*layout, "base_top", margins.top()),
            fit(*layout, "base_right", margins.right()),
            fit(*layout, "base_bottom", margins.bottom()));
        if (layout->spacing() > 0) {
            layout->setSpacing(fit(*layout, "base_spacing", layout->spacing()));
        }
    }
    for (QAbstractButton* button : root.findChildren<QAbstractButton*>()) {
        const int size = fit(*button, "base_icon", button->iconSize().width());
        button->setIconSize(QSize {size, size});
    }
    for (QWidget* widget : root.findChildren<QWidget*>()) {
        // A rule stays one pixel thin.
        if (widget->minimumWidth() == widget->maximumWidth() && widget->minimumWidth() > 1) {
            widget->setFixedWidth(fit(*widget, "base_width", widget->minimumWidth()));
        }
        widget->updateGeometry();
    }
}

auto scaled(const int pixels) -> int {
    return (std::max)(1, (pixels * zoom_percent + 50) / 100);
}

auto icon(const QString& name, const QColor& color) -> QIcon {
    return QIcon {new TintedIconEngine {name, color}};
}

auto icon_pixmap(const QString& name, const QColor& color, const int size, const qreal pixel_ratio) -> QPixmap {
    const auto mask = QImage {QStringLiteral(":/icons/ui/%1.png").arg(name)};
    const auto pixels = static_cast<int>(static_cast<qreal>(size) * pixel_ratio);
    auto image = mask.scaled(pixels, pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    auto painter = QPainter {&image};
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(image.rect(), color);
    painter.end();
    auto pixmap = QPixmap::fromImage(image);
    pixmap.setDevicePixelRatio(pixel_ratio);
    return pixmap;
}

} // namespace vidchopper::theme
