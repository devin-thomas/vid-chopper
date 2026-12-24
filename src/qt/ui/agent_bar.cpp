#include "qt/ui/agent_bar.hpp"

#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"

#include <QHBoxLayout>

namespace vidchopper {

AgentBar::AgentBar(QWidget* parent)
    : QFrame(parent) {
    setObjectName("AgentBar");
    setAccessibleName("Agent");
    auto* layout = new QHBoxLayout {this};
    layout->setContentsMargins(theme::scaled(10), theme::scaled(1), theme::scaled(2), theme::scaled(1));
    layout->setSpacing(theme::scaled(8));
    name_ = new TextLabel {{}, {.strong = true, .tone = "agent", .elide = Qt::ElideRight}, this};
    layout->addWidget(name_);
    action_ = new TextLabel {{}, {.tone = "dim", .elide = Qt::ElideRight}, this};
    action_->setFixedWidth(theme::scaled(190));
    layout->addWidget(action_);
    follow_ = make_button("Follow", ButtonKind::Quiet, this);
    follow_->setCheckable(true);
    follow_->setToolTip("Show each change the agent makes");
    connect(follow_, &QPushButton::clicked, this, &AgentBar::follow_requested);
    layout->addWidget(follow_);
    stop_ = make_button("Stop", ButtonKind::Quiet, this);
    stop_->setToolTip("Disconnect agents from this window");
    connect(stop_, &QPushButton::clicked, this, &AgentBar::stop_requested);
    layout->addWidget(stop_);
    allow_ = make_button("Allow agents", ButtonKind::Quiet, this);
    connect(allow_, &QPushButton::clicked, this, &AgentBar::allow_requested);
    layout->addWidget(allow_);
    hide();
}

auto AgentBar::show_agent(const QString& name, const QString& last_action, const bool following) -> void {
    name_->set_text(name);
    action_->set_text(last_action.isEmpty() ? QStringLiteral("Connected") : last_action);
    follow_->setChecked(following);
    follow_->show();
    stop_->show();
    allow_->hide();
    show();
}

auto AgentBar::show_stopped() -> void {
    name_->set_text("Agents stopped");
    action_->set_text("They can't see or change this window");
    follow_->hide();
    stop_->hide();
    allow_->show();
    show();
}

} // namespace vidchopper
