#pragma once

#include <QWidget>

class QHBoxLayout;
class QLabel;
class QProgressBar;
class QPushButton;
class QToolButton;

namespace vidchopper {

class TextLabel;

// The bottom of the window: where the clips go and how, then the export itself, then what came of it.
class ExportBar final : public QWidget {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ExportBar)

public:
    explicit ExportBar(QWidget* parent = nullptr);

    auto show_ready(const QString& folder, const QString& format, int clip_count) -> void;
    auto show_problems(int count) -> void;
    auto show_exporting(int current, int total, const QString& name) -> void;
    auto set_progress(quint64 done_ms, quint64 total_ms, const QString& time_left) -> void;
    auto show_finished(int saved, int kept, const QString& folder) -> void;
    auto show_stopped(const QString& headline, const QString& detail, int done, int remaining, bool failed) -> void;
    [[nodiscard]] auto log_button() const noexcept -> QToolButton*;

signals:
    void export_requested();
    void continue_requested();
    void cancel_requested();
    void change_folder_requested();
    void format_requested();
    void show_folder_requested();
    void show_problem_requested();
    void dismissed();

protected:
    void changeEvent(QEvent* event) override;

private:
    auto fit_zoom() -> void;
    auto show_only(std::initializer_list<QWidget*> widgets) -> void;
    auto show_icon(const QString& name, const QColor& color) -> void;

    QLabel* icon_ {nullptr};
    QWidget* destination_ {nullptr};
    TextLabel* folder_ {nullptr};
    QPushButton* format_ {nullptr};
    QWidget* message_ {nullptr};
    TextLabel* headline_ {nullptr};
    TextLabel* time_left_ {nullptr};
    TextLabel* detail_ {nullptr};
    QProgressBar* progress_ {nullptr};
    QToolButton* log_ {nullptr};
    QPushButton* dismiss_ {nullptr};
    QPushButton* show_folder_ {nullptr};
    QPushButton* cancel_ {nullptr};
    QPushButton* export_ {nullptr};
    QPushButton* continue_ {nullptr};
    QPushButton* show_problem_ {nullptr};
};

[[nodiscard]] auto clip_count_text(int count) -> QString;

} // namespace vidchopper
