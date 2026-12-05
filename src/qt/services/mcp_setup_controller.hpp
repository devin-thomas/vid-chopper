#pragma once

#include "acquisition/setup_view.hpp"

#include <QObject>

#include <map>
#include <memory>
#include <optional>

namespace vidchopper {

enum class SetupOperation : u8 {
    Refresh = 0,
    CheckServer = 1,
    Preview = 2,
    Apply = 3,
};

// What the last operation did, for the screen to say in words.
struct SetupOperationReport {
    SetupOperation operation {SetupOperation::Refresh};
    ClientKind client {ClientKind::ClaudeCode};
    // The user cancelled and the operation did not complete. Nothing was changed.
    bool cancelled {false};
    // A preview or a registration.
    std::optional<ResultView> result;
    // An explicit server check.
    std::optional<HandshakeResult> server_check;
};

// Runs the MCP setup operations of the desktop app off the UI thread, with the same functions the headless
// `agent` command calls (agent_setup.hpp, register_client, unregister_client). It never changes anything on its
// own: refreshing, previewing and checking only read, and registering or removing is accepted only for a client
// whose change was previewed since the last refresh, which is the user's authorization for exactly that change.
// One operation runs at a time. Cancelling stops the child processes it started (the server check, the
// client's version command), so a registration that was cancelled before the server check passed writes nothing.
class McpSetupController final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(McpSetupController)

public:
    McpSetupController(DiscoveryEnvironment discovery, ClientEnvironment clients, QObject* parent = nullptr);
    ~McpSetupController() override;

    [[nodiscard]] auto busy() const noexcept -> bool;
    [[nodiscard]] auto running_operation() const noexcept -> SetupOperation;
    // False until the first refresh has finished.
    [[nodiscard]] auto has_status() const noexcept -> bool;
    [[nodiscard]] auto view() const noexcept -> const SetupView&;
    [[nodiscard]] auto last_report() const noexcept -> const SetupOperationReport&;
    // Registering or removing is allowed for this client: its change was previewed and nothing was refreshed or
    // changed since.
    [[nodiscard]] auto can_apply(ClientKind client) const noexcept -> bool;

    // Each returns false, and does nothing, when another operation is running or the request is not allowed.
    auto refresh() -> bool;
    auto check_server() -> bool;
    auto preview(ClientKind client) -> bool;
    auto apply(ClientKind client) -> bool;
    auto cancel() -> void;

signals:
    void operation_started();
    // The operation ended, completed or cancelled. view() and last_report() describe the result.
    void operation_finished();

private:
    struct TaskState;
    struct Outcome;

    [[nodiscard]] auto row_for(ClientKind client) const -> const ClientView*;
    [[nodiscard]] auto start(SetupOperation operation, ClientKind client, SetupAction action) -> bool;
    auto complete(const std::shared_ptr<TaskState>& task, Outcome outcome) -> void;

    DiscoveryEnvironment discovery_;
    ClientEnvironment clients_;
    AgentSetupStatus status_;
    SetupNotes notes_;
    SetupView view_;
    SetupOperationReport report_;
    std::map<ClientKind, SetupAction> previewed_;
    std::shared_ptr<TaskState> task_;
    SetupOperation running_ {SetupOperation::Refresh};
    bool has_status_ {false};
};

} // namespace vidchopper
