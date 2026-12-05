#pragma once

#include <functional>

namespace vidchopper::mcp {

// Arranges for a termination request (SIGINT, SIGTERM and SIGHUP on POSIX; Ctrl+C, Ctrl+Break and console close on
// Windows) to run `on_shutdown` once, then end the process. The callback runs on its own thread, so it may take
// time and may block, which a signal handler may not: it is where the server cancels its runs and waits for ffmpeg
// to be reaped.
//
// On POSIX this blocks the three signals in the calling thread, so call it from main before any other thread is
// started: every thread started later inherits the mask, and only the watcher thread receives the signals.
// Returns false when the watcher could not be set up.
[[nodiscard]] auto watch_for_shutdown_signals(std::function<void()> on_shutdown) -> bool;

} // namespace vidchopper::mcp
