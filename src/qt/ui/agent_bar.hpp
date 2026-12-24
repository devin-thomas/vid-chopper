#pragma once

#include <QFrame>

class QLabel;
class QPushButton;

namespace vidchopper {

class TextLabel;

// Says which agent is working in this window and what it did last, and holds the two things a person may want to do
// about it: look somewhere else, and stop it. Hidden while no agent is here.
class AgentBar final : public QFrame {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(AgentBar)

public:
    explicit AgentBar(QWidget* parent);

    auto show_agent(const QString& name, const QString& last_action, bool following) -> void;
    auto show_stopped() -> void;

signals:
    void follow_requested(bool follow);
    void stop_requested();
    void allow_requested();

private:
    TextLabel* name_ {nullptr};
    TextLabel* action_ {nullptr};
    QPushButton* follow_ {nullptr};
    QPushButton* stop_ {nullptr};
    QPushButton* allow_ {nullptr};
};

} // namespace vidchopper
