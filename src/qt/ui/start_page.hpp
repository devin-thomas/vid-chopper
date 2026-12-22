#pragma once

#include <QStackedWidget>
#include <QStringList>

class QFrame;
class QPushButton;
class QVBoxLayout;

namespace vidchopper {

class TextLabel;

// What the window shows while no video is open: an invitation, a video being read, or how to get FFmpeg.
class StartPage final : public QStackedWidget {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(StartPage)

public:
    explicit StartPage(QWidget* parent = nullptr);

    auto show_welcome(const QStringList& recent_videos, int starting_chapters) -> void;
    // Empty text hides the message.
    auto set_error(const QString& message) -> void;
    auto show_reading(const QString& file_name) -> void;
    auto show_tools_missing(const QString& detail) -> void;
    auto set_drop_target(bool over) -> void;

    [[nodiscard]] static auto install_command() -> QString;

signals:
    void open_requested();
    void recent_chosen(const QString& path);
    void cancel_requested();
    void check_again_requested();
    void locate_requested();

private:
    [[nodiscard]] auto build_welcome() -> QWidget*;
    [[nodiscard]] auto build_reading() -> QWidget*;
    [[nodiscard]] auto build_tools_missing() -> QWidget*;

    QFrame* drop_zone_ {nullptr};
    TextLabel* drop_heading_ {nullptr};
    TextLabel* explanation_ {nullptr};
    TextLabel* error_ {nullptr};
    QWidget* recent_ {nullptr};
    QVBoxLayout* recent_layout_ {nullptr};
    TextLabel* reading_ {nullptr};
    TextLabel* tools_detail_ {nullptr};
    QPushButton* copy_button_ {nullptr};
};

} // namespace vidchopper
