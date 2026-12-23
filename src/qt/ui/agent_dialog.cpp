#include "qt/ui/agent_dialog.hpp"

#include "qt/path_utils.hpp"
#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"

#include <QClipboard>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto longest_preview_lines = qsizetype {12};

[[nodiscard]] auto tone_of(const SetupClientState state) -> QString {
    switch (state) {
    case SetupClientState::Registered:
    case SetupClientState::RestartNeeded:
        return QStringLiteral("good");
    case SetupClientState::ConfigProblem:
    case SetupClientState::ConflictOtherInstall:
    case SetupClientState::ConflictOtherServer:
    case SetupClientState::ServerCheckFailed:
        return QStringLiteral("bad");
    case SetupClientState::ClientMissing:
    case SetupClientState::Unsupported:
    case SetupClientState::NotRegistered:
        return QStringLiteral("faint");
    }
    return {};
}

// The other states say enough in their name; their detail waits until someone asks for the change.
[[nodiscard]] auto needs_explaining(const SetupClientState state) -> bool {
    return state != SetupClientState::ClientMissing && state != SetupClientState::NotRegistered
        && state != SetupClientState::Registered;
}

auto show_text(TextLabel* label, const QString& text) -> void {
    label->set_text(text);
    label->setVisible(!text.isEmpty());
}

[[nodiscard]] auto text_block(LabelStyle style, QWidget* parent) -> TextLabel* {
    auto* label = new TextLabel {{}, std::move(style), parent};
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->hide();
    return label;
}

[[nodiscard]] auto joined(const std::initializer_list<const std::string*> texts) -> QString {
    auto lines = QStringList {};
    for (const std::string* text : texts) {
        if (!text->empty()) {
            lines << utf8_to_qstring(*text);
        }
    }
    return lines.join('\n');
}

} // namespace

AgentCard::AgentCard(const ClientKind client, QWidget* parent)
    : QFrame(parent)
    , client_ {client} {
    auto* layout = new QVBoxLayout {this};
    layout->setContentsMargins(0, theme::scaled(12), 0, theme::scaled(12));
    layout->setSpacing(theme::scaled(6));
    auto* top = new QHBoxLayout {};
    top->setSpacing(theme::scaled(8));
    auto* words = new QVBoxLayout {};
    words->setSpacing(theme::scaled(1));
    name_ = new TextLabel {{}, {.strong = true}, this};
    status_ = new TextLabel {{}, {.size = 0.92}, this};
    status_->setAccessibleName("Status");
    words->addWidget(name_);
    words->addWidget(status_);
    top->addLayout(words, 1);
    copy_ = make_button("Copy settings", ButtonKind::Quiet, this);
    copy_->setToolTip("Copy the entry, to add it yourself");
    action_ = make_button({}, ButtonKind::Normal, this);
    top->addWidget(copy_);
    top->addWidget(action_);
    layout->addLayout(top);
    detail_ = text_block({.size = 0.92, .tone = "dim"}, this);
    detail_->setAccessibleName("Details");
    layout->addWidget(detail_);

    change_ = new QWidget {this};
    auto* change = new QVBoxLayout {change_};
    change->setContentsMargins(0, theme::scaled(2), 0, 0);
    change->setSpacing(theme::scaled(8));
    result_ = text_block({.tone = "dim"}, change_);
    result_->setAccessibleName("Result");
    change->addWidget(result_);
    file_ = new TextLabel {{}, {.size = 0.92, .tone = "faint", .elide = Qt::ElideMiddle}, change_};
    file_->setAccessibleName("Settings file");
    change->addWidget(file_);
    backup_ = new TextLabel {{}, {.size = 0.92, .tone = "faint", .elide = Qt::ElideMiddle}, change_};
    backup_->setAccessibleName("Previous file");
    change->addWidget(backup_);
    preview_ = new QPlainTextEdit {change_};
    preview_->setReadOnly(true);
    preview_->setLineWrapMode(QPlainTextEdit::NoWrap);
    preview_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    preview_->setAccessibleName("The exact change");
    change->addWidget(preview_);
    auto* buttons = new QHBoxLayout {};
    buttons->setSpacing(theme::scaled(8));
    apply_ = make_button({}, ButtonKind::Primary, change_);
    dismiss_ = make_button("Cancel", ButtonKind::Quiet, change_);
    buttons->addWidget(apply_);
    buttons->addWidget(dismiss_);
    buttons->addStretch(1);
    change->addLayout(buttons);
    layout->addWidget(change_);
    change_->hide();

    connect(copy_, &QPushButton::clicked, this, &AgentCard::copy_requested);
    connect(action_, &QPushButton::clicked, this, &AgentCard::preview_requested);
    connect(apply_, &QPushButton::clicked, this, &AgentCard::apply_requested);
    connect(dismiss_, &QPushButton::clicked, this, &AgentCard::dismissed);
}

auto AgentCard::client() const noexcept -> ClientKind {
    return client_;
}

auto AgentCard::show_content(const Content& content) -> void {
    const ClientView& view = content.view;
    const QString name = utf8_to_qstring(view.name);
    const bool removes = view.action == SetupAction::Remove;
    const bool deciding = content.result.has_value() && content.can_apply;
    name_->set_text(name);
    set_style_property(*status_, "tone", tone_of(view.state));
    status_->set_text(utf8_to_qstring(view.status));
    const bool explains = needs_explaining(view.state) && !content.result.has_value();
    show_text(detail_, explains ? joined({&view.detail, &view.action_blocked_reason}) : QString {});

    action_->setText(removes ? QStringLiteral("Remove…") : QStringLiteral("Register…"));
    action_->setAccessibleName(
        removes ? QStringLiteral("Remove from %1…").arg(name) : QStringLiteral("Register with %1…").arg(name));
    action_->setVisible(view.action != SetupAction::None && !deciding);
    action_->setEnabled(view.action_enabled && !content.busy);
    action_->setToolTip(utf8_to_qstring(view.action_blocked_reason));
    copy_->setVisible(!view.manual_configuration.empty() && !removes && !deciding);
    copy_->setAccessibleName(QStringLiteral("Copy settings for %1").arg(name));

    change_->setVisible(content.result.has_value());
    if (!content.result.has_value()) {
        return;
    }
    const ResultView& result = *content.result;
    // After a change, how to restart the app follows what was done.
    const auto next_step = !deciding && needs_explaining(view.state) ? view.detail : std::string {};
    show_text(result_, joined({&result.headline, &result.detail, &next_step}));
    show_text(file_, deciding ? utf8_to_qstring(view.config_path) : QString {});
    show_text(backup_,
        result.backup_path.empty() ? QString {}
                                   : QStringLiteral("Previous file: %1").arg(utf8_to_qstring(result.backup_path)));
    const QString preview = utf8_to_qstring(result.preview).trimmed();
    preview_->setPlainText(preview);
    preview_->setVisible(deciding && !preview.isEmpty());
    const auto lines = static_cast<int>((std::min)(preview.count('\n') + 1, longest_preview_lines));
    preview_->setFixedHeight(preview_->fontMetrics().lineSpacing() * lines
        + preview_->horizontalScrollBar()->sizeHint().height() + theme::scaled(20));
    apply_->setText(
        removes ? QStringLiteral("Remove from %1").arg(name) : QStringLiteral("Register with %1").arg(name));
    apply_->setVisible(deciding);
    apply_->setEnabled(!content.busy);
    dismiss_->setVisible(deciding);
}

AgentDialog::AgentDialog(DiscoveryEnvironment discovery, ClientEnvironment clients, QWidget* parent)
    : QDialog(parent)
    , controller_ {new McpSetupController {std::move(discovery), std::move(clients), this}} {
    setWindowTitle("Connect an agent");
    // The window itself takes the first focus, so no button looks chosen before Tab is pressed.
    setFocusPolicy(Qt::StrongFocus);
    setFocus();
    resize(theme::scaled(640), theme::scaled(600));
    build_ui();
    connect(controller_, &McpSetupController::operation_started, this, &AgentDialog::show_operation);
    connect(controller_, &McpSetupController::operation_finished, this, &AgentDialog::finish_operation);
    static_cast<void>(controller_->refresh());
}

auto AgentDialog::build_ui() -> void {
    auto* layout = new QVBoxLayout {this};
    layout->setContentsMargins(theme::scaled(20), theme::scaled(16), theme::scaled(20), theme::scaled(12));
    layout->setSpacing(theme::scaled(6));
    layout->addWidget(new TextLabel {"Connect an agent", {.size = 1.15, .strong = true}, this});
    auto* explanation = new TextLabel {
        "Let an AI agent on this computer read videos and export clips with VidChopper. It can't replace or delete "
        "your files.",
        {.tone = "dim"},
        this};
    explanation->setWordWrap(true);
    layout->addWidget(explanation);
    server_status_ = text_block({.tone = "bad"}, this);
    server_status_->setAccessibleName("Server status");
    layout->addWidget(server_status_);
    server_detail_ = text_block({.size = 0.92, .tone = "dim"}, this);
    server_detail_->setAccessibleName("Server details");
    layout->addWidget(server_detail_);
    layout->addSpacing(theme::scaled(6));
    layout->addWidget(make_rule(Qt::Horizontal, this));

    auto* scroll = new QScrollArea {this};
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFocusPolicy(Qt::NoFocus);
    auto* content = new QWidget {scroll};
    cards_layout_ = new QVBoxLayout {content};
    cards_layout_->setContentsMargins(0, 0, theme::scaled(4), 0);
    cards_layout_->setSpacing(0);
    cards_layout_->addStretch(1);
    scroll->setWidget(content);
    layout->addWidget(scroll, 1);

    server_facts_ = new TextLabel {{}, {.size = 0.92, .tone = "faint", .elide = Qt::ElideMiddle}, this};
    server_facts_->setAccessibleName("Server");
    layout->addWidget(server_facts_);
    status_line_ = text_block({.size = 0.92, .tone = "dim"}, this);
    status_line_->setAccessibleName("Progress");
    layout->addWidget(status_line_);

    auto* buttons = new QHBoxLayout {};
    buttons->setSpacing(theme::scaled(8));
    refresh_button_ = make_button("Refresh", ButtonKind::Quiet, this);
    check_button_ = make_button("Test the server", ButtonKind::Quiet, this);
    cancel_button_ = make_button("Stop", ButtonKind::Normal, this);
    auto* close = make_button("Close", ButtonKind::Normal, this);
    buttons->addWidget(refresh_button_);
    buttons->addWidget(check_button_);
    buttons->addStretch(1);
    buttons->addWidget(cancel_button_);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(refresh_button_, &QPushButton::clicked, this, [this]() {
        open_client_.reset();
        static_cast<void>(controller_->refresh());
    });
    connect(check_button_, &QPushButton::clicked, this, [this]() { static_cast<void>(controller_->check_server()); });
    connect(cancel_button_, &QPushButton::clicked, this, [this]() { controller_->cancel(); });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    refresh_view();
}

auto AgentDialog::controller() noexcept -> McpSetupController& {
    return *controller_;
}

auto AgentDialog::card(const ClientKind client) const -> AgentCard* {
    const auto found =
        std::ranges::find_if(cards_, [client](const AgentCard* card) -> bool { return card->client() == client; });
    return found == cards_.end() ? nullptr : *found;
}

auto AgentDialog::add_card(const ClientKind client) -> AgentCard* {
    QWidget* parent = cards_layout_->parentWidget();
    // Before the stretch that keeps the cards at the top.
    if (!cards_.empty()) {
        cards_layout_->insertWidget(cards_layout_->count() - 1, make_rule(Qt::Horizontal, parent));
    }
    auto* card = new AgentCard {client, parent};
    connect(card, &AgentCard::preview_requested, this, [this, client]() {
        static_cast<void>(controller_->preview(client));
    });
    connect(
        card, &AgentCard::apply_requested, this, [this, client]() { static_cast<void>(controller_->apply(client)); });
    connect(card, &AgentCard::copy_requested, this, [this, client]() { copy_configuration(client); });
    connect(card, &AgentCard::dismissed, this, [this]() {
        open_client_.reset();
        refresh_view();
    });
    cards_layout_->insertWidget(cards_layout_->count() - 1, card);
    // The layout of an open window would show it only on a later pass.
    card->show();
    cards_.push_back(card);
    return card;
}

void AgentDialog::reject() {
    if (controller_->busy()) {
        controller_->cancel();
        return;
    }
    QDialog::reject();
}

auto AgentDialog::show_operation() -> void {
    switch (controller_->running_operation()) {
    case SetupOperation::Refresh:
        set_status("Looking for the server and the agent apps…");
        break;
    case SetupOperation::CheckServer:
        set_status("Starting the server to test it…");
        break;
    case SetupOperation::Preview:
        set_status("Testing the server and preparing the change…");
        break;
    case SetupOperation::Apply:
        set_status("Making the change…");
        break;
    }
    refresh_view();
}

auto AgentDialog::finish_operation() -> void {
    const SetupOperationReport& report = controller_->last_report();
    result_.reset();
    set_status({});
    if (report.cancelled) {
        open_client_.reset();
        set_status("Cancelled. Nothing was changed.");
    } else if (report.operation == SetupOperation::Preview || report.operation == SetupOperation::Apply) {
        open_client_ = report.client;
        result_ = report.result;
    } else if (report.operation == SetupOperation::CheckServer
        && controller_->view().server.state == ServerState::CheckPassed) {
        set_status("The server works.");
    }
    refresh_view();
}

auto AgentDialog::refresh_view() -> void {
    const SetupView& view = controller_->view();
    const bool busy = controller_->busy();
    const bool ready = controller_->has_status();
    const bool found = view.server.state != ServerState::NotFound;
    const bool broken = !found || view.server.state == ServerState::CheckFailed;
    show_text(server_status_,
        ready && broken ? QStringLiteral("VidChopper's server: %1").arg(utf8_to_qstring(view.server.status))
                        : QString {});
    show_text(server_detail_,
        ready ? joined({&view.server.integrity, &view.server.detail, &view.server.media_detail}) : QString {});
    show_text(server_facts_,
        ready && found ? QStringLiteral("Server %1: %2")
                             .arg(utf8_to_qstring(view.server.version), utf8_to_qstring(view.server.path))
                       : QString {});

    for (const ClientView& client : view.clients) {
        AgentCard* shown = card(client.kind);
        if (shown == nullptr) {
            shown = add_card(client.kind);
        }
        const bool open = open_client_ == client.kind;
        shown->show_content(AgentCard::Content {
            .view = client,
            .result = open ? result_ : std::nullopt,
            .can_apply = open && controller_->can_apply(client.kind),
            .busy = busy,
        });
    }
    refresh_button_->setEnabled(!busy);
    check_button_->setEnabled(ready && !busy && found);
    cancel_button_->setVisible(busy);
}

auto AgentDialog::copy_configuration(const ClientKind client) -> void {
    const std::vector<ClientView>& clients = controller_->view().clients;
    const auto found = std::ranges::find(clients, client, &ClientView::kind);
    if (found == clients.end()) {
        return;
    }
    QGuiApplication::clipboard()->setText(utf8_to_qstring(found->manual_configuration));
    set_status(QStringLiteral("Copied the settings for %1.").arg(utf8_to_qstring(found->name)));
}

auto AgentDialog::set_status(const QString& text) -> void {
    show_text(status_line_, text);
}

} // namespace vidchopper
