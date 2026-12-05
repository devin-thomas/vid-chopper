#include "mcp/json_rpc.hpp"

#include <string>
#include <utility>

namespace vidchopper::mcp {

namespace {

[[nodiscard]] auto is_valid_id(const Json& id) -> bool {
    return id.is_string() || id.is_number_integer();
}

[[nodiscard]] auto invalid(const JsonRpcCode code, std::string message, Json id = Json {}) -> IncomingMessage {
    return IncomingMessage {
        .kind = MessageKind::Invalid,
        .id = std::move(id),
        .error_code = code,
        .error_message = std::move(message),
    };
}

} // namespace

auto parse_message(const std::string_view line) -> IncomingMessage {
    const Json document = Json::parse(line.begin(), line.end(), nullptr, false);
    if (document.is_discarded()) {
        return invalid(JsonRpcCode::ParseError, "Parse error: the message is not valid JSON.");
    }
    if (document.is_array()) {
        return invalid(JsonRpcCode::InvalidRequest, "Invalid Request: JSON-RPC batches are not supported.");
    }
    if (!document.is_object()) {
        return invalid(JsonRpcCode::InvalidRequest, "Invalid Request: a message must be a JSON object.");
    }

    auto id = Json {};
    const bool has_id = document.contains("id");
    if (has_id) {
        if (!is_valid_id(document["id"])) {
            return invalid(JsonRpcCode::InvalidRequest, "Invalid Request: id must be a string or an integer.");
        }
        id = document["id"];
    }
    if (!document.contains("jsonrpc") || document["jsonrpc"] != "2.0") {
        return invalid(JsonRpcCode::InvalidRequest, "Invalid Request: jsonrpc must be \"2.0\".", id);
    }

    if (document.contains("method")) {
        if (!document["method"].is_string() || document["method"].get_ref<const std::string&>().empty()) {
            return invalid(JsonRpcCode::InvalidRequest, "Invalid Request: method must be a non-empty string.", id);
        }
        auto message = IncomingMessage {
            .kind = has_id ? MessageKind::Request : MessageKind::Notification,
            .id = id,
            .method = document["method"].get<std::string>(),
        };
        if (document.contains("params")) {
            if (!document["params"].is_object()) {
                return invalid(JsonRpcCode::InvalidParams, "Invalid params: params must be an object.", id);
            }
            message.params = document["params"];
        }
        return message;
    }

    if (has_id && (document.contains("result") || document.contains("error"))) {
        return IncomingMessage {.kind = MessageKind::Response, .id = id};
    }
    return invalid(JsonRpcCode::InvalidRequest, "Invalid Request: missing method.", id);
}

auto make_result(const Json& id, Json result) -> Json {
    return Json {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

auto make_error(const Json& id, const JsonRpcCode code, const std::string_view message, Json data) -> Json {
    auto error = Json {{"code", static_cast<i32>(code)}, {"message", std::string {message}}};
    if (!data.is_null()) {
        error["data"] = std::move(data);
    }
    return Json {{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(error)}};
}

auto make_notification(const std::string_view method, Json params) -> Json {
    return Json {{"jsonrpc", "2.0"}, {"method", std::string {method}}, {"params", std::move(params)}};
}

auto request_id_key(const Json& id) -> std::string {
    return (id.is_string() ? "s:" : "n:") + (id.is_string() ? id.get<std::string>() : id.dump());
}

auto to_wire(const Json& message) -> std::string {
    return message.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace vidchopper::mcp
