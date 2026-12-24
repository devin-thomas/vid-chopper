#include "services/child_containment.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

namespace {

struct ContainmentState {
    std::mutex mutex;
    bool installed {false};
    ContainmentStatus status;
};

[[nodiscard]] auto containment_state() -> ContainmentState& {
    static ContainmentState state;
    return state;
}

#ifdef _WIN32

// The job handle lives as long as the process. It is deliberately never closed: closing it (which the kernel does
// when the process ends, however it ends) is what kills the children.
auto install_job_object() -> ContainmentStatus {
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job == nullptr) {
        return ContainmentStatus {.detail = std::format("CreateJobObject failed (Windows error {}).", GetLastError())};
    }
    auto limits = JOBOBJECT_EXTENDED_LIMIT_INFORMATION {};
    limits.BasicLimitInformation.LimitFlags =
        // The desktop app may leave the job: the person keeps working in it after the agent has gone. FFmpeg never asks
        // to.
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) == FALSE) {
        const DWORD code = GetLastError();
        CloseHandle(job);
        return ContainmentStatus {
            .detail = std::format("SetInformationJobObject(KILL_ON_JOB_CLOSE) failed (Windows error {}).", code)};
    }
    if (AssignProcessToJobObject(job, GetCurrentProcess()) == FALSE) {
        const DWORD code = GetLastError();
        CloseHandle(job);
        return ContainmentStatus {
            .detail = std::format("AssignProcessToJobObject failed (Windows error {}); this process may already "
                                  "belong to a job that does not allow nesting.",
                code)};
    }
    return ContainmentStatus {
        .method = ContainmentMethod::JobObject,
        .covers_forced_exit = true,
        .detail = "The server runs in a job object that kills FFmpeg and FFprobe when the server ends.",
    };
}

#else

enum class GuardianOperation : std::int32_t {
    Watch = 1,
    Release = 2,
};

// Fixed size and well under PIPE_BUF, so each write reaches the guardian whole even from several threads.
struct GuardianMessage {
    std::int32_t operation {0};
    std::int32_t reserved {0};
    std::int64_t group {0};
};
static_assert(sizeof(GuardianMessage) == 16);

std::atomic<int> guardian_pipe {-1};

[[nodiscard]] auto read_exactly(const int descriptor, void* const buffer, const size_t size) -> bool {
    auto done = size_t {0};
    while (done < size) {
        const ssize_t count = ::read(descriptor, static_cast<char*>(buffer) + done, size - done);
        if (count > 0) {
            done += static_cast<size_t>(count);
        } else if (count < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

[[nodiscard]] auto write_message(const int descriptor, const GuardianMessage& message) noexcept -> bool {
    auto done = size_t {0};
    while (done < sizeof(message)) {
        const ssize_t count =
            ::write(descriptor, reinterpret_cast<const char*>(&message) + done, sizeof(message) - done);
        if (count > 0) {
            done += static_cast<size_t>(count);
        } else if (count < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

// The guardian process. It runs only plain system calls and a vector of group ids.
[[noreturn]] auto run_guardian(const int command_pipe) -> void {
    // A session of its own: a signal aimed at the server's process group must not reach the guardian, which has to
    // outlive the server to do its job. It also has no controlling terminal.
    static_cast<void>(::setsid());
    static_cast<void>(::signal(SIGINT, SIG_IGN));
    static_cast<void>(::signal(SIGHUP, SIG_IGN));
    static_cast<void>(::signal(SIGPIPE, SIG_IGN));

    // Hold nothing of the server's: not the protocol pipes (a client waits for their end of file), not a lock file.
    const int null_device = ::open("/dev/null", O_RDWR);
    if (null_device >= 0) {
        static_cast<void>(::dup2(null_device, STDIN_FILENO));
        static_cast<void>(::dup2(null_device, STDOUT_FILENO));
        static_cast<void>(::dup2(null_device, STDERR_FILENO));
    }
    const long limit = (std::min)(::sysconf(_SC_OPEN_MAX), 4096L);
    for (int descriptor = 3; descriptor < limit; ++descriptor) {
        if (descriptor != command_pipe) {
            static_cast<void>(::close(descriptor));
        }
    }

    auto groups = std::vector<std::int64_t> {};
    auto message = GuardianMessage {};
    while (read_exactly(command_pipe, &message, sizeof(message))) {
        const auto operation = static_cast<GuardianOperation>(message.operation);
        if (operation == GuardianOperation::Watch) {
            groups.push_back(message.group);
        } else if (operation == GuardianOperation::Release) {
            std::erase(groups, message.group);
        }
    }

    // End of file: the server is gone.
    for (const std::int64_t group : groups) {
        if (group > 1) {
            static_cast<void>(::kill(-static_cast<pid_t>(group), SIGKILL));
        }
    }
    _exit(0);
}

auto install_guardian() -> ContainmentStatus {
    auto descriptors = std::array<int, 2> {};
    if (::pipe(descriptors.data()) != 0) {
        return ContainmentStatus {.detail = std::format("Could not create the guardian pipe (errno {}).", errno)};
    }
    for (const int descriptor : descriptors) {
        const int flags = ::fcntl(descriptor, F_GETFD, 0);
        if (flags < 0 || ::fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC) != 0) {
            const int error = errno;
            static_cast<void>(::close(descriptors[0]));
            static_cast<void>(::close(descriptors[1]));
            return ContainmentStatus {
                .detail = std::format("Could not configure the guardian pipe (errno {}).", error)};
        }
    }

    const pid_t guardian = ::fork();
    if (guardian < 0) {
        const int error = errno;
        static_cast<void>(::close(descriptors[0]));
        static_cast<void>(::close(descriptors[1]));
        return ContainmentStatus {.detail = std::format("Could not fork the guardian (errno {}).", error)};
    }
    if (guardian == 0) {
        static_cast<void>(::close(descriptors[1]));
        run_guardian(descriptors[0]);
    }

    static_cast<void>(::close(descriptors[0]));
    // A write to a guardian that died must fail with an error, not end the server with SIGPIPE.
    static_cast<void>(::signal(SIGPIPE, SIG_IGN));
    guardian_pipe.store(descriptors[1]);
    return ContainmentStatus {
        .method = ContainmentMethod::GuardianProcess,
        .covers_forced_exit = true,
        .detail = "A guardian process kills FFmpeg and FFprobe if the server is killed.",
    };
}

#endif

} // namespace

auto containment_method_name(const ContainmentMethod method) noexcept -> std::string_view {
    switch (method) {
    case ContainmentMethod::None:
        return "none";
    case ContainmentMethod::JobObject:
        return "job_object";
    case ContainmentMethod::GuardianProcess:
        return "guardian_process";
    }
    return "none";
}

auto install_child_containment() -> ContainmentStatus {
    ContainmentState& state = containment_state();
    const std::lock_guard<std::mutex> lock {state.mutex};
    if (state.installed) {
        return state.status;
    }
    state.installed = true;
#ifdef _WIN32
    state.status = install_job_object();
#else
    state.status = install_guardian();
#endif
    return state.status;
}

auto child_containment_status() -> ContainmentStatus {
    ContainmentState& state = containment_state();
    const std::lock_guard<std::mutex> lock {state.mutex};
    return state.status;
}

#ifdef _WIN32

auto containment_requires_registration() noexcept -> bool {
    return false;
}

auto contain_process_group(const i64) noexcept -> bool {
    return true;
}

auto release_process_group(const i64) noexcept -> void {
}

#else

auto containment_requires_registration() noexcept -> bool {
    return guardian_pipe.load() >= 0;
}

auto contain_process_group(const i64 group) noexcept -> bool {
    const int descriptor = guardian_pipe.load();
    if (descriptor < 0) {
        return false;
    }
    return write_message(
        descriptor, GuardianMessage {.operation = static_cast<std::int32_t>(GuardianOperation::Watch), .group = group});
}

auto release_process_group(const i64 group) noexcept -> void {
    const int descriptor = guardian_pipe.load();
    if (descriptor >= 0) {
        static_cast<void>(write_message(descriptor,
            GuardianMessage {.operation = static_cast<std::int32_t>(GuardianOperation::Release), .group = group}));
    }
}

#endif

} // namespace vidchopper
