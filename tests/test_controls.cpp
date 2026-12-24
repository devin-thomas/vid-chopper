#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"
#include "test_support.hpp"

#include <QApplication>
#include <QImage>
#include <QPixmap>
#include <QString>
#include <QWidget>

#include <string>

using namespace vidchopper;

namespace {

// The left part of the field, up to where its text can end.
[[nodiscard]] auto drawn(InlineEdit& edit, const int width) -> QImage {
    return edit.grab().toImage().copy(0, 0, width, edit.height());
}

auto a_fitted_field_shows_all_of_its_text(QApplication& application) -> void {
    const auto time = QStringLiteral("8:88:88.888");
    for (const int zoom : {75, 80, 85, 90, 100, 110, 125, 150, 200}) {
        theme::set_zoom(application, zoom);
        auto fitted = InlineEdit {nullptr};
        auto roomy = InlineEdit {nullptr};
        for (InlineEdit* edit : {&fitted, &roomy}) {
            auto font = QApplication::font();
            font.setPointSizeF(9.2 * zoom / 100.0);
            edit->setFont(font);
            edit->set_value(time);
            edit->resize(400, 40);
        }
        fitted.fit_width(time);
        fitted.resize(fitted.minimumWidth(), 40);
        const int text_end = fitted.width() - 4;
        test_support::expect_true(
            drawn(fitted, text_end) == drawn(roomy, text_end), "nothing is cut off at " + std::to_string(zoom) + " %");

        fitted.setFixedWidth(fitted.width() - 8);
        test_support::expect_true(drawn(fitted, text_end - 8) != drawn(roomy, text_end - 8),
            "and a narrower field would show it at " + std::to_string(zoom) + " %");
    }
}

auto a_label_follows_the_zoom(QApplication& application) -> void {
    auto window = QWidget {};
    auto* label = new TextLabel {"to", {.size = 0.5}, &window};
    window.show();
    for (const int zoom : {100, 200, 75}) {
        auto font = QApplication::font();
        font.setPointSizeF(10.0 * zoom / 100.0);
        QApplication::setFont(font);
        theme::set_zoom(application, zoom);
        QApplication::processEvents();
        test_support::expect_eq(
            label->font().pointSizeF(), 5.0 * zoom / 100.0, "the label's size at " + std::to_string(zoom) + " %");
        set_style_property(*label, "tone", zoom == 200 ? "good" : "dim");
        test_support::expect_eq(label->font().pointSizeF(),
            5.0 * zoom / 100.0,
            "and with another colour at " + std::to_string(zoom) + " %");
    }
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    auto application = QApplication {argc, argv};
    theme::apply(application);
    a_fitted_field_shows_all_of_its_text(application);
    a_label_follows_the_zoom(application);
    return 0;
}
