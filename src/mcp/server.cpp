#include "mcp/server.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <format>
#include <memory>
#include <optional>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vidchopper::mcp {

namespace {

constexpr auto cancellation_grace = std::chrono::seconds {10};

struct InFlightCall {
    std::stop_source stop;
};

struct QueuedCall {
    PendingToolCall call;
    std::shared_ptr<InFlightCall> state;
    std::string key;
};

enum class SubmitResult : u8 {
    Accepted = 0,
    QueueFull = 1,
    DuplicateId = 2,
};

[[nodiscard]] auto is_blank(const std::string_view line) -> bool {
    return std::ranges::all_of(line, [](const char character) -> bool {
        return character == ' ' || character == '\t' || character == '\r' || character == '\n';
    });
}

// Runs tools/call requests on worker threads so the read loop stays free to read cancellations and answer
// other requests. A request the client cancelled gets no response, as the cancellation rules ask.
class CallScheduler final {
public:
    CallScheduler(
        const ToolRegistry& registry, const ProtocolHandler& handler, LineWriter& writer, const ServerLimits& limits)
        : registry_ {&registry}
        , handler_ {&handler}
        , writer_ {&writer}
        , limits_ {limits} {
        const size_t count = limits.worker_count == 0 ? size_t {1} : limits.worker_count;
        workers_.reserve(count);
        for (auto index = size_t {0}; index < count; ++index) {
            workers_.emplace_back([this]() -> void { worker_loop(); });
        }
    }

    CallScheduler(const CallScheduler&) = delete;
    auto operator=(const CallScheduler&) -> CallScheduler& = delete;

    ~CallScheduler() {
        {
            const std::lock_guard<std::mutex> lock {mutex_};
            closing_ = true;
            for (auto& entry : in_flight_) {
                entry.second->stop.request_stop();
            }
        }
        work_ready_.notify_all();
    }

    [[nodiscard]] auto submit(PendingToolCall call) -> SubmitResult {
        std::string key = request_id_key(call.id);
        {
            const std::lock_guard<std::mutex> lock {mutex_};
            if (in_flight_.contains(key)) {
                return SubmitResult::DuplicateId;
            }
            if (queue_.size() + running_ >= limits_.maximum_pending_calls) {
                return SubmitResult::QueueFull;
            }
            auto state = std::make_shared<InFlightCall>();
            in_flight_.emplace(key, state);
            queue_.push_back(QueuedCall {.call = std::move(call), .state = std::move(state), .key = std::move(key)});
        }
        work_ready_.notify_one();
        return SubmitResult::Accepted;
    }

    auto cancel(const std::string& key) -> void {
        const std::lock_guard<std::mutex> lock {mutex_};
        const auto entry = in_flight_.find(key);
        if (entry != in_flight_.end()) {
            entry->second->stop.request_stop();
        }
    }

    // Waits for accepted calls to finish. Calls still running at the timeout are cancelled.
    auto drain(const std::chrono::milliseconds timeout) -> void {
        std::unique_lock<std::mutex> lock {mutex_};
        if (idle_.wait_for(lock, timeout, [this]() -> bool { return in_flight_.empty(); })) {
            return;
        }
        for (auto& entry : in_flight_) {
            entry.second->stop.request_stop();
        }
        idle_.wait_for(lock, cancellation_grace, [this]() -> bool { return in_flight_.empty(); });
    }

    auto cancel_all() -> void {
        const std::lock_guard<std::mutex> lock {mutex_};
        for (auto& entry : in_flight_) {
            entry.second->stop.request_stop();
        }
    }

private:
    auto worker_loop() -> void {
        for (;;) {
            auto task = std::optional<QueuedCall> {};
            {
                std::unique_lock<std::mutex> lock {mutex_};
                work_ready_.wait(lock, [this]() -> bool { return closing_ || !queue_.empty(); });
                if (queue_.empty()) {
                    return;
                }
                task = std::move(queue_.front());
                queue_.pop_front();
                ++running_;
            }

            if (!task->state->stop.stop_requested()) {
                Json result = registry_->call(*task->call.tool, task->call.arguments, task->state->stop.get_token());
                if (!task->state->stop.stop_requested()) {
                    // A write failure surfaces through the writer; the read loop notices it.
                    static_cast<void>(
                        writer_->write_line(to_wire(handler_->tool_response(task->call, std::move(result)))));
                }
            }

            {
                const std::lock_guard<std::mutex> lock {mutex_};
                --running_;
                in_flight_.erase(task->key);
            }
            idle_.notify_all();
        }
    }

    const ToolRegistry* registry_ {nullptr};
    const ProtocolHandler* handler_ {nullptr};
    LineWriter* writer_ {nullptr};
    ServerLimits limits_;
    std::mutex mutex_;
    std::condition_variable work_ready_;
    std::condition_variable idle_;
    std::deque<QueuedCall> queue_;
    std::unordered_map<std::string, std::shared_ptr<InFlightCall>> in_flight_;
    size_t running_ {0};
    bool closing_ {false};
    // Declared last so the threads start after every member above exists and join first on destruction.
    std::vector<std::jthread> workers_;
};

} // namespace

Server::Server(const ToolRegistry& registry, ServerIdentity identity, ServerLimits limits, Logger& logger)
    : registry_ {&registry}
    , identity_ {std::move(identity)}
    , limits_ {limits}
    , logger_ {&logger} {
}

auto Server::serve(LineReader& reader, LineWriter& writer) -> int {
    auto handler = ProtocolHandler {*registry_, identity_};
    handler.on_client(client_);
    auto exit_code = 0;
    {
        auto scheduler = CallScheduler {*registry_, handler, writer, limits_};
        auto line = std::string {};
        auto announced = false;

        const auto send = [&](const Json& message) -> bool {
            if (writer.write_line(to_wire(message))) {
                return true;
            }
            exit_code = 1;
            logger_->log(LogLevel::Error, "vidchopper-mcp: could not write to the client; stopping.");
            return false;
        };

        for (;;) {
            const ReadStatus status = reader.read_line(line);
            if (status == ReadStatus::EndOfInput) {
                break;
            }
            if (status == ReadStatus::TooLong) {
                const Json error = make_error(Json {},
                    JsonRpcCode::InvalidRequest,
                    std::format("Invalid Request: the message is longer than {} bytes.", limits_.maximum_line_bytes));
                if (!send(error)) {
                    break;
                }
                continue;
            }
            if (is_blank(line)) {
                continue;
            }

            ProtocolStep step = handler.handle(line);
            if (!announced && handler.handshake_complete()) {
                announced = true;
                logger_->log(LogLevel::Info,
                    std::format("vidchopper-mcp: client {} negotiated protocol {}.",
                        handler.client_description().empty() ? std::string {"(unnamed)"} : handler.client_description(),
                        handler.negotiated_version()));
            }
            if (step.cancel_key.has_value()) {
                scheduler.cancel(*step.cancel_key);
            }
            if (step.response.has_value() && !send(*step.response)) {
                break;
            }
            if (!step.call.has_value()) {
                continue;
            }

            PendingToolCall call = std::move(*step.call);
            logger_->log(LogLevel::Debug, std::format("vidchopper-mcp: tools/call {}", call.tool->name));
            const Json id = call.id;
            const auto rejected_call = PendingToolCall {.id = call.id, .tool = call.tool, .era = call.era};
            switch (scheduler.submit(std::move(call))) {
            case SubmitResult::Accepted:
                break;
            case SubmitResult::QueueFull: {
                const Json result = call_result_for(tool_failure(error_code::queue_full,
                    "The server is already running or holding the maximum number of tool calls.",
                    true,
                    "Wait for running calls to finish, then call again."));
                if (!send(handler.tool_response(rejected_call, result))) {
                    exit_code = 1;
                }
                break;
            }
            case SubmitResult::DuplicateId:
                static_cast<void>(send(make_error(
                    id, JsonRpcCode::InvalidRequest, "Invalid Request: a request with this id is still running.")));
                break;
            }
            if (exit_code != 0) {
                break;
            }
        }

        if (input_closed_) {
            input_closed_();
        }
        if (exit_code != 0) {
            scheduler.cancel_all();
        }
        scheduler.drain(limits_.drain_timeout);
    }
    logger_->log(LogLevel::Info, "vidchopper-mcp: input closed; stopped.");
    return exit_code;
}

} // namespace vidchopper::mcp
