#include "qt/ui/mcp_setup_dialog.hpp"

#include "qt/path_utils.hpp"
#include "qt/ui/fact_rows.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QTableWidget>
#include <QVBoxLayout>

#include <string>
#include <utility>
#include <vector>

namespace vidchopper {

namespace {

constexpr auto name_column = 0;
constexpr auto status_column = 1;
// Between the screen's sections, and between a heading and what it heads.
constexpr auto section_spacing = 14;
constexpr auto section_inner_spacing = 4;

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

[[nodiscard]] auto section() -> QVBoxLayout* {
    auto* layout = new QVBoxLayout {};
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(section_inner_spacing);
    return layout;
}

// Text that is empty is not shown at all, so it takes no room.
auto show_text(QLabel* label, const QString& text) -> void {
    label->setText(text);
    label->setVisible(!text.isEmpty());
}

} // namespace

McpSetupDialog::McpSetupDialog(DiscoveryEnvironment discovery, ClientEnvironment clients, QWidget* parent)
    : QDialog(parent)
    , controller_ {new McpSetupController {std::move(discovery), std::move(clients), this}} {
    setWindowTitle("MCP Setup");
    resize(760, 600);
    build_ui();
    connect(controller_, &McpSetupController::operation_started, this, &McpSetupDialog::operation_started);
    connect(controller_, &McpSetupController::operation_finished, this, &McpSetupDialog::operation_finished);
    static_cast<void>(controller_->refresh());
}

auto McpSetupDialog::build_ui() -> void {
    auto* layout = new QVBoxLayout {this};
    layout->setSpacing(section_spacing);

    auto* server = section();
    server->addWidget(heading("VidChopper MCP server", this));
    server_status_ = new QLabel {this};
    server_status_->setAccessibleName("MCP server status");
    server->addWidget(server_status_);
    server_facts_ = new FactRows {this};
    server->addWidget(server_facts_);
    server_detail_ = text_block(this);
    server_detail_->setAccessibleName("MCP server details");
    server->addWidget(server_detail_);
    media_detail_ = text_block(this);
    media_detail_->setAccessibleName("FFmpeg status");
    server->addWidget(media_detail_);
    layout->addLayout(server);

    auto* clients = section();
    clients->addWidget(heading("Agent clients", this));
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
    clients_table_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    clients->addWidget(clients_table_);
    layout->addLayout(clients);

    auto* selected = section();
    client_detail_ = text_block(this);
    client_detail_->setAccessibleName("Selected client details");
    selected->addWidget(client_detail_);
    client_facts_ = new FactRows {this};
    selected->addWidget(client_facts_);
    layout->addLayout(selected);

    change_section_ = new QWidget {this};
    auto* change = section();
    change_section_->setLayout(change);
    change->addWidget(heading("Change", change_section_));
    result_headline_ = text_block(change_section_);
    result_headline_->setAccessibleName("Result");
    change->addWidget(result_headline_);
    result_facts_ = new FactRows {change_section_};
    change->addWidget(result_facts_);
    preview_text_ = new QPlainTextEdit {change_section_};
    preview_text_->setReadOnly(true);
    preview_text_->setLineWrapMode(QPlainTextEdit::NoWrap);
    preview_text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    preview_text_->setAccessibleName("Preview of the change");
    change->addWidget(preview_text_, 1);
    change->addStretch(0); // Takes the leftover room while there is no preview to show.
    layout->addWidget(change_section_, 1);
    change_section_->hide();
    // Takes the room the Change section will use, so the other sections do not
    // stretch while it is hidden.
    filler_ = new QWidget {this};
    layout->addWidget(filler_, 1);

    status_line_ = text_block(this);
    status_line_->setAccessibleName("Operation status");
    status_line_->hide();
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
    // The button says Register or Remove entry; it keeps room for the longer one.
    apply_button_->setMinimumWidth(QPushButton {"Remove en&try"}.sizeHint().width());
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
        clear_result();
    }
    if (!controller_->busy()) {
        set_status({});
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
    show_text(server_status_, qt_text(view.server.status));
    auto facts = std::vector<std::pair<QString, QString>> {};
    if (view.server.state != ServerState::NotFound) {
        facts.emplace_back("Path", qt_text(view.server.path));
        facts.emplace_back("Version", qt_text(view.server.version));
    }
    server_facts_->set_rows(facts);
    auto notes = QStringList {};
    for (const std::string* text : {&view.server.integrity, &view.server.detail}) {
        if (!text->empty()) {
            notes << qt_text(*text);
        }
    }
    show_text(server_detail_, notes.join('\n'));
    show_text(media_detail_, qt_text(view.server.media_detail));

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
    // Tall enough for every row, so the table never scrolls: a client is never hidden below the fold.
    clients_table_->setFixedHeight(clients_table_->horizontalHeader()->height()
        + clients_table_->rowHeight(0) * clients_table_->rowCount() + 2 * clients_table_->frameWidth());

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
    client_detail_->hide();
    client_facts_->set_rows({});
    if (!client.has_value()) {
        return;
    }
    for (const ClientView& row : controller_->view().clients) {
        if (row.kind != *client) {
            continue;
        }
        auto lines = QStringList {};
        for (const std::string* text : {&row.detail, &row.action_blocked_reason}) {
            if (!text->empty()) {
                lines << qt_text(*text);
            }
        }
        show_text(client_detail_, lines.join('\n'));
        const bool present = row.state != SetupClientState::ClientMissing && row.state != SetupClientState::Unsupported;
        auto facts = std::vector<std::pair<QString, QString>> {};
        if (!row.client_version.empty()) {
            facts.emplace_back("Version", qt_text(row.client_version));
        }
        // A configuration problem names the file already.
        if (present && !row.config_path.empty() && row.detail.find(row.config_path) == std::string::npos) {
            facts.emplace_back("Configuration", qt_text(row.config_path));
        }
        client_facts_->set_rows(facts);
        apply_button_->setText(row.action == SetupAction::Remove ? "Remove en&try" : "&Register");
    }
}

auto McpSetupDialog::clear_result() -> void {
    result_headline_->clear();
    result_facts_->set_rows({});
    preview_text_->clear();
    has_result_ = false;
    change_section_->hide();
    filler_->show();
}

auto McpSetupDialog::show_report() -> void {
    const SetupOperationReport& report = controller_->last_report();
    // Only what the screen cannot already show is said here: a refresh or a check
    // is its own result.
    set_status({});
    if (report.cancelled) {
        set_status("Cancelled. Nothing was changed.");
        return;
    }
    if (report.operation == SetupOperation::Refresh || report.operation == SetupOperation::CheckServer
        || !report.result.has_value()) {
        return;
    }
    const ResultView& result = *report.result;
    result_client_ = report.client;
    has_result_ = true;
    show_text(result_headline_, qt_text(result.headline + (result.detail.empty() ? "" : "\n" + result.detail)));
    auto facts = std::vector<std::pair<QString, QString>> {};
    if (!result.backup_path.empty()) {
        facts.emplace_back("Previous file", qt_text(result.backup_path));
    }
    result_facts_->set_rows(facts);
    preview_text_->setPlainText(qt_text(result.preview));
    preview_text_->setVisible(!result.preview.empty());
    change_section_->show();
    filler_->hide();
}

auto McpSetupDialog::set_status(const QString& text) -> void {
    show_text(status_line_, text);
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
    cancel_button_->setVisible(busy);
}

} // namespace vidchopper
