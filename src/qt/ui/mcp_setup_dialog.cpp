#include "qt/ui/mcp_setup_dialog.hpp"

#include "qt/path_utils.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QTableWidget>
#include <QVBoxLayout>

namespace vidchopper {

namespace {

constexpr auto name_column = 0;
constexpr auto status_column = 1;

[[nodiscard]] auto heading(const QString& text, QWidget* parent) -> QLabel* {
    auto* label = new QLabel {text, parent};
    auto font = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

[[nodiscard]] auto text_block(QWidget* parent) -> QLabel* {
    auto* label = new QLabel {parent};
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    label->setFocusPolicy(Qt::NoFocus);
    return label;
}

[[nodiscard]] auto qt_text(const std::string& text) -> QString {
    return utf8_to_qstring(text);
}

[[nodiscard]] auto server_text(const ServerView& server) -> QString {
    auto lines = QStringList {};
    if (server.state != ServerState::NotFound) {
        lines << QStringLiteral("Path: %1").arg(qt_text(server.path));
        lines << QStringLiteral("Version: %1").arg(qt_text(server.version));
        lines << qt_text(server.integrity);
    }
    if (!server.detail.empty()) {
        lines << qt_text(server.detail);
    }
    return lines.join('\n');
}

[[nodiscard]] auto client_text(const ClientView& client) -> QString {
    auto lines = QStringList {qt_text(client.detail)};
    if (!client.client_version.empty()) {
        lines << QStringLiteral("Version: %1").arg(qt_text(client.client_version));
    }
    const bool present =
        client.state != SetupClientState::ClientMissing && client.state != SetupClientState::Unsupported;
    if (present && !client.config_path.empty()) {
        lines << QStringLiteral("Configuration: %1").arg(qt_text(client.config_path));
    }
    if (!client.action_blocked_reason.empty()) {
        lines << qt_text(client.action_blocked_reason);
    }
    return lines.join('\n');
}

} // namespace

McpSetupDialog::McpSetupDialog(DiscoveryEnvironment discovery, ClientEnvironment clients, QWidget* parent)
    : QDialog(parent)
    , controller_ {new McpSetupController {std::move(discovery), std::move(clients), this}} {
    setWindowTitle("MCP Setup");
    resize(720, 640);
    build_ui();
    connect(controller_, &McpSetupController::operation_started, this, &McpSetupDialog::operation_started);
    connect(controller_, &McpSetupController::operation_finished, this, &McpSetupDialog::operation_finished);
    static_cast<void>(controller_->refresh());
}

auto McpSetupDialog::build_ui() -> void {
    auto* layout = new QVBoxLayout {this};

    auto* intro = new QLabel {"Agents can register VidChopper's MCP server themselves. This screen is optional.", this};
    intro->setWordWrap(true);
    layout->addWidget(intro);

    layout->addWidget(heading("VidChopper MCP server", this));
    server_status_ = new QLabel {this};
    server_status_->setAccessibleName("MCP server status");
    layout->addWidget(server_status_);
    server_detail_ = text_block(this);
    server_detail_->setAccessibleName("MCP server details");
    layout->addWidget(server_detail_);
    media_detail_ = text_block(this);
    media_detail_->setAccessibleName("FFmpeg status");
    layout->addWidget(media_detail_);

    layout->addWidget(heading("Agent clients", this));
    clients_table_ = new QTableWidget {0, 2, this};
    clients_table_->setHorizontalHeaderLabels({"Client", "Status"});
    clients_table_->verticalHeader()->setVisible(false);
    clients_table_->horizontalHeader()->setStretchLastSection(true);
    clients_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    clients_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    clients_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    clients_table_->setFocusPolicy(Qt::StrongFocus);
    clients_table_->setAccessibleName("Agent clients");
    clients_table_->setAccessibleDescription("Use the arrow keys to choose a client.");
    clients_table_->setMaximumHeight(130);
    layout->addWidget(clients_table_);
    client_detail_ = text_block(this);
    client_detail_->setAccessibleName("Selected client details");
    layout->addWidget(client_detail_);

    layout->addWidget(heading("Change", this));
    result_headline_ = text_block(this);
    result_headline_->setAccessibleName("Result");
    layout->addWidget(result_headline_);
    preview_text_ = new QPlainTextEdit {this};
    preview_text_->setReadOnly(true);
    preview_text_->setLineWrapMode(QPlainTextEdit::NoWrap);
    preview_text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    preview_text_->setAccessibleName("Preview of the change");
    layout->addWidget(preview_text_, 1);

    status_line_ = text_block(this);
    status_line_->setAccessibleName("Operation status");
    layout->addWidget(status_line_);

    auto* buttons = new QHBoxLayout {};
    const auto add_button = [this, buttons](const QString& text) -> QPushButton* {
        auto* button = new QPushButton {text, this};
        button->setAutoDefault(false);
        button->setDefault(false);
        buttons->addWidget(button);
        return button;
    };
    refresh_button_ = add_button("Re&fresh");
    check_button_ = add_button("Check &server");
    preview_button_ = add_button("&Preview change");
    apply_button_ = add_button("&Register");
    copy_button_ = add_button("Copy &configuration");
    buttons->addStretch(1);
    cancel_button_ = add_button("Cancel &operation");
    close_button_ = add_button("C&lose");
    layout->addLayout(buttons);

    connect(refresh_button_, &QPushButton::clicked, this, [this]() { static_cast<void>(controller_->refresh()); });
    connect(check_button_, &QPushButton::clicked, this, [this]() { static_cast<void>(controller_->check_server()); });
    connect(preview_button_, &QPushButton::clicked, this, &McpSetupDialog::preview_clicked);
    connect(apply_button_, &QPushButton::clicked, this, &McpSetupDialog::apply_clicked);
    connect(copy_button_, &QPushButton::clicked, this, &McpSetupDialog::copy_clicked);
    connect(cancel_button_, &QPushButton::clicked, this, [this]() { controller_->cancel(); });
    connect(close_button_, &QPushButton::clicked, this, &QDialog::close);
    connect(clients_table_, &QTableWidget::itemSelectionChanged, this, &McpSetupDialog::selection_changed);

    setTabOrder(clients_table_, refresh_button_);
    setTabOrder(refresh_button_, check_button_);
    setTabOrder(check_button_, preview_button_);
    setTabOrder(preview_button_, apply_button_);
    setTabOrder(apply_button_, copy_button_);
    setTabOrder(copy_button_, preview_text_);
    setTabOrder(preview_text_, cancel_button_);
    setTabOrder(cancel_button_, close_button_);
    update_buttons();
}

auto McpSetupDialog::controller() noexcept -> McpSetupController& {
    return *controller_;
}

auto McpSetupDialog::selected_client() const -> std::optional<ClientKind> {
    const int row = clients_table_->currentRow();
    if (row < 0 || static_cast<size_t>(row) >= controller_->view().clients.size()) {
        return std::nullopt;
    }
    return controller_->view().clients[static_cast<size_t>(row)].kind;
}

auto McpSetupDialog::select_client(const ClientKind client) -> void {
    const auto& rows = controller_->view().clients;
    for (auto index = size_t {0}; index < rows.size(); ++index) {
        if (rows[index].kind == client) {
            clients_table_->selectRow(static_cast<int>(index));
            return;
        }
    }
}

void McpSetupDialog::reject() {
    if (controller_->busy()) {
        controller_->cancel();
        return;
    }
    QDialog::reject();
}

void McpSetupDialog::operation_started() {
    switch (controller_->running_operation()) {
    case SetupOperation::Refresh:
        set_status("Looking for the server and the agent apps...");
        break;
    case SetupOperation::CheckServer:
        set_status("Starting the server to check it...");
        break;
    case SetupOperation::Preview:
        set_status("Preparing the preview...");
        break;
    case SetupOperation::Apply:
        set_status("Working...");
        break;
    }
    update_buttons();
}

void McpSetupDialog::operation_finished() {
    fill_view();
    show_report();
    update_buttons();
}

void McpSetupDialog::selection_changed() {
    show_selected_client();
    if (has_result_ && selected_client() != result_client_) {
        result_headline_->clear();
        preview_text_->clear();
        has_result_ = false;
    }
    update_buttons();
}

void McpSetupDialog::preview_clicked() {
    if (const auto client = selected_client(); client.has_value()) {
        static_cast<void>(controller_->preview(*client));
    }
}

void McpSetupDialog::apply_clicked() {
    if (const auto client = selected_client(); client.has_value()) {
        static_cast<void>(controller_->apply(*client));
    }
}

void McpSetupDialog::copy_clicked() {
    const auto client = selected_client();
    if (!client.has_value()) {
        return;
    }
    for (const ClientView& row : controller_->view().clients) {
        if (row.kind == *client && !row.manual_configuration.empty()) {
            QGuiApplication::clipboard()->setText(qt_text(row.manual_configuration));
            set_status(QStringLiteral("Copied the configuration for %1.").arg(qt_text(row.name)));
        }
    }
}

auto McpSetupDialog::fill_view() -> void {
    const SetupView& view = controller_->view();
    server_status_->setText(qt_text(view.server.status));
    server_detail_->setText(server_text(view.server));
    media_detail_->setText(qt_text(view.server.media_detail));

    const auto previous = selected_client();
    const QSignalBlocker blocker {clients_table_};
    clients_table_->setRowCount(static_cast<int>(view.clients.size()));
    for (auto index = size_t {0}; index < view.clients.size(); ++index) {
        const ClientView& client = view.clients[index];
        const auto row = static_cast<int>(index);
        auto* name = new QTableWidgetItem {qt_text(client.name)};
        auto* status = new QTableWidgetItem {qt_text(client.status)};
        name->setToolTip(qt_text(client.detail));
        status->setToolTip(qt_text(client.detail));
        clients_table_->setItem(row, name_column, name);
        clients_table_->setItem(row, status_column, status);
    }
    clients_table_->resizeColumnToContents(name_column);

    // Keep the chosen client; otherwise start on the first one that something can be done for.
    auto row = -1;
    for (auto index = size_t {0}; index < view.clients.size() && row < 0; ++index) {
        if (previous.has_value() && view.clients[index].kind == *previous) {
            row = static_cast<int>(index);
        }
    }
    for (auto index = size_t {0}; index < view.clients.size() && row < 0; ++index) {
        if (view.clients[index].action != SetupAction::None) {
            row = static_cast<int>(index);
        }
    }
    row = row < 0 ? 0 : row;
    if (!view.clients.empty()) {
        clients_table_->setCurrentCell(row, name_column);
        clients_table_->selectRow(row);
    }
    show_selected_client();
}

auto McpSetupDialog::show_selected_client() -> void {
    const auto client = selected_client();
    client_detail_->clear();
    if (!client.has_value()) {
        return;
    }
    for (const ClientView& row : controller_->view().clients) {
        if (row.kind == *client) {
            client_detail_->setText(client_text(row));
            apply_button_->setText(row.action == SetupAction::Remove ? "Remove en&try" : "&Register");
        }
    }
}

auto McpSetupDialog::show_report() -> void {
    const SetupOperationReport& report = controller_->last_report();
    if (report.cancelled) {
        set_status("Cancelled. Nothing was changed.");
        return;
    }
    if (report.operation == SetupOperation::Refresh) {
        set_status("Refreshed.");
    } else if (report.operation == SetupOperation::CheckServer) {
        set_status("Server checked.");
    } else if (report.result.has_value()) {
        const ResultView& result = *report.result;
        result_client_ = report.client;
        has_result_ = true;
        result_headline_->setText(qt_text(result.headline + (result.detail.empty() ? "" : "\n" + result.detail)));
        preview_text_->setPlainText(qt_text(result.preview));
        const bool preview = report.operation == SetupOperation::Preview;
        set_status(result.ok ? (preview ? "Preview ready." : "Done.") : "Not changed.");
    }
}

auto McpSetupDialog::set_status(const QString& text) -> void {
    status_line_->setText(text);
}

auto McpSetupDialog::update_buttons() -> void {
    const bool busy = controller_->busy();
    const bool ready = controller_->has_status();
    const auto client = selected_client();
    auto can_preview = false;
    auto can_apply = false;
    auto can_copy = false;
    if (client.has_value() && ready && !busy) {
        for (const ClientView& row : controller_->view().clients) {
            if (row.kind == *client) {
                can_preview = row.action != SetupAction::None && row.action_enabled;
                can_copy = !row.manual_configuration.empty();
            }
        }
        can_apply = controller_->can_apply(*client);
    }
    refresh_button_->setEnabled(!busy);
    check_button_->setEnabled(ready && !busy && controller_->view().server.state != ServerState::NotFound);
    preview_button_->setEnabled(can_preview);
    apply_button_->setEnabled(can_apply);
    copy_button_->setEnabled(can_copy);
    cancel_button_->setEnabled(busy);
}

} // namespace vidchopper
