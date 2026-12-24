// The connection between a window and an agent's program, with real pipes and sockets.
#include "live/local_channel.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <format>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace vidchopper;
using namespace vidchopper::live;
using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] auto echo() -> ServerHandlers {
    return ServerHandlers {
        .request = [](u64, const std::string& line, const Reply& reply) { reply.send("echo " + line); },
        .caller_left = [](u64) {},
    };
}

auto test_request_and_reply() -> void {
    auto server = LocalServer {};
    test_support::expect_eq(server.start(echo()), std::string {}, "the server starts");
    const CallResult result = call(server.address(), "hello", 5s);
    test_support::expect_true(result.ok() && result.line == "echo hello", "a reply comes back");
    const auto large = std::string(3 * 1024 * 1024, 'x');
    const CallResult big = call(server.address(), large, 20s);
    test_support::expect_true(big.ok() && big.line.size() == large.size() + 5, "a large one too");

    const std::vector<Endpoint> endpoints = list_endpoints();
    const auto listed = std::ranges::find(endpoints, server.address(), &Endpoint::address);
    test_support::expect_true(listed != endpoints.end(), "the window can be found");
    const std::string address = server.address();
    server.stop();
    test_support::expect_true(
        call(address, "hello", 1s).status == CallStatus::NotFound, "nothing is there after it closes");
    const std::vector<Endpoint> left = list_endpoints();
    test_support::expect_true(
        std::ranges::find(left, address, &Endpoint::address) == left.end(), "and it is not listed any more");
}

auto test_many_callers() -> void {
    auto server = LocalServer {};
    test_support::expect_eq(server.start(echo()), std::string {}, "the server starts");
    auto failures = std::atomic<int> {0};
    {
        auto threads = std::vector<std::jthread> {};
        for (auto thread = 0; thread < 8; ++thread) {
            threads.emplace_back([&server, &failures, thread]() {
                for (auto round = 0; round < 100; ++round) {
                    const std::string text = std::format("{}/{}", thread, round);
                    const CallResult result = call(server.address(), text, 20s);
                    if (!result.ok() || result.line != "echo " + text) {
                        ++failures;
                    }
                }
            });
        }
    }
    test_support::expect_eq(failures.load(), 0, "eight callers at once each get their own replies");
}

// Holds requests until the test answers them.
struct Desk {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<Reply> replies;
    int left {0};

    [[nodiscard]] auto handlers() -> ServerHandlers {
        return ServerHandlers {
            .request =
                [this](u64, const std::string& line, const Reply& reply) {
                    // Another program on this computer can be looking for windows just now.
                    if (line != "wait") {
                        reply.send("{}");
                        return;
                    }
                    const auto lock = std::scoped_lock {mutex};
                    replies.push_back(reply);
                    changed.notify_all();
                },
            .caller_left =
                [this](u64) {
                    const auto lock = std::scoped_lock {mutex};
                    ++left;
                    changed.notify_all();
                },
        };
    }
    [[nodiscard]] auto wait_until(const auto& condition) -> bool {
        auto lock = std::unique_lock {mutex};
        return changed.wait_for(lock, 10s, condition);
    }
};

auto test_leaving() -> void {
    auto desk = Desk {};
    auto server = LocalServer {};
    test_support::expect_eq(server.start(desk.handlers()), std::string {}, "the server starts");
    auto result = CallResult {};
    auto stop = std::stop_source {};
    auto caller = std::thread {[&]() { result = call(server.address(), "wait", 30s, stop.get_token()); }};
    test_support::expect_true(desk.wait_until([&]() { return desk.replies.size() == 1; }), "the request arrives");
    const Clock::time_point begin = Clock::now();
    stop.request_stop();
    caller.join();
    test_support::expect_true(result.status == CallStatus::Cancelled, "a cancelled call says so");
    test_support::expect_true(desk.wait_until([&]() { return desk.left == 1; }), "and the window notices");
    test_support::expect_true(Clock::now() - begin < 1s, "within a second");
    test_support::expect_true(desk.replies.front().caller_left(), "the reply knows that nobody waits");
    desk.replies.front().send("too late");

    test_support::expect_true(
        call(server.address(), "wait", 100ms).status == CallStatus::TimedOut, "a call can run out of time");

    auto closed = CallResult {};
    auto last = std::thread {[&]() { closed = call(server.address(), "wait", 30s); }};
    test_support::expect_true(desk.wait_until([&]() { return desk.replies.size() == 3; }), "the last request arrives");
    const Clock::time_point closing = Clock::now();
    server.stop();
    last.join();
    test_support::expect_true(closed.status == CallStatus::Closed,
        std::format("a window that closes ends the call (status {} after {} ms)",
            static_cast<int>(closed.status),
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - closing).count()));
    test_support::expect_true(Clock::now() - closing < 1s, "within a second");
}

// A call that arrives while the window closes gets an answer or an end, whichever moment it hits.
auto test_closing_race() -> void {
    for (auto round = 0; round < 200; ++round) {
        auto desk = Desk {};
        auto server = LocalServer {};
        test_support::expect_eq(server.start(desk.handlers()), std::string {}, "the server starts");
        auto results = std::vector<CallResult>(3);
        const Clock::time_point begin = Clock::now();
        {
            auto callers = std::vector<std::jthread> {};
            for (CallResult& result : results) {
                callers.emplace_back([&server, &result]() { result = call(server.address(), "wait", 20s); });
            }
            std::this_thread::sleep_for(std::chrono::microseconds {round * 5});
            server.stop();
        }
        test_support::expect_true(Clock::now() - begin < 5s, "nobody is left waiting");
        for (const CallResult& result : results) {
            test_support::expect_true(result.status == CallStatus::Closed || result.status == CallStatus::NotFound,
                "a call to a closing window ends as closed or not found");
        }
    }
}

auto measure_round_trips() -> void {
    auto server = LocalServer {};
    test_support::expect_eq(server.start(echo()), std::string {}, "the server starts");
    auto times = std::vector<std::chrono::microseconds> {};
    for (auto round = 0; round < 500; ++round) {
        const Clock::time_point begin = Clock::now();
        test_support::expect_true(call(server.address(), "ping", 5s).ok(), "a ping comes back");
        times.push_back(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - begin));
    }
    std::ranges::sort(times);
    std::cout << std::format("round trip: median {} us, 99th of 100 {} us\n",
        times[times.size() / 2].count(),
        times[times.size() * 99 / 100].count());
}

} // namespace

auto main() -> int {
    try {
        test_request_and_reply();
        test_many_callers();
        test_leaving();
        test_closing_race();
        measure_round_trips();
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
