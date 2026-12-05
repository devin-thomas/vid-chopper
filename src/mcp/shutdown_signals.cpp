#include "mcp/shutdown_signals.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#else
#include <csignal>
#include <pthread.h>
#include <unistd.h>
#endif

#include <cstdlib>
#include <exception>
#include <thread>
#include <utility>

namespace vidchopper::mcp {

namespace {

std::function<void()> shutdown_callback;

} // namespace

#ifdef _WIN32

namespace {

BOOL WINAPI handle_console_event(const DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT && event != CTRL_CLOSE_EVENT && event != CTRL_LOGOFF_EVENT
        && event != CTRL_SHUTDOWN_EVENT) {
        return FALSE;
    }
    if (shutdown_callback) {
        shutdown_callback();
    }
    ExitProcess(1);
}

} // namespace

auto watch_for_shutdown_signals(std::function<void()> on_shutdown) -> bool {
    shutdown_callback = std::move(on_shutdown);
    return SetConsoleCtrlHandler(handle_console_event, TRUE) != FALSE;
}

#else

auto watch_for_shutdown_signals(std::function<void()> on_shutdown) -> bool {
    auto signals = sigset_t {};
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGHUP);
    if (pthread_sigmask(SIG_BLOCK, &signals, nullptr) != 0) {
        return false;
    }
    shutdown_callback = std::move(on_shutdown);
    try {
        std::thread {[signals]() -> void {
            auto received = 0;
            if (sigwait(&signals, &received) != 0) {
                return;
            }
            if (shutdown_callback) {
                shutdown_callback();
            }
            _exit(128 + received);
        }}.detach();
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

#endif

} // namespace vidchopper::mcp
