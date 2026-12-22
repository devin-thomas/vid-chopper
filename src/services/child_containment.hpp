#pragma once

#include "core/types.hpp"

#include <string>

namespace vidchopper {

// Keeps the child processes (FFmpeg and FFprobe) of the MCP server and the command line from outliving them. "The
// server" below is whichever of the two installed it.
//
// A normal shutdown cancels every run, and process_runner then terminates and reaps each child's process group.
// This module covers the other ending: the server is killed (SIGKILL, a crash, a client that force-terminates it, or
// Ctrl+C on the command line) and cannot clean up.
//
//   Windows  the server joins a job object that kills every process in it when the last handle closes. Children
//            inherit the job, so the kernel ends them when the server's handle goes away, however it went away.
//   POSIX    there is no kill-on-parent-death primitive that works on macOS (Linux's PR_SET_PDEATHSIG does not),
//            so a small guardian process, forked before the server starts any thread, keeps the read end of a pipe
//            whose write end only the server holds. When the server dies, the pipe reports end of file and the
//            guardian sends SIGKILL to every process group registered with it. A child does not exec until its
//            group is registered, so there is no window in which it could escape.
//
// Nothing here is active unless install_child_containment() is called, so the GUI is unaffected.

enum class ContainmentMethod : u8 {
    None = 0,
    JobObject = 1,
    GuardianProcess = 2,
};

struct ContainmentStatus {
    ContainmentMethod method {ContainmentMethod::None};
    // True when children are killed even if this process dies without running any cleanup.
    bool covers_forced_exit {false};
    // Why containment is not active, or how it works.
    std::string detail;
};

[[nodiscard]] auto containment_method_name(ContainmentMethod method) noexcept -> std::string_view;

// Activates containment for this process. Call once, early in main, before the process starts any thread (the
// POSIX guardian is forked here). Later calls return the first call's status.
[[nodiscard]] auto install_child_containment() -> ContainmentStatus;

[[nodiscard]] auto child_containment_status() -> ContainmentStatus;

// POSIX: whether children must wait for registration before they exec. Always false on Windows, where the job
// object needs no registration.
[[nodiscard]] auto containment_requires_registration() noexcept -> bool;

// POSIX: tell the guardian to kill this process group if the server dies, and to stop watching it. `group` is the
// process id of a group leader. Both return false when the guardian cannot be reached; the caller then reports the
// child as uncontained instead of pretending. No-ops on Windows.
[[nodiscard]] auto contain_process_group(i64 group) noexcept -> bool;
auto release_process_group(i64 group) noexcept -> void;

} // namespace vidchopper
