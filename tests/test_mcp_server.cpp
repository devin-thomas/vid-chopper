#include "mcp/log.hpp"
#include "mcp/server.hpp"
#include "mcp_test_support.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

using namespace vidchopper;
using namespace vidchopper::mcp;
using mcp_test::Capture;
using mcp_test::Feed;
using mcp_test::initialize_params;
using mcp_test::modern_meta;
using mcp_test::notification;
using mcp_test::request;

namespace {

struct TestTools {
    std::atomic<bool> release {false};
    std::atomic<int> started {0};
    std::atomic<int> finished {0};
};

[[nodiscard]] auto make_registry(TestTools& tools) -> ToolRegistry {
    auto registry = ToolRegistry {};
    const auto no_arguments = schema::object_type({});
    const auto text_data = schema::object_type({{"text", schema::string_type("Text.", 0, 100), true}});
    registry.add(ToolDefinition {
        .name = "echo",
        .description = "Echo.",
        .input_schema = schema::object_type({{"text", schema::string_type("Text.", 1, 100), true}}),
        .data_schema = text_data,
        .annotations = ToolAnnotations {.title = "Echo"},
        .handler = [](const Json& arguments, const std::stop_token) -> ToolOutcome {
            auto data = Json::object();
            data["text"] = arguments["text"];
            return tool_success(std::move(data));
        },
    });
    // Waits until the test releases it or the call is cancelled.
    registry.add(ToolDefinition {
        .name = "hold",
        .description = "Hold until released or cancelled.",
        .input_schema = no_arguments,
        .data_schema = text_data,
        .annotations = ToolAnnotations {.title = "Hold"},
        .handler = [&tools](const Json&, const std::stop_token stop_token) -> ToolOutcome {
            ++tools.started;
            while (!tools.release.load() && !stop_token.stop_requested()) {
                std::this_thread::sleep_for(std::chrono::milliseconds {2});
            }
            ++tools.finished;
            auto data = Json::object();
            data["text"] = stop_token.stop_requested() ? "cancelled" : "released";
            return tool_success(std::move(data));
        },
    });
    registry.add(ToolDefinition {
        .name = "slow",
        .description = "Take a moment.",
        .input_schema = no_arguments,
        .data_schema = text_data,
        .annotations = ToolAnnotations {.title = "Slow"},
        .handler = [](const Json&, const std::stop_token) -> ToolOutcome {
            std::this_thread::sleep_for(std::chrono::milliseconds {150});
            auto data = Json::object();
            data["text"] = "done";
            return tool_success(std::move(data));
        },
    });
    return registry;
}

// Runs a server on its own thread against a feed and a capture.
class RunningServer final {
public:
    RunningServer(const ToolRegistry& registry, const ServerLimits limits)
        : logger_ {LogLevel::Quiet, stderr_sink()}
        , server_ {registry, ServerIdentity {.version = "1.0.0"}, limits, logger_}
        , reader_ {[this](char* const buffer, const size_t capacity) -> std::ptrdiff_t {
                       return feed.read(buffer, capacity);
                   },
              limits.maximum_line_bytes}
        , writer_ {[this](const std::string_view bytes) -> bool {
            if (fail_writes.load()) {
                return false;
            }
            auto text = std::string {bytes};
            test_support::expect_true(!text.empty() && text.back() == '\n', "every write ends with a newline");
            text.pop_back();
            test_support::expect_true(text.find('\n') == std::string::npos, "every write is exactly one line");
            capture.add(text);
            return true;
        }}
        , thread_ {[this]() -> void { exit_code = server_.serve(reader_, writer_); }} {
    }
    RunningServer(const RunningServer&) = delete;
    auto operator=(const RunningServer&) -> RunningServer& = delete;
    ~RunningServer() {
        feed.close();
    }

    auto finish() -> int {
        feed.close();
        thread_.join();
        return exit_code;
    }

    Feed feed;
    Capture capture;
    std::atomic<bool> fail_writes {false};
    int exit_code {-1};

private:
    Logger logger_;
    Server server_;
    LineReader reader_;
    LineWriter writer_;
    std::thread thread_;
};

auto handshake(RunningServer& server) -> void {
    server.feed.push(request(Json(1), "initialize", initialize_params()));
    server.feed.push(notification("notifications/initialized"));
    test_support::expect_true(!server.capture.wait_for_response(Json(1)).is_null(), "initialize should be answered");
}

auto test_basic_session() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto server = RunningServer {registry, ServerLimits {}};
    handshake(server);
    server.feed.push(request(Json(2), "tools/list"));
    server.feed.push(request(Json(3), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "hello"}}}}));
    const Json listed = server.capture.wait_for_response(Json(2));
    const Json called = server.capture.wait_for_response(Json(3));
    test_support::expect_eq(listed["result"]["tools"].size(), size_t {3}, "tools are listed");
    test_support::expect_eq(called["result"]["structuredContent"]["data"]["text"].get<std::string>(),
        std::string {"hello"},
        "the call ran");
    test_support::expect_eq(server.finish(), 0, "an orderly end returns zero");
    for (const std::string& line : server.capture.lines()) {
        const Json message = Json::parse(line);
        test_support::expect_eq(
            message["jsonrpc"].get<std::string>(), std::string {"2.0"}, "every output line is a JSON-RPC message");
    }
}

auto test_bad_input_does_not_stop_the_server() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto limits = ServerLimits {};
    limits.maximum_line_bytes = 300;
    auto server = RunningServer {registry, limits};
    handshake(server);
    server.feed.push("{not json");
    server.feed.push("");
    server.feed.push("   ");
    server.feed.push(std::string(1000, 'x'));
    server.feed.push(request(Json(5), "no/such/method"));
    server.feed.push(
        request(Json(6), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "still here"}}}}));
    const Json called = server.capture.wait_for_response(Json(6));
    test_support::expect_true(!called.is_null(), "the server answers after bad input");
    test_support::expect_eq(server.finish(), 0, "bad input is not a server failure");

    auto parse_errors = 0;
    auto too_long = 0;
    for (const std::string& line : server.capture.lines()) {
        const Json message = Json::parse(line);
        if (message.contains("error") && message["error"]["code"] == -32700) {
            ++parse_errors;
        }
        if (message.contains("error") && message["error"]["code"] == -32600) {
            ++too_long;
        }
    }
    test_support::expect_eq(parse_errors, 1, "malformed JSON gets one parse error and blank lines get none");
    test_support::expect_eq(too_long, 1, "an overlong line gets one Invalid Request error");
    test_support::expect_eq(
        server.capture.wait_for_response(Json(5))["error"]["code"].get<int>(), -32601, "an unknown method is answered");
}

auto test_end_of_input_drains_running_calls() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto server = RunningServer {registry, ServerLimits {}};
    handshake(server);
    server.feed.push(request(Json(2), "tools/call", Json {{"name", "slow"}}));
    server.feed.push(request(Json(3), "tools/call", Json {{"name", "slow"}}));
    test_support::expect_eq(server.finish(), 0, "end of input returns zero");
    test_support::expect_true(
        !server.capture.find_response(Json(2)).is_null(), "a call running at end of input is still answered");
    test_support::expect_true(!server.capture.find_response(Json(3)).is_null(), "and so is the second");
}

auto test_cancellation() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto server = RunningServer {registry, ServerLimits {}};
    handshake(server);
    server.feed.push(request(Json(7), "tools/call", Json {{"name", "hold"}}));
    while (tools.started.load() == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }
    server.feed.push(notification("notifications/cancelled", Json {{"requestId", 7}, {"reason", "test"}}));
    while (tools.finished.load() == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }
    // The server stays usable and answers a later request.
    server.feed.push(request(Json(8), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "after"}}}}));
    test_support::expect_true(
        !server.capture.wait_for_response(Json(8)).is_null(), "a request after a cancellation is answered");
    test_support::expect_eq(server.finish(), 0, "orderly end");
    test_support::expect_true(server.capture.find_response(Json(7)).is_null(), "a cancelled request gets no response");

    // A cancellation for an unknown or finished request is harmless.
    TestTools other;
    const ToolRegistry other_registry = make_registry(other);
    auto second = RunningServer {other_registry, ServerLimits {}};
    handshake(second);
    second.feed.push(notification("notifications/cancelled", Json {{"requestId", 999}}));
    second.feed.push(request(Json(2), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "ok"}}}}));
    test_support::expect_true(
        !second.capture.wait_for_response(Json(2)).is_null(), "an unknown cancellation is ignored");
    static_cast<void>(second.finish());
}

auto test_cancellation_before_a_worker_starts() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto limits = ServerLimits {};
    limits.worker_count = 1;
    auto server = RunningServer {registry, limits};
    handshake(server);
    server.feed.push(request(Json(10), "tools/call", Json {{"name", "hold"}}));
    while (tools.started.load() == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }
    // Call 11 waits behind call 10 and is cancelled before any worker is free to run it.
    server.feed.push(request(Json(11), "tools/call", Json {{"name", "hold"}}));
    server.feed.push(notification("notifications/cancelled", Json {{"requestId", 11}}));
    // Messages are read in order, so an answered ping means the cancellation has been read.
    server.feed.push(request(Json(13), "ping", Json::object()));
    test_support::expect_true(!server.capture.wait_for_response(Json(13)).is_null(), "a ping is answered meanwhile");
    tools.release = true;
    test_support::expect_true(!server.capture.wait_for_response(Json(10)).is_null(), "the running call is answered");
    server.feed.push(request(Json(12), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "x"}}}}));
    test_support::expect_true(!server.capture.wait_for_response(Json(12)).is_null(), "the queue moves on");
    static_cast<void>(server.finish());
    test_support::expect_true(
        server.capture.find_response(Json(11)).is_null(), "a call cancelled while queued is never answered");
    test_support::expect_eq(tools.started.load(), 1, "and its handler never ran");
}

auto test_queue_limit() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto limits = ServerLimits {};
    limits.worker_count = 1;
    limits.maximum_pending_calls = 2;
    auto server = RunningServer {registry, limits};
    handshake(server);
    server.feed.push(request(Json(2), "tools/call", Json {{"name", "hold"}}));
    server.feed.push(request(Json(3), "tools/call", Json {{"name", "hold"}}));
    server.feed.push(request(Json(4), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "x"}}}}));
    const Json refused = server.capture.wait_for_response(Json(4));
    test_support::expect_true(!refused.is_null(), "the call over the limit is answered at once");
    test_support::expect_true(refused["result"]["isError"].get<bool>(), "as a tool error");
    test_support::expect_eq(refused["result"]["structuredContent"]["error"]["code"].get<std::string>(),
        std::string {"QUEUE_FULL"},
        "with QUEUE_FULL");
    test_support::expect_true(
        refused["result"]["structuredContent"]["error"]["retryable"].get<bool>(), "which is retryable");
    tools.release = true;
    test_support::expect_true(!server.capture.wait_for_response(Json(2)).is_null(), "the first held call finishes");
    test_support::expect_true(!server.capture.wait_for_response(Json(3)).is_null(), "the second held call finishes");
    server.feed.push(request(Json(5), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "x"}}}}));
    test_support::expect_true(!server.capture.wait_for_response(Json(5)).is_null(), "and capacity returns");
    static_cast<void>(server.finish());
}

auto test_concurrent_calls_do_not_block_the_reader() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto server = RunningServer {registry, ServerLimits {}};
    handshake(server);
    server.feed.push(request(Json(2), "tools/call", Json {{"name", "hold"}}));
    server.feed.push(request(Json(3), "tools/call", Json {{"name", "hold"}}));
    // While two calls hold workers, the server still answers listing and echo requests.
    server.feed.push(request(Json(4), "tools/list"));
    server.feed.push(request(Json(5), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "quick"}}}}));
    test_support::expect_true(
        !server.capture.wait_for_response(Json(4)).is_null(), "tools/list is answered while calls run");
    test_support::expect_true(
        !server.capture.wait_for_response(Json(5)).is_null(), "a quick call is answered while others hold workers");
    server.feed.push(request(Json(6), "ping"));
    test_support::expect_true(!server.capture.wait_for_response(Json(6)).is_null(), "ping is answered while calls run");
    tools.release = true;
    static_cast<void>(server.finish());
    test_support::expect_true(
        !server.capture.find_response(Json(2)).is_null(), "held calls are answered after release");
}

auto test_duplicate_request_id() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto server = RunningServer {registry, ServerLimits {}};
    handshake(server);
    server.feed.push(request(Json(2), "tools/call", Json {{"name", "hold"}}));
    while (tools.started.load() == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }
    server.feed.push(request(Json(2), "tools/call", Json {{"name", "hold"}}));
    bool saw_error = false;
    for (auto attempt = 0; attempt < 500 && !saw_error; ++attempt) {
        for (const std::string& line : server.capture.lines()) {
            const Json message = Json::parse(line);
            saw_error = saw_error || (message.contains("error") && message["error"]["code"] == -32600);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds {5});
    }
    test_support::expect_true(saw_error, "reusing an id that is still running is an Invalid Request");
    tools.release = true;
    static_cast<void>(server.finish());
}

auto test_modern_session_without_handshake() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto server = RunningServer {registry, ServerLimits {}};
    server.feed.push(request(Json(1), "server/discover", Json {{"_meta", modern_meta()}}));
    server.feed.push(request(Json(2),
        "tools/call",
        Json {{"name", "echo"}, {"arguments", Json {{"text", "stateless"}}}, {"_meta", modern_meta()}}));
    const Json called = server.capture.wait_for_response(Json(2));
    test_support::expect_eq(called["result"]["resultType"].get<std::string>(),
        std::string {"complete"},
        "a modern call needs no handshake");
    test_support::expect_true(!server.capture.wait_for_response(Json(1)).is_null(), "discover is answered");
    static_cast<void>(server.finish());
}

auto test_write_failure_stops_the_server() -> void {
    TestTools tools;
    const ToolRegistry registry = make_registry(tools);
    auto server = RunningServer {registry, ServerLimits {}};
    server.fail_writes = true;
    server.feed.push(request(Json(1), "initialize", initialize_params()));
    test_support::expect_eq(server.finish(), 1, "a closed output makes the server stop with a failure code");
}

} // namespace

auto main() -> int {
    test_basic_session();
    test_bad_input_does_not_stop_the_server();
    test_end_of_input_drains_running_calls();
    test_cancellation();
    test_cancellation_before_a_worker_starts();
    test_queue_limit();
    test_concurrent_calls_do_not_block_the_reader();
    test_duplicate_request_id();
    test_modern_session_without_handshake();
    test_write_failure_stops_the_server();
    return 0;
}
