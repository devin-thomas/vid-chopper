#pragma once

#include "core/path_utils.hpp"
#include "mcp/inspection_tools.hpp"
#include "mcp/json_schema.hpp"
#include "mcp/plan_store.hpp"
#include "mcp/tool_context.hpp"
#include "mcp/tool_registry.hpp"
#include "services/process_runner.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <stop_token>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace mcp_test {

using vidchopper::Path;
using vidchopper::ProcessExecutor;
using vidchopper::ProcessRequest;
using vidchopper::ProcessResult;
using vidchopper::mcp::Json;

// A directory under the system temp folder that is removed when the object goes away.
class TempDir final {
public:
    explicit TempDir(const std::string_view label) {
        static std::atomic<std::uint64_t> counter {0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path()
            / vidchopper::path_from_utf8(std::format("vidchopper mcp {} {} {}", label, stamp, counter++));
        std::filesystem::create_directories(path_);
    }
    TempDir(const TempDir&) = delete;
    auto operator=(const TempDir&) -> TempDir& = delete;
    ~TempDir() {
        auto error = std::error_code {};
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] auto path() const -> const Path& {
        return path_;
    }

private:
    Path path_;
};

inline auto write_file(const Path& path, const std::string_view text) -> void {
    std::filesystem::create_directories(path.parent_path());
    auto stream = std::ofstream {path, std::ios::binary};
    stream << text;
}

[[nodiscard]] inline auto read_file(const Path& path) -> std::string {
    auto stream = std::ifstream {path, std::ios::binary};
    auto buffer = std::ostringstream {};
    buffer << stream.rdbuf();
    return buffer.str();
}

// Every entry under a directory with its size, so a test can prove that a call created or changed nothing.
[[nodiscard]] inline auto tree_snapshot(const Path& root) -> std::vector<std::string> {
    auto entries = std::vector<std::string> {};
    auto error = std::error_code {};
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator {root, error}) {
        const bool is_file = entry.is_regular_file(error);
        entries.push_back(std::format("{} {}",
            vidchopper::path_to_utf8(entry.path()),
            is_file ? std::to_string(entry.file_size(error)) + " " + read_file(entry.path()) : std::string {"dir"}));
    }
    std::ranges::sort(entries);
    return entries;
}

struct FakeMedia {
    std::string duration {"6.0"};
    std::string frame_rate {"24/1"};
    // Embedded chapters as {title, start seconds, end seconds}.
    std::vector<std::tuple<std::string, double, double>> chapters;
    bool fail {false};
};

// Stands in for ffprobe: answers by the file name of the last argument and counts the calls.
class FakeFfprobe final {
public:
    auto add(const std::string& file_name, FakeMedia media) -> void {
        media_[file_name] = std::move(media);
    }

    [[nodiscard]] auto calls() const -> size_t {
        return calls_->load();
    }

    [[nodiscard]] auto executor() const -> ProcessExecutor {
        const auto media = media_;
        const auto calls = calls_;
        return [media, calls](const ProcessRequest& request) -> ProcessResult {
            ++*calls;
            const std::string source = request.arguments.empty() ? std::string {} : request.arguments.back();
            const std::string name = vidchopper::path_to_utf8(vidchopper::path_from_utf8(source).filename());
            const auto found = media.find(name);
            if (found == media.end() || found->second.fail) {
                return ProcessResult {
                    .state = vidchopper::ProcessExitState::NonzeroExit,
                    .exit_code = 1,
                    .standard_error = "No such file or invalid data",
                };
            }
            auto root = Json::object();
            root["format"] = Json {{"duration", found->second.duration}};
            root["streams"] = Json::array({Json {{"index", 0},
                                               {"codec_type", "video"},
                                               {"codec_name", "h264"},
                                               {"avg_frame_rate", found->second.frame_rate},
                                               {"width", 1920},
                                               {"height", 1080}},
                Json {{"index", 1}, {"codec_type", "audio"}, {"codec_name", "aac"}}});
            auto chapters = Json::array();
            for (const auto& [title, start, end] : found->second.chapters) {
                chapters.push_back(Json {{"start_time", std::to_string(start)},
                    {"end_time", std::to_string(end)},
                    {"tags", Json {{"title", title}}}});
            }
            root["chapters"] = std::move(chapters);
            return ProcessResult {.state = vidchopper::ProcessExitState::Success, .standard_output = root.dump()};
        };
    }

private:
    std::map<std::string, FakeMedia> media_;
    std::shared_ptr<std::atomic<size_t>> calls_ {std::make_shared<std::atomic<size_t>>(0)};
};

struct ToolHarness {
    std::shared_ptr<vidchopper::mcp::ToolContext> context;
    vidchopper::mcp::ToolRegistry registry;
    Path settings_path;
};

// A registry of the seven tools wired to a fake ffprobe and a settings path that does not exist yet.
[[nodiscard]] inline auto make_harness(const FakeFfprobe& ffprobe, const Path& root) -> std::unique_ptr<ToolHarness> {
    auto harness = std::make_unique<ToolHarness>();
    harness->settings_path = root / "settings" / "VidChopperCLI.ini";
    harness->context = std::make_shared<vidchopper::mcp::ToolContext>();
    harness->context->executable_path = root / "bin" / "VidChopperMCP";
    harness->context->config_options.explicit_path = harness->settings_path;
    harness->context->process_executor = ffprobe.executor();
    harness->context->product_version = "9.9.9";
    harness->context->limits = vidchopper::mcp::ReportedLimits {
        .maximum_message_bytes = 1024 * 1024, .concurrent_tool_calls = 4, .pending_tool_calls = 16};
    vidchopper::mcp::register_inspection_tools(harness->registry, harness->context);
    return harness;
}

// Calls a tool by name and returns the CallToolResult.
[[nodiscard]] inline auto call_tool(
    const ToolHarness& harness, const std::string_view name, const Json& arguments) -> Json {
    const vidchopper::mcp::ToolDefinition* const tool = harness.registry.find(name);
    test_support::expect_true(tool != nullptr, "the tool should be registered");
    return harness.registry.call(*tool, arguments, std::stop_token {});
}

// Checks the CallToolResult shape and that structuredContent satisfies the tool's advertised outputSchema.
template <typename Harness>
inline auto expect_conforms(const Harness& harness, const std::string_view name, const Json& result) -> void {
    test_support::expect_true(result.contains("structuredContent"), "a result should carry structuredContent");
    test_support::expect_true(result["isError"].is_boolean(), "a result should say whether it is an error");
    test_support::expect_true(result["content"].is_array() && result["content"][0]["type"] == "text",
        "a result should carry a text fallback");
    test_support::expect_true(
        Json::parse(result["content"][0]["text"].get<std::string>()) == result["structuredContent"],
        "the text fallback should be the serialized structured content");
    const vidchopper::mcp::ToolDefinition* const tool = harness.registry.find(name);
    const Json output_schema = vidchopper::mcp::result_envelope_schema(tool->data_schema);
    const vidchopper::mcp::SchemaValidation validation =
        vidchopper::mcp::validate_against_schema(output_schema, result["structuredContent"]);
    if (!validation.ok()) {
        test_support::fail(std::format("{} result violates its outputSchema at '{}': {} in {}",
            name,
            validation.violations.front().pointer,
            validation.violations.front().message,
            result["structuredContent"].dump()));
    }
    const bool ok = result["structuredContent"]["ok"].get<bool>();
    test_support::expect_true(ok == !result["isError"].get<bool>(), "isError should be the opposite of ok");
    test_support::expect_true(
        ok ? result["structuredContent"].contains("data") : result["structuredContent"].contains("error"),
        "ok results carry data and failures carry error");
}

[[nodiscard]] inline auto structured(const Json& result) -> const Json& {
    return result["structuredContent"];
}

[[nodiscard]] inline auto error_code_of(const Json& result) -> std::string {
    return result["structuredContent"]["error"]["code"].get<std::string>();
}

// Thread-safe collection of lines written by a server, with a way to wait for them.
class Capture final {
public:
    auto add(const std::string_view line) -> void {
        {
            const std::lock_guard<std::mutex> lock {mutex_};
            lines_.emplace_back(line);
        }
        changed_.notify_all();
    }

    [[nodiscard]] auto wait_for_count(
        const size_t count, const std::chrono::milliseconds timeout = std::chrono::seconds {10}) -> bool {
        std::unique_lock<std::mutex> lock {mutex_};
        return changed_.wait_for(lock, timeout, [&]() -> bool { return lines_.size() >= count; });
    }

    [[nodiscard]] auto lines() const -> std::vector<std::string> {
        const std::lock_guard<std::mutex> lock {mutex_};
        return lines_;
    }

    // The response with this id, or null when there is none (yet).
    [[nodiscard]] auto find_response(const Json& id) const -> Json {
        for (const std::string& line : lines()) {
            const Json message = Json::parse(line, nullptr, false);
            if (message.is_object() && message.contains("id") && message["id"] == id) {
                return message;
            }
        }
        return Json {};
    }

    [[nodiscard]] auto wait_for_response(
        const Json& id, const std::chrono::milliseconds timeout = std::chrono::seconds {10}) -> Json {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            if (const Json found = find_response(id); !found.is_null()) {
                return found;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds {5});
        }
        return Json {};
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::string> lines_;
};

// A byte source a test can feed line by line; read blocks until data or close.
class Feed final {
public:
    auto push(const std::string_view line) -> void {
        {
            const std::lock_guard<std::mutex> lock {mutex_};
            data_ += std::string {line} + "\n";
        }
        ready_.notify_all();
    }

    auto push_raw(const std::string_view bytes) -> void {
        {
            const std::lock_guard<std::mutex> lock {mutex_};
            data_ += std::string {bytes};
        }
        ready_.notify_all();
    }

    auto close() -> void {
        {
            const std::lock_guard<std::mutex> lock {mutex_};
            closed_ = true;
        }
        ready_.notify_all();
    }

    [[nodiscard]] auto read(char* const buffer, const size_t capacity) -> std::ptrdiff_t {
        std::unique_lock<std::mutex> lock {mutex_};
        ready_.wait(lock, [this]() -> bool { return !data_.empty() || closed_; });
        if (data_.empty()) {
            return 0;
        }
        const size_t count = capacity < data_.size() ? capacity : data_.size();
        data_.copy(buffer, count);
        data_.erase(0, count);
        return static_cast<std::ptrdiff_t>(count);
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::string data_;
    bool closed_ {false};
};

[[nodiscard]] inline auto request(
    const Json& id, const std::string_view method, Json params = Json::object()) -> std::string {
    auto message = Json::object();
    message["jsonrpc"] = "2.0";
    message["id"] = id;
    message["method"] = std::string {method};
    message["params"] = std::move(params);
    return message.dump();
}

[[nodiscard]] inline auto notification(const std::string_view method, Json params = Json::object()) -> std::string {
    auto message = Json::object();
    message["jsonrpc"] = "2.0";
    message["method"] = std::string {method};
    message["params"] = std::move(params);
    return message.dump();
}

[[nodiscard]] inline auto modern_meta() -> Json {
    return Json {{"io.modelcontextprotocol/protocolVersion", "2026-07-28"},
        {"io.modelcontextprotocol/clientInfo", Json {{"name", "test"}, {"version", "1"}}},
        {"io.modelcontextprotocol/clientCapabilities", Json::object()}};
}

[[nodiscard]] inline auto initialize_params(const std::string_view version = "2025-11-25") -> Json {
    return Json {{"protocolVersion", std::string {version}},
        {"capabilities", Json::object()},
        {"clientInfo", Json {{"name", "test-client"}, {"version", "1.0"}}}};
}

} // namespace mcp_test
