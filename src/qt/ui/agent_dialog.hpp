#pragma once

#include "qt/services/mcp_setup_controller.hpp"

#include <QDialog>
#include <QFrame>

#include <optional>
#include <vector>

class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;

namespace vidchopper {

class TextLabel;

// One agent app: what its state is, what can be done, and the exact change once it has been asked for.
class AgentCard final : public QFrame {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(AgentCard)

public:
    struct Content {
        ClientView view;
        // The result of the last preview or change, when it was for this app.
        std::optional<ResultView> result;
        bool can_apply {false};
        bool busy {false};
    };

    AgentCard(ClientKind client, QWidget* parent);

    auto show_content(const Content& content) -> void;
    [[nodiscard]] auto client() const noexcept -> ClientKind;

signals:
    void preview_requested();
    void apply_requested();
    void copy_requested();
    void dismissed();

private:
    ClientKind client_;
    TextLabel* name_ {nullptr};
    TextLabel* status_ {nullptr};
    TextLabel* detail_ {nullptr};
    TextLabel* file_ {nullptr};
    QPushButton* copy_ {nullptr};
    QPushButton* action_ {nullptr};
    QWidget* change_ {nullptr};
    TextLabel* result_ {nullptr};
    TextLabel* backup_ {nullptr};
    QPlainTextEdit* preview_ {nullptr};
    QPushButton* apply_ {nullptr};
    QPushButton* dismiss_ {nullptr};
};

// Connects VidChopper's MCP server to Claude Code, Claude Desktop and Codex. It shows what McpSetupController reports
// and asks it to act; the detection, the previews and the registration are the code the headless `agent` command runs.
// Nothing is changed until the exact change has been shown and then chosen. The app and the headless server work
// without ever opening this window.
class AgentDialog final : public QDialog {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(AgentDialog)

public:
    AgentDialog(DiscoveryEnvironment discovery, ClientEnvironment clients, QWidget* parent = nullptr);

    [[nodiscard]] auto controller() noexcept -> McpSetupController&;
    [[nodiscard]] auto card(ClientKind client) const -> AgentCard*;

    // Escape cancels a running operation first, and closes the window when nothing is running.
    void reject() override;

private:
    auto build_ui() -> void;
    [[nodiscard]] auto add_card(ClientKind client) -> AgentCard*;
    auto refresh_view() -> void;
    auto show_operation() -> void;
    auto finish_operation() -> void;
    auto copy_configuration(ClientKind client) -> void;
    auto set_status(const QString& text) -> void;

    McpSetupController* controller_ {nullptr};
    // The app whose change or result is on show.
    std::optional<ClientKind> open_client_;
    std::optional<ResultView> result_;

    TextLabel* server_status_ {nullptr};
    TextLabel* server_detail_ {nullptr};
    TextLabel* server_facts_ {nullptr};
    QVBoxLayout* cards_layout_ {nullptr};
    std::vector<AgentCard*> cards_;
    TextLabel* status_line_ {nullptr};
    QPushButton* refresh_button_ {nullptr};
    QPushButton* check_button_ {nullptr};
    QPushButton* cancel_button_ {nullptr};
};

} // namespace vidchopper
