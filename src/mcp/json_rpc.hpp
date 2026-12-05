#pragma once

#include "core/types.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>

// JSON-RPC 2.0 framing for MCP over stdio: one message per line, no batches.
namespace vidchopper::mcp {

using Json = nlohmann::json;

enum class JsonRpcCode : i32 {
    ParseError = -32700,
    InvalidRequest = -32600,
    MethodNotFound = -32601,
    InvalidParams = -32602,
    InternalError = -32603,
    // Defined by MCP revision 2026-07-28 for a request whose protocol version the server does not serve.
    UnsupportedProtocolVersion = -32022,
};

enum class MessageKind : u8 {
    Request = 0,
    Notification = 1,
    // A response from the client. This server never sends requests, so it ignores these.
    Response = 2,
    Invalid = 3,
};

struct IncomingMessage {
    MessageKind kind {MessageKind::Invalid};
    // Set for a Request. Always a string or an integer.
    Json id;
    std::string method;
    // Always an object for a Request or Notification.
    Json params = Json::object();
    // Set for Invalid: the error to answer with, and the request id when it could be read (null otherwise).
    JsonRpcCode error_code {JsonRpcCode::InvalidRequest};
    std::string error_message;
};

// Parses one line. Never throws.
[[nodiscard]] auto parse_message(std::string_view line) -> IncomingMessage;

[[nodiscard]] auto make_result(const Json& id, Json result) -> Json;
[[nodiscard]] auto make_error(const Json& id, JsonRpcCode code, std::string_view message, Json data = Json {}) -> Json;
[[nodiscard]] auto make_notification(std::string_view method, Json params) -> Json;

// A stable map key for a request id: "s:<text>" for strings and "n:<number>" for integers.
[[nodiscard]] auto request_id_key(const Json& id) -> std::string;

// Serializes to a single line. Invalid UTF-8 is replaced, never thrown on.
[[nodiscard]] auto to_wire(const Json& message) -> std::string;

} // namespace vidchopper::mcp
