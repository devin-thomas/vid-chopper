#pragma once

#include "acquisition_test_support.hpp"
#include "qt/services/mcp_setup_controller.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>

#include <atomic>
#include <functional>
#include <memory>
#include <string>

// The fake machine of the acquisition tests, plus a server that can be told to hang during its check, so a test
// can cancel an operation while a child process is running.
namespace setup_test {

using namespace vidchopper;
using acq_test::World;

class Fixture final {
public:
    World world;
    // While set, the MCP server's check (it is started with a standard input file) waits for a stop request.
    std::shared_ptr<std::atomic_bool> hang_server {std::make_shared<std::atomic_bool>(false)};
    // Set when the server check is running.
    std::shared_ptr<std::atomic_bool> server_started {std::make_shared<std::atomic_bool>(false)};

    [[nodiscard]] auto executor() const -> ProcessExecutor {
        const ProcessExecutor inner = world.executor();
        const auto hang = hang_server;
        const auto started = server_started;
        return [inner, hang, started](const ProcessRequest& request) -> ProcessResult {
            // The fake machine is a Mac; on Windows a program name may still carry ".exe".
            const std::string program = path_to_utf8(request.executable.filename());
            const bool is_server = program == "VidChopperMCP" || program == "VidChopperMCP.exe";
            if (*hang && is_server && !request.standard_input_file.empty()) {
                *started = true;
                while (!request.stop_token.stop_requested()) {
                    QThread::msleep(2);
                }
                return ProcessResult {.state = ProcessExitState::Cancelled};
            }
            return inner(request);
        };
    }

    [[nodiscard]] auto discovery() const -> DiscoveryEnvironment {
        auto environment = world.discovery_environment();
        environment.executor = executor();
        return environment;
    }

    [[nodiscard]] auto clients() const -> ClientEnvironment {
        auto environment = world.client_environment();
        environment.executor = executor();
        return environment;
    }
};

inline auto wait_until(const std::function<bool()>& predicate, const int timeout_ms = 15000) -> bool {
    auto timer = QElapsedTimer {};
    timer.start();
    while (!predicate() && timer.elapsed() < timeout_ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    return predicate();
}

inline auto wait_until_idle(const McpSetupController& controller) -> bool {
    return wait_until([&controller]() -> bool { return !controller.busy(); });
}

} // namespace setup_test
