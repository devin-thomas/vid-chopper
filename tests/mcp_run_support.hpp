#pragma once

#include "mcp/run_registry.hpp"
#include "mcp/run_tools.hpp"
#include "mcp_test_support.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// A pretend FFmpeg for the export run tests. It answers ffprobe for the registered sources, "encodes" a clip by
// writing a small file that records its own length, and can be told to hold, fail or collide, so a test controls
// exactly when each run is where. It honours the stop token the way the real process runner does.
namespace mcp_test {

class FakeMediaWorld final {
public:
    FakeMediaWorld()
        : state_ {std::make_shared<State>()} {
    }

    // Registers a source video by file name. Call before executor().
    auto add_source(const std::string& file_name, const std::string& seconds = "6.0") -> void {
        state_->sources.add(file_name, FakeMedia {.duration = seconds});
    }

    [[nodiscard]] auto executor() const -> ProcessExecutor {
        const auto state = state_;
        const ProcessExecutor probe = state->sources.executor();
        return [state, probe](const ProcessRequest& request) -> ProcessResult {
            const auto& arguments = request.arguments;
            if (std::ranges::find(arguments, std::string {"-progress"}) != arguments.end()) {
                return encode(*state, request);
            }
            if (std::ranges::find(arguments, std::string {"lavfi"}) != arguments.end()) {
                return state->fail_hardware.load() ? ProcessResult {.state = vidchopper::ProcessExitState::NonzeroExit,
                                                         .exit_code = 1,
                                                         .standard_error = "Unknown encoder"}
                                                   : ProcessResult {.state = vidchopper::ProcessExitState::Success};
            }
            return describe(*state, request, probe);
        };
    }

    // Encodes of this source (by file name) from the given call number on wait until released or cancelled.
    auto hold(const std::string& source_name, const size_t from_call = 1) -> void {
        const std::lock_guard<std::mutex> lock {state_->mutex};
        state_->hold_from[source_name] = from_call;
    }
    auto release(const std::string& source_name) -> void {
        {
            const std::lock_guard<std::mutex> lock {state_->mutex};
            state_->hold_from.erase(source_name);
        }
        state_->changed.notify_all();
    }
    auto release_all() -> void {
        {
            const std::lock_guard<std::mutex> lock {state_->mutex};
            state_->hold_from.clear();
        }
        state_->changed.notify_all();
    }
    auto fail_encodes(const std::string& source_name) -> void {
        const std::lock_guard<std::mutex> lock {state_->mutex};
        state_->failing.insert(source_name);
    }
    // The clip is written with a length this many milliseconds off, so its verification fails.
    auto skew_clips(const std::string& source_name, const std::int64_t delta_ms) -> void {
        const std::lock_guard<std::mutex> lock {state_->mutex};
        state_->skew[source_name] = delta_ms;
    }
    // During this source's n-th encode, someone else creates `target`.
    auto collide(const std::string& source_name, const size_t on_call, Path target) -> void {
        const std::lock_guard<std::mutex> lock {state_->mutex};
        state_->collisions.push_back(Collision {source_name, on_call, std::move(target)});
    }
    auto fail_hardware_tests() -> void {
        state_->fail_hardware = true;
    }

    [[nodiscard]] auto started() const -> size_t {
        const std::lock_guard<std::mutex> lock {state_->mutex};
        return state_->started;
    }
    [[nodiscard]] auto active() const -> size_t {
        const std::lock_guard<std::mutex> lock {state_->mutex};
        return state_->active;
    }
    [[nodiscard]] auto max_active() const -> size_t {
        const std::lock_guard<std::mutex> lock {state_->mutex};
        return state_->max_active;
    }
    [[nodiscard]] auto calls_for(const std::string& source_name) const -> size_t {
        const std::lock_guard<std::mutex> lock {state_->mutex};
        const auto found = state_->calls.find(source_name);
        return found == state_->calls.end() ? size_t {0} : found->second;
    }
    // Waits until this many encodes are running at once.
    [[nodiscard]] auto wait_for_active(
        const size_t count, const std::chrono::milliseconds timeout = std::chrono::seconds {10}) const -> bool {
        std::unique_lock<std::mutex> lock {state_->mutex};
        return state_->changed.wait_for(lock, timeout, [&]() -> bool { return state_->active >= count; });
    }
    [[nodiscard]] auto wait_for_calls(const std::string& source_name,
        const size_t count,
        const std::chrono::milliseconds timeout = std::chrono::seconds {10}) const -> bool {
        std::unique_lock<std::mutex> lock {state_->mutex};
        return state_->changed.wait_for(lock, timeout, [&]() -> bool {
            const auto found = state_->calls.find(source_name);
            return found != state_->calls.end() && found->second >= count;
        });
    }

private:
    struct Collision {
        std::string source;
        size_t on_call {0};
        Path target;
    };

    struct State {
        FakeFfprobe sources;
        mutable std::mutex mutex;
        mutable std::condition_variable changed;
        std::map<std::string, size_t> hold_from;
        std::set<std::string> failing;
        std::map<std::string, std::int64_t> skew;
        std::vector<Collision> collisions;
        std::map<std::string, size_t> calls;
        size_t started {0};
        size_t active {0};
        size_t max_active {0};
        std::atomic<bool> fail_hardware {false};
    };

    [[nodiscard]] static auto duration_ms_of(const std::string& timecode) -> std::int64_t {
        // HH:MM:SS.mmm
        if (timecode.size() < 12) {
            return 0;
        }
        const auto number = [&](const size_t at, const size_t length) -> std::int64_t {
            return std::stoll(timecode.substr(at, length));
        };
        return ((number(0, 2) * 60 + number(3, 2)) * 60 + number(6, 2)) * 1000 + number(9, 3);
    }

    [[nodiscard]] static auto encode(State& state, const ProcessRequest& request) -> ProcessResult {
        const auto& arguments = request.arguments;
        const auto after = [&](const std::string& flag) -> std::string {
            const auto found = std::ranges::find(arguments, flag);
            return found == arguments.end() || found + 1 == arguments.end() ? std::string {} : *(found + 1);
        };
        const Path output = vidchopper::path_from_utf8(arguments.back());
        const std::string source = vidchopper::path_to_utf8(vidchopper::path_from_utf8(after("-i")).filename());
        const std::int64_t duration_ms = duration_ms_of(after("-t"));

        auto intruder = std::vector<Path> {};
        auto fails = false;
        auto skew = std::int64_t {0};
        size_t call = 0;
        {
            const std::lock_guard<std::mutex> lock {state.mutex};
            call = ++state.calls[source];
            ++state.started;
            ++state.active;
            state.max_active = (std::max)(state.max_active, state.active);
            for (const Collision& collision : state.collisions) {
                if (collision.source == source && collision.on_call == call) {
                    intruder.push_back(collision.target);
                }
            }
            fails = state.failing.contains(source);
            if (const auto found = state.skew.find(source); found != state.skew.end()) {
                skew = found->second;
            }
        }
        state.changed.notify_all();
        if (request.standard_output_chunk) {
            request.standard_output_chunk("out_time_us=" + std::to_string(duration_ms * 500) + "\nprogress=continue\n");
        }
        {
            std::unique_lock<std::mutex> lock {state.mutex};
            const auto held = [&]() -> bool {
                const auto found = state.hold_from.find(source);
                return found != state.hold_from.end() && call >= found->second;
            };
            while (held() && !request.stop_token.stop_requested()) {
                state.changed.wait_for(lock, std::chrono::milliseconds {5});
            }
            if (request.stop_token.stop_requested()) {
                --state.active;
                lock.unlock();
                state.changed.notify_all();
                return ProcessResult {.state = vidchopper::ProcessExitState::Cancelled,
                    .error_message = "Process cancellation was requested."};
            }
        }
        for (const Path& target : intruder) {
            write_file(target, "someone else's file");
        }
        auto result = ProcessResult {.state = vidchopper::ProcessExitState::Success};
        if (fails) {
            result = ProcessResult {.state = vidchopper::ProcessExitState::NonzeroExit,
                .exit_code = 1,
                .standard_error = "Conversion failed!"};
        } else {
            write_file(output, "FAKECLIP " + std::to_string(duration_ms + skew));
            if (request.standard_output_chunk) {
                request.standard_output_chunk("out_time_us=" + std::to_string(duration_ms * 1000) + "\nprogress=end\n");
            }
        }
        {
            const std::lock_guard<std::mutex> lock {state.mutex};
            --state.active;
        }
        state.changed.notify_all();
        return result;
    }

    // ffprobe: a file this world wrote reports the length written into it; anything else is a registered source.
    [[nodiscard]] static auto describe(
        State&, const ProcessRequest& request, const ProcessExecutor& probe) -> ProcessResult {
        const std::string target = request.arguments.empty() ? std::string {} : request.arguments.back();
        const Path path = vidchopper::path_from_utf8(target);
        std::error_code error;
        if (std::filesystem::is_regular_file(path, error)) {
            const std::string content = read_file(path);
            if (content.starts_with("FAKECLIP ")) {
                const double seconds = static_cast<double>(std::stoll(content.substr(9))) / 1000.0;
                auto root = Json::object();
                root["format"] = Json {{"duration", std::format("{:.3f}", seconds)}};
                root["streams"] = Json::array({Json {{"index", 0},
                    {"codec_type", "video"},
                    {"codec_name", "h264"},
                    {"avg_frame_rate", "24/1"},
                    {"width", 1920},
                    {"height", 1080}}});
                root["chapters"] = Json::array();
                return ProcessResult {.state = vidchopper::ProcessExitState::Success, .standard_output = root.dump()};
            }
        }
        return probe(request);
    }

    std::shared_ptr<State> state_;
};

// A registry of all thirteen tools wired to the fake world.
struct RunHarness {
    std::shared_ptr<vidchopper::mcp::ToolContext> context;
    vidchopper::mcp::ToolRegistry registry;
    Path settings_path;
    // Declared last: destroyed first, so a run is stopped before the registry and context go away.
    std::shared_ptr<vidchopper::mcp::RunRegistry> runs;
};

[[nodiscard]] inline auto make_run_harness(const FakeMediaWorld& world,
    const Path& root,
    const vidchopper::mcp::RunLimits limits = {}) -> std::unique_ptr<RunHarness> {
    auto harness = std::make_unique<RunHarness>();
    harness->settings_path = root / "settings" / "VidChopperCLI.ini";
    harness->context = std::make_shared<vidchopper::mcp::ToolContext>();
    harness->context->executable_path = root / "bin" / "VidChopperMCP";
    harness->context->config_options.explicit_path = harness->settings_path;
    harness->context->process_executor = world.executor();
    harness->context->product_version = "9.9.9";
    harness->context->limits = vidchopper::mcp::ReportedLimits {
        .maximum_message_bytes = 1024 * 1024, .concurrent_tool_calls = 4, .pending_tool_calls = 16};
    harness->runs = std::make_shared<vidchopper::mcp::RunRegistry>(limits, harness->context->process_executor);
    harness->context->runs = harness->runs;
    vidchopper::mcp::register_all_tools(harness->registry, harness->context);
    return harness;
}

[[nodiscard]] inline auto call_run_tool(
    const RunHarness& harness, const std::string_view name, const Json& arguments) -> Json {
    const vidchopper::mcp::ToolDefinition* const tool = harness.registry.find(name);
    test_support::expect_true(tool != nullptr, "the tool should be registered");
    return harness.registry.call(*tool, arguments, std::stop_token {});
}

} // namespace mcp_test
