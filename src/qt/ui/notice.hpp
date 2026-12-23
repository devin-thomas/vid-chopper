#pragma once

#include <QFrame>
#include <QTimer>

class QPushButton;

namespace vidchopper {

class TextLabel;

// One line at the top of the window, beside the video's name, that says what just happened and can take it back. It
// covers nothing that is being worked on.
class Notice final : public QFrame {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(Notice)

public:
    // `anchor` is a widget in the row the notice sits in.
    Notice(QWidget& window, QWidget& anchor);

    auto show_message(const QString& text, bool can_undo) -> void;

signals:
    void undo_requested();

protected:
    auto eventFilter(QObject* watched, QEvent* event) -> bool override;

private:
    auto place() -> void;

    QWidget& window_;
    QWidget& anchor_;
    TextLabel* text_ {nullptr};
    QPushButton* undo_ {nullptr};
    QTimer hide_timer_;
};

} // namespace vidchopper
