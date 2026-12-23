#include "qt/ui/export_bar.hpp"

#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"

#include <QEvent>
#include <QHBoxLayout>
#include <QProgressBar>
#include <QVBoxLayout>

#include <algorithm>

namespace vidchopper {

namespace {

constexpr auto progress_steps = 1000;

[[nodiscard]] auto show_folder_text() -> QString {
#if defined(Q_OS_MACOS)
    return QStringLiteral("Show in Finder");
#elif defined(Q_OS_WIN)
    return QStringLiteral("Show in Explorer");
#else
    return QStringLiteral("Show folder");
#endif
}

} // namespace

auto clip_count_text(const int count) -> QString {
    return count == 1 ? QStringLiteral("1 clip") : QStringLiteral("%1 clips").arg(count);
}

ExportBar::ExportBar(QWidget* parent)
    : QWidget(parent) {
    setObjectName("Footer");
    setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QHBoxLayout {this};
    layout->setContentsMargins(theme::scaled(16), theme::scaled(8), theme::scaled(16), theme::scaled(8));
    layout->setSpacing(theme::scaled(8));

    icon_ = new QLabel {this};
    layout->addWidget(icon_);

    destination_ = new QWidget {this};
    auto* destination = new QHBoxLayout {destination_};
    destination->setContentsMargins(0, 0, 0, 0);
    destination->setSpacing(theme::scaled(6));
    destination->addWidget(new TextLabel {"Save to", {.tone = "dim"}, destination_});
    folder_ = new TextLabel {{}, {.elide = Qt::ElideMiddle}, destination_};
    folder_->setAccessibleName("Output folder");
    destination->addWidget(folder_, 1);
    auto* change = make_button("Change…", ButtonKind::Quiet, destination_);
    connect(change, &QPushButton::clicked, this, &ExportBar::change_folder_requested);
    destination->addWidget(change);
    format_ = make_button({}, ButtonKind::Quiet, destination_);
    connect(format_, &QPushButton::clicked, this, &ExportBar::format_requested);
    destination->addWidget(format_);
    destination->addStretch(1);
    layout->addWidget(destination_, 1);

    message_ = new QWidget {this};
    auto* message = new QVBoxLayout {message_};
    message->setContentsMargins(0, 0, 0, 0);
    message->setSpacing(theme::scaled(4));
    auto* top = new QHBoxLayout {};
    headline_ = new TextLabel {{}, {.elide = Qt::ElideRight}, message_};
    time_left_ = new TextLabel {{}, {.tone = "dim"}, message_};
    top->addWidget(headline_, 1);
    top->addWidget(time_left_);
    message->addStretch(1);
    message->addLayout(top);
    detail_ = new TextLabel {{}, {.size = 0.92, .tone = "dim", .elide = Qt::ElideRight}, message_};
    message->addWidget(detail_);
    progress_ = new QProgressBar {message_};
    progress_->setRange(0, progress_steps);
    progress_->setTextVisible(false);
    progress_->setAccessibleName("Export progress");
    message->addWidget(progress_);
    message->addStretch(1);
    layout->addWidget(message_, 1);

    log_ = make_icon_button("scroll-text", "Show log", this);
    log_->setCheckable(true);
    layout->addWidget(log_);
    const auto add_button = [this, layout](const QString& text, const ButtonKind kind, void (ExportBar::*signal)()) {
        auto* button = make_button(text, kind, this);
        connect(button, &QPushButton::clicked, this, signal);
        layout->addWidget(button);
        return button;
    };
    dismiss_ = add_button("Keep editing", ButtonKind::Quiet, &ExportBar::dismissed);
    show_folder_ = add_button(show_folder_text(), ButtonKind::Normal, &ExportBar::show_folder_requested);
    set_button_icon(*show_folder_, "folder-open", theme::text);
    cancel_ = add_button("Cancel export", ButtonKind::Normal, &ExportBar::cancel_requested);
    export_ = add_button({}, ButtonKind::Primary, &ExportBar::export_requested);
    continue_ = add_button({}, ButtonKind::Primary, &ExportBar::continue_requested);
    show_problem_ = add_button("Show the problem", ButtonKind::Primary, &ExportBar::show_problem_requested);
    show_ready({}, {}, 0);
    fit_zoom();
}

void ExportBar::changeEvent(QEvent* event) {
    if (event->type() == QEvent::StyleChange) {
        fit_zoom();
    }
    QWidget::changeEvent(event);
}

auto ExportBar::fit_zoom() -> void {
    setMinimumHeight(theme::scaled(56));
    if (folder_ != nullptr) {
        folder_->setMaximumWidth(theme::scaled(520));
    }
}

auto ExportBar::log_button() const noexcept -> QToolButton* {
    return log_;
}

auto ExportBar::show_only(const std::initializer_list<QWidget*> widgets) -> void {
    for (QWidget* widget : std::initializer_list<QWidget*> {icon_,
             destination_,
             message_,
             time_left_,
             detail_,
             progress_,
             dismiss_,
             show_folder_,
             cancel_,
             export_,
             continue_,
             show_problem_}) {
        widget->setVisible(std::ranges::find(widgets, widget) != widgets.end());
    }
}

auto ExportBar::show_icon(const QString& name, const QColor& color) -> void {
    icon_->setPixmap(theme::icon_pixmap(name, color, theme::scaled(20), devicePixelRatioF()));
}

auto ExportBar::show_ready(const QString& folder, const QString& format, const int clip_count) -> void {
    folder_->set_text(folder);
    format_->setText(format);
    format_->setToolTip("Change the file type and quality");
    export_->setText(QStringLiteral("Export %1").arg(clip_count_text(clip_count)));
    show_only({destination_, export_});
}

auto ExportBar::show_problems(const int count) -> void {
    show_icon("circle-alert", theme::bad);
    headline_->set_text(count == 1 ? QStringLiteral("1 chapter needs fixing before you can export.")
                                   : QStringLiteral("%1 chapters need fixing before you can export.").arg(count));
    show_only({icon_, message_, show_problem_});
}

auto ExportBar::show_exporting(const int current, const int total, const QString& name) -> void {
    headline_->set_text(QStringLiteral("Exporting %1 of %2: %3").arg(current).arg(total).arg(name));
    show_only({message_, time_left_, progress_, cancel_});
}

auto ExportBar::set_progress(const quint64 done_ms, const quint64 total_ms, const QString& time_left) -> void {
    progress_->setValue(total_ms == 0 ? 0 : static_cast<int>(done_ms * progress_steps / total_ms));
    time_left_->set_text(time_left);
}

auto ExportBar::show_finished(const int saved, const int kept, const QString& folder) -> void {
    show_icon("circle-check", theme::good);
    headline_->set_text(kept == 0
            ? QStringLiteral("Saved %1 to %2").arg(clip_count_text(saved), folder)
            : QStringLiteral("Saved %1 to %2 and kept %3 that existed").arg(clip_count_text(saved), folder).arg(kept));
    show_only({icon_, message_, dismiss_, show_folder_});
}

auto ExportBar::show_stopped(
    const QString& headline, const QString& detail, const int done, const int remaining, const bool failed) -> void {
    show_icon(failed ? "circle-alert" : "x", failed ? theme::bad : theme::dim_text);
    headline_->set_text(headline);
    detail_->set_text(detail);
    continue_->setText(done == 0 ? QStringLiteral("Export %1").arg(clip_count_text(remaining))
                                 : QStringLiteral("Export the other %1").arg(remaining));
    if (remaining > 0) {
        show_only({icon_, message_, detail_, dismiss_, show_folder_, continue_});
    } else {
        show_only({icon_, message_, detail_, dismiss_, show_folder_});
    }
}

} // namespace vidchopper
