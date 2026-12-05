#pragma once

#include "qt/services/mcp_setup_controller.hpp"

#include <QDialog>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace vidchopper {

class FactRows;

// The optional, human-facing way to connect VidChopper's MCP server to Claude
// Code, Claude Desktop and Codex. It shows what McpSetupController reports and
// asks it to act; the detection, the previews and the registration are the code
// the headless `agent` command runs. Nothing is changed until the user has
// previewed a change and then chosen it. The app and the headless server work
// without ever opening this screen.
class McpSetupDialog final : public QDialog {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(McpSetupDialog)

public:
    McpSetupDialog(DiscoveryEnvironment discovery, ClientEnvironment clients, QWidget* parent = nullptr);

    [[nodiscard]] auto controller() noexcept -> McpSetupController&;
    [[nodiscard]] auto selected_client() const -> std::optional<ClientKind>;
    auto select_client(ClientKind client) -> void;

    // Escape cancels a running operation first, and closes the screen when
    // nothing is running.
    void reject() override;

private slots:
    void operation_started();
    void operation_finished();
    void selection_changed();
    void preview_clicked();
    void apply_clicked();
    void copy_clicked();

private:
    auto build_ui() -> void;
    auto fill_view() -> void;
    auto update_buttons() -> void;
    auto show_selected_client() -> void;
    auto show_report() -> void;
    auto clear_result() -> void;
    auto set_status(const QString& text) -> void;

    McpSetupController* controller_ {nullptr};
    ClientKind result_client_ {ClientKind::ClaudeCode};
    bool has_result_ {false};

    QLabel* server_status_ {nullptr};
    FactRows* server_facts_ {nullptr};
    QLabel* server_detail_ {nullptr};
    QLabel* media_detail_ {nullptr};
    QTableWidget* clients_table_ {nullptr};
    QLabel* client_detail_ {nullptr};
    FactRows* client_facts_ {nullptr};
    // The result of the last preview or change; hidden until there is one.
    QWidget* change_section_ {nullptr};
    QWidget* filler_ {nullptr};
    QLabel* result_headline_ {nullptr};
    FactRows* result_facts_ {nullptr};
    QPlainTextEdit* preview_text_ {nullptr};
    QLabel* status_line_ {nullptr};
    QPushButton* refresh_button_ {nullptr};
    QPushButton* check_button_ {nullptr};
    QPushButton* preview_button_ {nullptr};
    QPushButton* apply_button_ {nullptr};
    QPushButton* copy_button_ {nullptr};
    QPushButton* cancel_button_ {nullptr};
    QPushButton* close_button_ {nullptr};
};

} // namespace vidchopper
