#include "mcp/protocol.hpp"
#include "mcp/tool_registry.hpp"
#include "mcp_test_support.hpp"

#include <string>
#include <string_view>

using namespace vidchopper;
using namespace vidchopper::mcp;
using mcp_test::initialize_params;
using mcp_test::modern_meta;
using mcp_test::notification;
using mcp_test::request;

namespace {

[[nodiscard]] auto make_registry() -> ToolRegistry {
    auto registry = ToolRegistry {};
    registry.add(ToolDefinition {
        .name = "echo",
        .description = "Echo text.",
        .input_schema = schema::object_type({{"text", schema::string_type("Text to echo.", 1, 20), true}}),
        .data_schema = schema::object_type({{"text", schema::string_type("The text.", 0, 20), true}}),
        .annotations = ToolAnnotations {.title = "Echo"},
        .handler = [](const Json& arguments, const std::stop_token) -> ToolOutcome {
            auto data = Json::object();
            data["text"] = arguments["text"];
            return tool_success(std::move(data));
        },
    });
    return registry;
}

[[nodiscard]] auto make_handler(const ToolRegistry& registry) -> ProtocolHandler {
    return ProtocolHandler {registry, ServerIdentity {.version = "9.9.9", .instructions = "Use the echo tool."}};
}

[[nodiscard]] auto response_of(ProtocolHandler& handler, const std::string& line) -> Json {
    const ProtocolStep step = handler.handle(line);
    test_support::expect_true(step.response.has_value(), "the message should be answered at once: " + line);
    return *step.response;
}

auto expect_error(const Json& response, const i32 code, const std::string_view message) -> void {
    test_support::expect_true(response.contains("error"), std::string {message} + ": should be an error");
    test_support::expect_eq(response["error"]["code"].get<i32>(), code, std::string {message} + ": error code");
}

auto test_handshake_negotiation() -> void {
    const ToolRegistry registry = make_registry();
    for (const std::string_view version : {"2025-11-25", "2025-06-18"}) {
        auto handler = make_handler(registry);
        const Json response = response_of(handler, request(Json(1), "initialize", initialize_params(version)));
        test_support::expect_eq(response["result"]["protocolVersion"].get<std::string>(),
            std::string {version},
            "a known revision is echoed");
        test_support::expect_true(
            response["result"]["capabilities"].contains("tools"), "tools capability is advertised");
        test_support::expect_true(
            !response["result"]["capabilities"].contains("resources"), "resources are not advertised");
        test_support::expect_true(
            !response["result"]["capabilities"].contains("prompts"), "prompts are not advertised");
        test_support::expect_true(!response["result"]["capabilities"].contains("logging"), "logging is not advertised");
        test_support::expect_eq(response["result"]["serverInfo"]["version"].get<std::string>(),
            std::string {"9.9.9"},
            "serverInfo carries the version");
        test_support::expect_eq(response["result"]["instructions"].get<std::string>(),
            std::string {"Use the echo tool."},
            "instructions are sent");
        test_support::expect_true(handler.handshake_complete(), "the handshake is complete after initialize");
        test_support::expect_true(!response["result"].contains("resultType"), "handshake results carry no resultType");
    }

    for (const std::string_view version : {"2024-11-05", "2025-03-26", "1.0.0", "2026-07-28"}) {
        auto handler = make_handler(registry);
        const Json response = response_of(handler, request(Json(1), "initialize", initialize_params(version)));
        test_support::expect_eq(response["result"]["protocolVersion"].get<std::string>(),
            std::string {"2025-11-25"},
            "an unknown or older revision is answered with the newest handshake revision");
    }

    auto handler = make_handler(registry);
    expect_error(
        response_of(handler, request(Json(1), "initialize", Json::object())), -32602, "initialize without params");
    expect_error(response_of(handler, request(Json(2), "initialize", Json {{"protocolVersion", "2025-11-25"}})),
        -32602,
        "initialize without capabilities");
    test_support::expect_true(!handler.handshake_complete(), "a rejected initialize does not complete the handshake");

    const ProtocolStep initialized = handler.handle(notification("notifications/initialized"));
    test_support::expect_true(!initialized.response.has_value() && !initialized.call.has_value(),
        "notifications/initialized is not answered");
}

auto test_handshake_requires_initialize() -> void {
    const ToolRegistry registry = make_registry();
    auto handler = make_handler(registry);
    expect_error(response_of(handler, request(Json(1), "tools/list")), -32602, "tools/list before initialize");
    expect_error(response_of(handler,
                     request(Json(2), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "x"}}}})),
        -32602,
        "tools/call before initialize");
    const Json ping = response_of(handler, request(Json(3), "ping"));
    test_support::expect_true(
        ping["result"].is_object() && ping["result"].empty(), "ping is answered before initialize");

    static_cast<void>(response_of(handler, request(Json(4), "initialize", initialize_params())));
    const Json listed = response_of(handler, request(Json(5), "tools/list"));
    test_support::expect_eq(listed["result"]["tools"].size(), size_t {1}, "tools/list works after initialize");
    test_support::expect_true(!listed["result"].contains("resultType"), "handshake tools/list has no resultType");
    test_support::expect_eq(
        listed["result"]["tools"][0]["name"].get<std::string>(), std::string {"echo"}, "the registered tool is listed");
    test_support::expect_true(listed["result"]["tools"][0].contains("outputSchema"), "outputSchema is listed");
}

auto test_tools_call_dispatch() -> void {
    const ToolRegistry registry = make_registry();
    auto handler = make_handler(registry);
    static_cast<void>(response_of(handler, request(Json(1), "initialize", initialize_params())));

    const ProtocolStep step = handler.handle(
        request(Json("call-1"), "tools/call", Json {{"name", "echo"}, {"arguments", Json {{"text", "hi"}}}}));
    test_support::expect_true(step.call.has_value() && !step.response.has_value(), "tools/call is handed to a worker");
    test_support::expect_eq(step.call->tool->name, std::string {"echo"}, "the tool is resolved");
    test_support::expect_eq(step.call->id, Json("call-1"), "the id is carried");

    const Json call_result = registry.call(*step.call->tool, step.call->arguments, std::stop_token {});
    const Json response = handler.tool_response(*step.call, call_result);
    test_support::expect_eq(response["id"], Json("call-1"), "the response carries the request id");
    test_support::expect_eq(
        response["result"]["structuredContent"]["data"]["text"].get<std::string>(), std::string {"hi"}, "the tool ran");
    test_support::expect_true(!response["result"].contains("resultType"), "handshake tool results carry no resultType");

    expect_error(
        response_of(handler, request(Json(2), "tools/call", Json {{"name", "missing"}})), -32602, "unknown tool");
    expect_error(
        response_of(handler, request(Json(3), "tools/call", Json::object())), -32602, "tools/call without a name");
    expect_error(response_of(handler, request(Json(4), "tools/call", Json {{"name", "echo"}, {"arguments", "text"}})),
        -32602,
        "arguments that are not an object");
    expect_error(response_of(handler, request(Json(5), "resources/list")), -32601, "an unsupported method");
    expect_error(response_of(handler, request(Json(6), "tools/list", Json {{"cursor", "page-2"}})),
        -32602,
        "a cursor that does not exist");

    const ProtocolStep missing_args = handler.handle(request(Json(7), "tools/call", Json {{"name", "echo"}}));
    test_support::expect_true(missing_args.call.has_value(), "missing arguments default to an empty object");
    const Json bad = registry.call(*missing_args.call->tool, missing_args.call->arguments, std::stop_token {});
    test_support::expect_true(bad["isError"].get<bool>(), "a schema violation is a tool error, not a protocol error");
    test_support::expect_eq(bad["structuredContent"]["error"]["code"].get<std::string>(),
        std::string {"INVALID_ARGUMENT"},
        "the code is INVALID_ARGUMENT");
}

auto test_malformed_input() -> void {
    const ToolRegistry registry = make_registry();
    auto handler = make_handler(registry);
    const Json parse_error = response_of(handler, "{oops");
    expect_error(parse_error, -32700, "malformed JSON");
    test_support::expect_true(parse_error["id"].is_null(), "the id of a parse error is null");
    expect_error(response_of(handler, "[]"), -32600, "a batch");
    expect_error(response_of(handler, R"({"jsonrpc":"2.0","id":1})"), -32600, "no method");
    test_support::expect_true(
        !handler.handle(R"({"jsonrpc":"2.0","method":"notifications/unknown"})").response.has_value(),
        "unknown notifications are ignored");
    test_support::expect_true(!handler.handle(R"({"jsonrpc":"2.0","id":9,"result":{}})").response.has_value(),
        "client responses are ignored");
}

auto test_cancellation_notification() -> void {
    const ToolRegistry registry = make_registry();
    auto handler = make_handler(registry);
    const ProtocolStep numeric =
        handler.handle(notification("notifications/cancelled", Json {{"requestId", 12}, {"reason", "user"}}));
    test_support::expect_eq(
        numeric.cancel_key.value_or(""), request_id_key(Json(12)), "a numeric request id is cancelled by key");
    const ProtocolStep text = handler.handle(notification("notifications/cancelled", Json {{"requestId", "abc"}}));
    test_support::expect_eq(
        text.cancel_key.value_or(""), request_id_key(Json("abc")), "a string request id is cancelled by key");
    test_support::expect_true(
        !handler.handle(notification("notifications/cancelled", Json {{"requestId", 1.5}})).cancel_key.has_value(),
        "a malformed cancellation is ignored");
    test_support::expect_true(!handler.handle(notification("notifications/cancelled")).cancel_key.has_value(),
        "a cancellation without an id is ignored");
}

auto test_modern_revision() -> void {
    const ToolRegistry registry = make_registry();
    auto handler = make_handler(registry);

    const Json discover = response_of(handler, request(Json(1), "server/discover", Json {{"_meta", modern_meta()}}));
    test_support::expect_eq(
        discover["result"]["resultType"].get<std::string>(), std::string {"complete"}, "discover is a complete result");
    test_support::expect_eq(discover["result"]["supportedVersions"][0].get<std::string>(),
        std::string {"2026-07-28"},
        "discover lists the revision");
    test_support::expect_true(discover["result"]["capabilities"].contains("tools"), "discover lists capabilities");
    test_support::expect_true(
        discover["result"]["_meta"].contains("io.modelcontextprotocol/serverInfo"), "discover carries serverInfo");
    test_support::expect_true(
        discover["result"].contains("ttlMs") && discover["result"].contains("cacheScope"), "discover is cacheable");
    test_support::expect_true(!handler.handshake_complete(), "modern requests do not need or create a handshake");

    const Json listed = response_of(handler, request(Json(2), "tools/list", Json {{"_meta", modern_meta()}}));
    test_support::expect_eq(
        listed["result"]["resultType"].get<std::string>(), std::string {"complete"}, "tools/list carries resultType");
    test_support::expect_eq(listed["result"]["tools"].size(), size_t {1}, "the tool is listed without a handshake");
    test_support::expect_true(
        listed["result"].contains("ttlMs") && listed["result"]["cacheScope"] == "public", "tools/list is cacheable");

    const ProtocolStep call = handler.handle(request(Json(3),
        "tools/call",
        Json {{"name", "echo"}, {"arguments", Json {{"text", "hey"}}}, {"_meta", modern_meta()}}));
    test_support::expect_true(call.call.has_value(), "a modern tools/call is dispatched");
    test_support::expect_true(call.call->era == ProtocolEra::Modern, "and remembered as modern");
    const Json result =
        handler.tool_response(*call.call, registry.call(*call.call->tool, call.call->arguments, std::stop_token {}));
    test_support::expect_eq(result["result"]["resultType"].get<std::string>(),
        std::string {"complete"},
        "a modern tool result carries resultType");
    test_support::expect_true(
        result["result"]["_meta"].contains("io.modelcontextprotocol/serverInfo"), "and serverInfo");

    expect_error(response_of(handler, request(Json(4), "ping", Json {{"_meta", modern_meta()}})),
        -32601,
        "ping was removed in the modern revision");
    expect_error(response_of(handler, request(Json(5), "server/discover")), -32602, "discover without _meta");

    auto meta = modern_meta();
    meta.erase("io.modelcontextprotocol/clientCapabilities");
    expect_error(response_of(handler, request(Json(6), "tools/list", Json {{"_meta", meta}})),
        -32602,
        "missing clientCapabilities");
    auto not_object = modern_meta();
    not_object["io.modelcontextprotocol/clientCapabilities"] = "none";
    expect_error(response_of(handler, request(Json(7), "tools/list", Json {{"_meta", not_object}})),
        -32602,
        "clientCapabilities that is not an object");
    expect_error(response_of(handler, request(Json(8), "tools/list", Json {{"_meta", "x"}})),
        -32602,
        "_meta that is not an object");

    auto future = modern_meta();
    future["io.modelcontextprotocol/protocolVersion"] = "2099-01-01";
    const Json unsupported = response_of(handler, request(Json(9), "tools/list", Json {{"_meta", future}}));
    expect_error(unsupported, -32022, "an unsupported protocol version");
    test_support::expect_eq(unsupported["error"]["data"]["supported"][0].get<std::string>(),
        std::string {"2026-07-28"},
        "the error lists supported versions");
    test_support::expect_eq(unsupported["error"]["data"]["requested"].get<std::string>(),
        std::string {"2099-01-01"},
        "and the requested one");

    auto old = modern_meta();
    old["io.modelcontextprotocol/protocolVersion"] = "2025-11-25";
    expect_error(response_of(handler, request(Json(10), "server/discover", Json {{"_meta", old}})),
        -32022,
        "a handshake revision on a stateless request");

    auto numeric = modern_meta();
    numeric["io.modelcontextprotocol/protocolVersion"] = 20260728;
    expect_error(response_of(handler, request(Json(11), "tools/list", Json {{"_meta", numeric}})),
        -32602,
        "a protocol version that is not a string");
}

auto test_both_eras_on_one_process() -> void {
    const ToolRegistry registry = make_registry();
    auto handler = make_handler(registry);
    static_cast<void>(response_of(handler, request(Json(1), "initialize", initialize_params())));
    const Json handshake_list = response_of(handler, request(Json(2), "tools/list"));
    test_support::expect_true(
        !handshake_list["result"].contains("resultType"), "a plain request after initialize uses handshake semantics");
    const Json modern_list = response_of(handler, request(Json(3), "tools/list", Json {{"_meta", modern_meta()}}));
    test_support::expect_true(
        modern_list["result"].contains("resultType"), "a request with modern _meta is served statelessly");
}

} // namespace

auto main() -> int {
    test_handshake_negotiation();
    test_handshake_requires_initialize();
    test_tools_call_dispatch();
    test_malformed_input();
    test_cancellation_notification();
    test_modern_revision();
    test_both_eras_on_one_process();
    return 0;
}
