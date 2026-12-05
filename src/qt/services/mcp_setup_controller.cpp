#include "qt/services/mcp_setup_controller.hpp"

#include <QMetaObject>
#include <QThread>

#include <mutex>
#include <stop_token>
#include <utility>

namespace vidchopper {

namespace {

// Every child process the operation starts watches the operation's stop token, so cancelling ends them.
[[nodiscard]] auto stoppable(ProcessExecutor inner, const std::stop_token token) -> ProcessExecutor {
    return [inner = std::move(inner), token](const ProcessRequest& request) -> ProcessResult {
        auto stoppable_request = request;
        stoppable_request.stop_token = token;
        return inner(stoppable_request);
    };
}

} // namespace

struct McpSetupController::TaskState {
    std::mutex receiver_mutex;
    McpSetupController* receiver {nullptr};
    std::stop_source stop_source;
    SetupOperation operation {SetupOperation::Refresh};
    ClientKind client {ClientKind::ClaudeCode};
    SetupAction action {SetupAction::None};
};

struct McpSetupController::Outcome {
    SetupOperationReport report;
    // A refreshed status, when the operation produced one.
    std::optional<AgentSetupStatus> status;
};

McpSetupController::McpSetupController(DiscoveryEnvironment discovery, ClientEnvironment clients, QObject* parent)
    : QObject(parent)
    , discovery_ {std::move(discovery)}
    , clients_ {std::move(clients)} {
}

McpSetupController::~McpSetupController() {
    const std::shared_ptr<TaskState> task = std::move(task_);
    if (task == nullptr) {
        return;
    }
    task->stop_source.request_stop();
    const auto lock = std::scoped_lock {task->receiver_mutex};
    task->receiver = nullptr;
}

auto McpSetupController::busy() const noexcept -> bool {
    return task_ != nullptr;
}

auto McpSetupController::running_operation() const noexcept -> SetupOperation {
    return running_;
}

auto McpSetupController::has_status() const noexcept -> bool {
    return has_status_;
}

auto McpSetupController::view() const noexcept -> const SetupView& {
    return view_;
}

auto McpSetupController::last_report() const noexcept -> const SetupOperationReport& {
    return report_;
}

auto McpSetupController::row_for(const ClientKind client) const -> const ClientView* {
    for (const ClientView& row : view_.clients) {
        if (row.kind == client) {
            return &row;
        }
    }
    return nullptr;
}

auto McpSetupController::can_apply(const ClientKind client) const noexcept -> bool {
    const ClientView* row = row_for(client);
    const auto previewed = previewed_.find(client);
    return !busy() && row != nullptr && row->action != SetupAction::None && row->action_enabled
        && previewed != previewed_.end() && previewed->second == row->action;
}

auto McpSetupController::refresh() -> bool {
    return start(SetupOperation::Refresh, ClientKind::ClaudeCode, SetupAction::None);
}

auto McpSetupController::check_server() -> bool {
    return has_status_ && start(SetupOperation::CheckServer, ClientKind::ClaudeCode, SetupAction::None);
}

auto McpSetupController::preview(const ClientKind client) -> bool {
    const ClientView* row = row_for(client);
    if (row == nullptr || row->action == SetupAction::None || !row->action_enabled) {
        return false;
    }
    return start(SetupOperation::Preview, client, row->action);
}

auto McpSetupController::apply(const ClientKind client) -> bool {
    if (!can_apply(client)) {
        return false;
    }
    return start(SetupOperation::Apply, client, row_for(client)->action);
}

auto McpSetupController::cancel() -> void {
    if (task_ != nullptr) {
        task_->stop_source.request_stop();
    }
}

auto McpSetupController::start(
    const SetupOperation operation, const ClientKind client, const SetupAction action) -> bool {
    if (busy()) {
        return false;
    }
    auto task = std::make_shared<TaskState>();
    task->receiver = this;
    task->operation = operation;
    task->client = client;
    task->action = action;
    task_ = task;
    running_ = operation;
    emit operation_started();

    auto discovery = discovery_;
    auto clients = clients_;
    const std::stop_token token = task->stop_source.get_token();
    discovery.executor = stoppable(std::move(discovery.executor), token);
    clients.executor = stoppable(std::move(clients.executor), token);
    auto known = status_;

    auto* thread = QThread::create([task, token, operation, client, action, discovery, clients, known]() mutable {
        auto outcome = Outcome {};
        outcome.report.operation = operation;
        outcome.report.client = client;
        if (operation == SetupOperation::Refresh) {
            outcome.status = inspect_agent_setup(discovery, clients, {});
        } else if (operation == SetupOperation::CheckServer) {
            outcome.report.server_check = check_installed_server(known, clients);
        } else {
            const bool dry_run = operation == SetupOperation::Preview;
            const RegistrationRequest request = make_registration_request(known, client, dry_run);
            const RegistrationResult result = action == SetupAction::Register ? register_client(clients, request)
                                                                              : unregister_client(clients, request);
            outcome.report.result = describe_registration(result, client);
            if (operation == SetupOperation::Apply) {
                outcome.status = inspect_agent_setup(discovery, clients, {});
            }
        }
        // A request to stop that arrived before the work was done leaves a failed or partial result.
        const bool incomplete = (outcome.report.result.has_value() && !outcome.report.result->ok)
            || (outcome.report.server_check.has_value() && !outcome.report.server_check->ok)
            || (operation == SetupOperation::Refresh && outcome.status.has_value());
        outcome.report.cancelled = token.stop_requested() && incomplete;

        const auto lock = std::scoped_lock {task->receiver_mutex};
        if (task->receiver == nullptr) {
            return;
        }
        auto* receiver = task->receiver;
        static_cast<void>(QMetaObject::invokeMethod(
            receiver,
            [task, outcome = std::move(outcome)]() mutable {
                auto* active_receiver = static_cast<McpSetupController*>(nullptr);
                {
                    const auto state_lock = std::scoped_lock {task->receiver_mutex};
                    active_receiver = task->receiver;
                }
                if (active_receiver != nullptr) {
                    active_receiver->complete(task, std::move(outcome));
                }
            },
            Qt::QueuedConnection));
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
    return true;
}

auto McpSetupController::complete(const std::shared_ptr<TaskState>& task, Outcome outcome) -> void {
    if (task_ != task) {
        return;
    }
    task_.reset();
    SetupOperationReport& report = outcome.report;
    if (report.cancelled) {
        // Nothing the cancelled operation produced is kept, and its status is the one the user already saw.
        report.result.reset();
        report.server_check.reset();
        outcome.status.reset();
    }
    if (outcome.status.has_value()) {
        status_ = std::move(*outcome.status);
        has_status_ = true;
        previewed_.clear();
    }
    if (report.server_check.has_value()) {
        notes_.server_check = report.server_check;
    }
    if (report.result.has_value() && report.result->server_check_failed) {
        // A change that stopped at the server check is also a failed server check: the server section says why.
        notes_.server_check = HandshakeResult {.ok = false, .error = report.result->server_error};
    }
    if (report.result.has_value() && report.operation == SetupOperation::Preview && report.result->ok
        && !report.result->changed) {
        previewed_[report.client] = task->action;
    }
    if (report.result.has_value() && report.operation == SetupOperation::Apply) {
        ClientNote& note = notes_.clients[report.client];
        if (report.result->changed) {
            note = ClientNote {.restart_needed = true};
        } else if (report.result->server_check_failed) {
            note.server_check_failed = true;
            note.failure_message = report.result->headline;
        }
    }
    view_ = describe_setup(status_, notes_);
    report_ = std::move(report);
    emit operation_finished();
}

} // namespace vidchopper
