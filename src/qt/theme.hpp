#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;
class QWidget;

namespace vidchopper::theme {

inline constexpr auto window = QColor {0x17, 0x16, 0x1b};
inline constexpr auto panel = QColor {0x1e, 0x1d, 0x23};
inline constexpr auto raised = QColor {0x2a, 0x29, 0x30};
inline constexpr auto hover = QColor {0x34, 0x33, 0x3b};
inline constexpr auto line = QColor {0x33, 0x32, 0x3a};
inline constexpr auto strong_line = QColor {0x6b, 0x69, 0x75};
inline constexpr auto text = QColor {0xee, 0xed, 0xf2};
inline constexpr auto dim_text = QColor {0xb2, 0xb0, 0xbc};
inline constexpr auto faint_text = QColor {0x93, 0x91, 0xa0};
inline constexpr auto accent = QColor {0x7a, 0x4b, 0xe0};
inline constexpr auto accent_soft = QColor {0x2f, 0x25, 0x47};
inline constexpr auto accent_text = QColor {0xbf, 0xa6, 0xff};
// What an agent changed.
inline constexpr auto agent = QColor {0x5c, 0xc8, 0xe6};
inline constexpr auto good = QColor {0x66, 0xcf, 0xa3};
inline constexpr auto warning = QColor {0xeb, 0xb8, 0x68};
inline constexpr auto bad = QColor {0xff, 0x94, 0x90};

// Call this before the application is created. Qt hands every fill of more than a few lines to several threads and
// waits for them. The window paints hundreds of small fills, so that waiting takes longer than the painting, and on a
// busy computer many times longer.
auto paint_on_one_thread() -> void;
// The app is dark on every system, whatever the system theme is.
auto apply(QApplication& app) -> void;
// Everything that is not text follows the zoom: the style sheet, and the sizes from scaled().
auto set_zoom(QApplication& app, int percent) -> void;
[[nodiscard]] auto zoom() -> int;
[[nodiscard]] auto scaled(int pixels) -> int;
// Fits margins, spacing, icons and fixed sizes that were set at one zoom to another.
auto rescale(QWidget& root, int from_percent, int to_percent) -> void;

// A one-colour icon from resources/icons, drawn sharp at the size and pixel ratio it is used at.
[[nodiscard]] auto icon(const QString& name, const QColor& color = text) -> QIcon;
[[nodiscard]] auto icon_pixmap(const QString& name, const QColor& color, int size, qreal pixel_ratio) -> QPixmap;

} // namespace vidchopper::theme
