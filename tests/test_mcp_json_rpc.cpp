#include "mcp/json_rpc.hpp"
#include "mcp/log.hpp"
#include "mcp/stdio_channel.hpp"
#include "test_support.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace vidchopper;
using namespace vidchopper::mcp;

namespace {

auto test_request_parsing() -> void {
    const IncomingMessage request =
        parse_message(R"({"jsonrpc":"2.0","id":7,"method":"tools/list","params":{"cursor":""}})");
    test_support::expect_true(request.kind == MessageKind::Request, "a message with id and method is a request");
    test_support::expect_eq(request.method, std::string {"tools/list"}, "the method should be kept");
    test_support::expect_eq(request.id, Json(7), "the integer id should be kept");
    test_support::expect_true(request.params.contains("cursor"), "params should be kept");

    const IncomingMessage string_id = parse_message(R"({"jsonrpc":"2.0","id":"abc","method":"ping"})");
    test_support::expect_true(string_id.kind == MessageKind::Request, "a string id is a request");
    test_support::expect_true(string_id.params.is_object(), "missing params should become an empty object");

    const IncomingMessage notification = parse_message(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    test_support::expect_true(notification.kind == MessageKind::Notification, "no id means a notification");

    const IncomingMessage response = parse_message(R"({"jsonrpc":"2.0","id":3,"result":{}})");
    test_support::expect_true(response.kind == MessageKind::Response, "a result is a response");
}

auto test_malformed_messages() -> void {
    const IncomingMessage broken = parse_message("{not json");
    test_support::expect_true(broken.kind == MessageKind::Invalid, "bad JSON is invalid");
    test_support::expect_true(broken.error_code == JsonRpcCode::ParseError, "bad JSON is a parse error");
    test_support::expect_true(broken.id.is_null(), "a parse error has no id");

    const IncomingMessage batch = parse_message(R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])");
    test_support::expect_true(batch.error_code == JsonRpcCode::InvalidRequest, "batches are refused");

    const IncomingMessage scalar = parse_message("42");
    test_support::expect_true(scalar.error_code == JsonRpcCode::InvalidRequest, "a bare number is not a message");

    const IncomingMessage no_version = parse_message(R"({"id":1,"method":"ping"})");
    test_support::expect_true(no_version.error_code == JsonRpcCode::InvalidRequest, "jsonrpc 2.0 is required");
    test_support::expect_eq(no_version.id, Json(1), "the id is kept so the error can be addressed");

    const IncomingMessage wrong_version = parse_message(R"({"jsonrpc":"1.0","id":1,"method":"ping"})");
    test_support::expect_true(wrong_version.error_code == JsonRpcCode::InvalidRequest, "only 2.0 is accepted");

    for (const std::string_view bad_id : {R"(null)", R"(1.5)", R"(true)", R"({"a":1})", R"([1])"}) {
        const IncomingMessage message =
            parse_message(std::string {R"({"jsonrpc":"2.0","method":"ping","id":)"} + std::string {bad_id} + "}");
        test_support::expect_true(
            message.kind == MessageKind::Invalid, "an id that is not a string or integer is refused");
        test_support::expect_true(message.id.is_null(), "a bad id is not echoed");
    }

    const IncomingMessage numeric_method = parse_message(R"({"jsonrpc":"2.0","id":1,"method":5})");
    test_support::expect_true(numeric_method.kind == MessageKind::Invalid, "the method must be a string");
    const IncomingMessage empty_method = parse_message(R"({"jsonrpc":"2.0","id":1,"method":""})");
    test_support::expect_true(empty_method.kind == MessageKind::Invalid, "the method must not be empty");

    const IncomingMessage array_params = parse_message(R"({"jsonrpc":"2.0","id":1,"method":"x","params":[1]})");
    test_support::expect_true(array_params.error_code == JsonRpcCode::InvalidParams, "params must be an object");
    test_support::expect_eq(array_params.id, Json(1), "the id is kept for an invalid params error");

    const IncomingMessage nothing = parse_message(R"({"jsonrpc":"2.0","id":1})");
    test_support::expect_true(nothing.kind == MessageKind::Invalid, "a message without method or result is invalid");

    const IncomingMessage invalid_utf8 = parse_message("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"\xC3\x28\"}");
    test_support::expect_true(invalid_utf8.kind == MessageKind::Invalid, "invalid UTF-8 is not a valid message");
}

auto test_serialization() -> void {
    const Json error = make_error(Json(1), JsonRpcCode::MethodNotFound, "nope");
    test_support::expect_eq(error["error"]["code"], Json(-32601), "the code should be the JSON-RPC code");
    test_support::expect_true(!error["error"].contains("data"), "no data member when there is no data");
    const Json with_data =
        make_error(Json(1), JsonRpcCode::UnsupportedProtocolVersion, "x", Json {{"supported", Json::array()}});
    test_support::expect_eq(with_data["error"]["code"], Json(-32022), "the unsupported version code is -32022");
    test_support::expect_true(with_data["error"].contains("data"), "data should be included when given");

    const std::string wire = to_wire(Json {{"text", "line one\nline two\r\n"}});
    test_support::expect_true(wire.find('\n') == std::string::npos, "a message must be one line");
    test_support::expect_true(wire.find('\r') == std::string::npos, "a message must not contain a carriage return");

    const std::string replaced = to_wire(Json {{"bytes", std::string {"bad \xC3\x28 utf8"}}});
    test_support::expect_true(!replaced.empty(), "invalid UTF-8 must not throw");

    test_support::expect_true(request_id_key(Json(1)) != request_id_key(Json("1")), "1 and \"1\" are different ids");
    test_support::expect_eq(request_id_key(Json("a")), request_id_key(Json("a")), "equal ids give equal keys");
}

[[nodiscard]] auto reader_over(std::vector<std::string> chunks, const size_t limit) -> LineReader {
    auto position = std::make_shared<size_t>(0);
    auto data = std::make_shared<std::vector<std::string>>(std::move(chunks));
    return LineReader {[position, data](char* const buffer, const size_t capacity) -> std::ptrdiff_t {
                           if (*position >= data->size()) {
                               return 0;
                           }
                           const std::string& chunk = (*data)[*position];
                           ++*position;
                           const size_t count = chunk.size() < capacity ? chunk.size() : capacity;
                           chunk.copy(buffer, count);
                           return static_cast<std::ptrdiff_t>(count);
                       },
        limit};
}

auto test_line_reader() -> void {
    auto reader = reader_over({"one\ntw", "o\r\nthree", "\n\nlast"}, 1024);
    auto line = std::string {};
    test_support::expect_true(reader.read_line(line) == ReadStatus::Line && line == "one", "first line");
    test_support::expect_true(
        reader.read_line(line) == ReadStatus::Line && line == "two", "a line split across chunks, CRLF removed");
    test_support::expect_true(
        reader.read_line(line) == ReadStatus::Line && line == "three", "a line ended by the next chunk");
    test_support::expect_true(
        reader.read_line(line) == ReadStatus::Line && line.empty(), "an empty line is returned as empty");
    test_support::expect_true(
        reader.read_line(line) == ReadStatus::Line && line == "last", "a final line without a newline is kept");
    test_support::expect_true(reader.read_line(line) == ReadStatus::EndOfInput, "then the input has ended");
    test_support::expect_true(reader.read_line(line) == ReadStatus::EndOfInput, "and stays ended");

    auto limited = reader_over({"short\n", std::string(40, 'x') + "\n", "after\n"}, 16);
    test_support::expect_true(limited.read_line(line) == ReadStatus::Line && line == "short", "a line under the limit");
    test_support::expect_true(limited.read_line(line) == ReadStatus::TooLong, "a line over the limit is reported");
    test_support::expect_true(
        limited.read_line(line) == ReadStatus::Line && line == "after", "reading continues after a long line");

    auto split_long = reader_over({std::string(10, 'a'), std::string(10, 'b'), "\nok\n"}, 16);
    test_support::expect_true(
        split_long.read_line(line) == ReadStatus::TooLong, "a long line split over chunks is reported once");
    test_support::expect_true(
        split_long.read_line(line) == ReadStatus::Line && line == "ok", "and the next line is intact");

    auto empty = reader_over({}, 16);
    test_support::expect_true(empty.read_line(line) == ReadStatus::EndOfInput, "an empty input ends at once");
}

auto test_line_writer() -> void {
    auto written = std::string {};
    auto writer = LineWriter {[&written](const std::string_view bytes) -> bool {
        written += std::string {bytes};
        return true;
    }};
    test_support::expect_true(writer.write_line("{\"a\":1}"), "a line should be written");
    test_support::expect_true(writer.write_line("{\"b\":2}"), "another line should be written");
    test_support::expect_eq(written, std::string {"{\"a\":1}\n{\"b\":2}\n"}, "each line ends with exactly one newline");

    auto calls = 0;
    auto failing = LineWriter {[&calls](const std::string_view) -> bool {
        ++calls;
        return false;
    }};
    test_support::expect_true(!failing.write_line("x"), "a failed sink should report failure");
    test_support::expect_true(!failing.write_line("y"), "and stay failed");
    test_support::expect_eq(calls, 1, "the sink should not be called again after it failed");
}

auto test_logger() -> void {
    auto lines = std::vector<std::string> {};
    auto logger = Logger {LogLevel::Info, [&lines](const std::string_view line) { lines.emplace_back(line); }};
    logger.log(LogLevel::Debug, "hidden");
    logger.log(LogLevel::Info, "shown\nsecond line");
    logger.log(LogLevel::Error, std::string(maximum_log_line_bytes * 3, 'x'));
    test_support::expect_eq(lines.size(), size_t {2}, "debug is filtered at info level");
    test_support::expect_true(lines[0].find('\n') == std::string::npos, "a log line stays on one line");
    test_support::expect_eq(lines[1].size(), maximum_log_line_bytes, "a long log line is cut to the bound");

    auto quiet_lines = std::vector<std::string> {};
    auto quiet =
        Logger {LogLevel::Quiet, [&quiet_lines](const std::string_view line) { quiet_lines.emplace_back(line); }};
    quiet.log(LogLevel::Error, "never");
    test_support::expect_true(quiet_lines.empty(), "quiet logs nothing");

    auto total = size_t {0};
    auto capped_lines = size_t {0};
    auto capped = Logger {LogLevel::Debug, [&](const std::string_view line) {
                              total += line.size() + 1;
                              ++capped_lines;
                          }};
    const auto chunk = std::string(maximum_log_line_bytes, 'y');
    for (auto index = size_t {0}; index < 2000; ++index) {
        capped.log(LogLevel::Info, chunk);
    }
    test_support::expect_true(total <= maximum_log_total_bytes + 128, "the total log output is bounded");
    test_support::expect_true(capped_lines < 2000, "logging stops after the cap");

    test_support::expect_true(parse_log_level("debug") == LogLevel::Debug, "debug parses");
    test_support::expect_true(!parse_log_level("loud").has_value(), "an unknown level is refused");
}

auto test_nesting_bound() -> void {
    const auto nested = [](const size_t levels) -> std::string {
        return R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"[[\\\"[[","arguments":{"a":)"
            + std::string(levels, '[') + std::string(levels, ']') + "}}}";
    };
    const IncomingMessage usual = parse_message(nested(20));
    test_support::expect_true(usual.kind == MessageKind::Request, "ordinary nesting is accepted");
    // Deep enough to overflow the stack of a parser or a copy that recurses once per level.
    for (const size_t levels : {size_t {126}, size_t {1000000}}) {
        const IncomingMessage deep = parse_message(nested(levels));
        test_support::expect_true(deep.kind == MessageKind::Invalid, "a message of nothing but brackets is refused");
        test_support::expect_eq(deep.id, Json(7), "the refusal names the request");
        test_support::expect_true(
            deep.error_message.find("128 levels") != std::string::npos, "the refusal says what the limit is");
    }
}

} // namespace

auto main() -> int {
    test_request_parsing();
    test_nesting_bound();
    test_malformed_messages();
    test_serialization();
    test_line_reader();
    test_line_writer();
    test_logger();
    return 0;
}
