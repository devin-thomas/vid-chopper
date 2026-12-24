#include "mcp/protocol.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace vidchopper::mcp {

namespace {

[[nodiscard]] auto step_with(Json response) -> ProtocolStep {
    return ProtocolStep {.response = std::move(response)};
}

[[nodiscard]] auto invalid_params(const Json& id, const std::string_view message) -> ProtocolStep {
    return step_with(make_error(id, JsonRpcCode::InvalidParams, message));
}

[[nodiscard]] auto is_handshake_version(const std::string_view version) -> bool {
    return std::ranges::find(handshake_protocol_versions, version) != handshake_protocol_versions.end();
}

[[nodiscard]] auto describe_client(const Json& client_info) -> std::string {
    if (!client_info.is_object() || !client_info.contains("name") || !client_info["name"].is_string()) {
        return {};
    }
    auto text = client_info["name"].get<std::string>();
    if (client_info.contains("version") && client_info["version"].is_string()) {
        text += " " + client_info["version"].get<std::string>();
    }
    constexpr auto maximum_bytes = size_t {120};
    if (text.size() > maximum_bytes) {
        text.resize(maximum_bytes);
    }
    return text;
}

// The result of looking for modern per-request metadata in params._meta.
struct MetaCheck {
    // True when the request opted into the modern revision (the protocolVersion key is present).
    bool modern {false};
    // Set when the request is malformed or asks for a version this server does not serve.
    std::optional<Json> error;
};

[[nodiscard]] auto check_meta(const IncomingMessage& message) -> MetaCheck {
    auto check = MetaCheck {};
    if (!message.params.contains("_meta")) {
        return check;
    }
    const Json& meta = message.params["_meta"];
    if (!meta.is_object()) {
        check.error = make_error(message.id, JsonRpcCode::InvalidParams, "Invalid params: _meta must be an object.");
        return check;
    }
    if (!meta.contains(std::string {protocol_version_meta_key})) {
        return check;
    }

    check.modern = true;
    const Json& version = meta[std::string {protocol_version_meta_key}];
    if (!version.is_string()) {
        check.error = make_error(message.id,
            JsonRpcCode::InvalidParams,
            std::format("Invalid params: _meta[\"{}\"] must be a string.", protocol_version_meta_key));
        return check;
    }
    if (version.get<std::string>() != modern_protocol_version) {
        auto data = Json::object();
        data["supported"] = Json::array({std::string {modern_protocol_version}});
        data["requested"] = version;
        check.error = make_error(
            message.id, JsonRpcCode::UnsupportedProtocolVersion, "Unsupported protocol version", std::move(data));
        return check;
    }
    const std::string capabilities_key {client_capabilities_meta_key};
    if (!meta.contains(capabilities_key) || !meta[capabilities_key].is_object()) {
        check.error = make_error(message.id,
            JsonRpcCode::InvalidParams,
            std::format(
                "Invalid params: _meta[\"{}\"] is required and must be an object.", client_capabilities_meta_key));
    }
    return check;
}

} // namespace

ProtocolHandler::ProtocolHandler(const ToolRegistry& registry, ServerIdentity identity)
    : registry_ {&registry}
    , identity_ {std::move(identity)} {
}

auto ProtocolHandler::server_info() const -> Json {
    auto info = Json::object();
    info["name"] = identity_.name;
    info["title"] = identity_.title;
    info["version"] = identity_.version;
    return info;
}

auto ProtocolHandler::handle(const std::string_view line) -> ProtocolStep {
    const IncomingMessage message = parse_message(line);
    switch (message.kind) {
    case MessageKind::Invalid:
        return step_with(make_error(message.id, message.error_code, message.error_message));
    case MessageKind::Request:
        return handle_request(message);
    case MessageKind::Notification:
        return handle_notification(message);
    case MessageKind::Response:
        return {};
    }
    return {};
}

auto ProtocolHandler::handle_request(const IncomingMessage& message) -> ProtocolStep {
    if (message.method == "initialize") {
        return step_with(handle_initialize(message));
    }

    const MetaCheck meta = check_meta(message);
    if (meta.error.has_value()) {
        return step_with(*meta.error);
    }
    const auto era = meta.modern ? ProtocolEra::Modern : ProtocolEra::Handshake;

    if (message.method == "ping") {
        if (era == ProtocolEra::Modern) {
            return step_with(make_error(
                message.id, JsonRpcCode::MethodNotFound, "Method not found: ping was removed in protocol 2026-07-28."));
        }
        return step_with(make_result(message.id, Json::object()));
    }
    if (message.method == "server/discover") {
        if (era != ProtocolEra::Modern) {
            return invalid_params(message.id,
                std::format("Invalid params: server/discover needs _meta[\"{}\"] and _meta[\"{}\"].",
                    protocol_version_meta_key,
                    client_capabilities_meta_key));
        }
        return step_with(handle_discover(message));
    }

    const bool known = message.method == "tools/list" || message.method == "tools/call";
    if (!known) {
        return step_with(
            make_error(message.id, JsonRpcCode::MethodNotFound, std::format("Method not found: {}", message.method)));
    }
    if (era == ProtocolEra::Handshake && !handshake_complete_) {
        return invalid_params(message.id,
            std::format("Invalid params: send initialize first, or put _meta[\"{}\"] and _meta[\"{}\"] on the request "
                        "(protocol {}).",
                protocol_version_meta_key,
                client_capabilities_meta_key,
                modern_protocol_version));
    }
    if (message.method == "tools/list") {
        return step_with(handle_tools_list(message, era));
    }
    return handle_tools_call(message, era);
}

auto ProtocolHandler::handle_notification(const IncomingMessage& message) -> ProtocolStep {
    if (message.method == "notifications/cancelled") {
        const auto request_id = message.params.find("requestId");
        const bool usable =
            request_id != message.params.end() && (request_id->is_string() || request_id->is_number_integer());
        if (usable) {
            return ProtocolStep {.cancel_key = request_id_key(*request_id)};
        }
    }
    // notifications/initialized and every other notification need no action: the handshake is complete once
    // initialize has been answered.
    return {};
}

auto ProtocolHandler::handle_initialize(const IncomingMessage& message) -> Json {
    const Json& params = message.params;
    if (!params.contains("protocolVersion") || !params["protocolVersion"].is_string()) {
        return make_error(
            message.id, JsonRpcCode::InvalidParams, "Invalid params: initialize needs a protocolVersion string.");
    }
    if (!params.contains("capabilities") || !params["capabilities"].is_object()) {
        return make_error(
            message.id, JsonRpcCode::InvalidParams, "Invalid params: initialize needs a capabilities object.");
    }

    const auto requested = params["protocolVersion"].get<std::string>();
    negotiated_version_ =
        is_handshake_version(requested) ? requested : std::string {handshake_protocol_versions.front()};
    handshake_complete_ = true;
    client_description_ = params.contains("clientInfo") ? describe_client(params["clientInfo"]) : std::string {};
    note_client(params.value("clientInfo", Json {}));

    auto result = Json::object();
    result["protocolVersion"] = negotiated_version_;
    result["capabilities"] = Json {{"tools", Json {{"listChanged", false}}}};
    result["serverInfo"] = server_info();
    if (!identity_.instructions.empty()) {
        result["instructions"] = identity_.instructions;
    }
    return make_result(message.id, std::move(result));
}

auto ProtocolHandler::note_client(const Json& client_info) const -> void {
    if (const std::string client = describe_client(client_info); !client.empty() && client_callback_) {
        client_callback_(client);
    }
}

auto ProtocolHandler::handle_discover(const IncomingMessage& message) const -> Json {
    auto result = Json::object();
    result["resultType"] = "complete";
    result["supportedVersions"] = Json::array({std::string {modern_protocol_version}});
    result["capabilities"] = Json {{"tools", Json::object()}};
    auto meta = Json::object();
    meta[std::string {server_info_meta_key}] = server_info();
    result["_meta"] = std::move(meta);
    if (!identity_.instructions.empty()) {
        result["instructions"] = identity_.instructions;
    }
    result["ttlMs"] = cache_lifetime_ms;
    result["cacheScope"] = "public";
    return make_result(message.id, std::move(result));
}

auto ProtocolHandler::handle_tools_list(const IncomingMessage& message, const ProtocolEra era) const -> Json {
    const auto cursor = message.params.find("cursor");
    if (cursor != message.params.end() && !(cursor->is_string() && cursor->get_ref<const std::string&>().empty())) {
        return make_error(
            message.id, JsonRpcCode::InvalidParams, "Invalid params: cursor is not valid; the tool list has one page.");
    }

    auto result = Json::object();
    result["tools"] = registry_->list();
    if (era == ProtocolEra::Modern) {
        result["resultType"] = "complete";
        result["ttlMs"] = cache_lifetime_ms;
        result["cacheScope"] = "public";
        auto meta = Json::object();
        meta[std::string {server_info_meta_key}] = server_info();
        result["_meta"] = std::move(meta);
    }
    return make_result(message.id, std::move(result));
}

auto ProtocolHandler::handle_tools_call(const IncomingMessage& message, const ProtocolEra era) const -> ProtocolStep {
    const Json& params = message.params;
    if (!params.contains("name") || !params["name"].is_string()) {
        return invalid_params(message.id, "Invalid params: tools/call needs a tool name string.");
    }
    auto arguments = Json::object();
    if (params.contains("arguments")) {
        if (!params["arguments"].is_object()) {
            return invalid_params(message.id, "Invalid params: arguments must be an object.");
        }
        arguments = params["arguments"];
    }
    if (const auto meta = params.find("_meta"); era == ProtocolEra::Modern && meta != params.end()) {
        note_client(meta->value(std::string {client_info_meta_key}, Json {}));
    }
    const auto name = params["name"].get<std::string>();
    const ToolDefinition* const tool = registry_->find(name);
    if (tool == nullptr) {
        return invalid_params(message.id, std::format("Unknown tool: {}", name));
    }
    return ProtocolStep {
        .call = PendingToolCall {.id = message.id, .tool = tool, .arguments = std::move(arguments), .era = era},
    };
}

auto ProtocolHandler::tool_response(const PendingToolCall& call, Json call_result) const -> Json {
    if (call.era == ProtocolEra::Modern) {
        call_result["resultType"] = "complete";
        auto meta = Json::object();
        meta[std::string {server_info_meta_key}] = server_info();
        call_result["_meta"] = std::move(meta);
    }
    return make_result(call.id, std::move(call_result));
}

} // namespace vidchopper::mcp
