#include "live/local_channel.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <format>
#include <list>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Windows headers must follow windows.h.
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace vidchopper::live {

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto chunk_bytes = size_t {64 * 1024};
// How often a waiting call looks at its stop token. A reply ends the wait at once.
constexpr auto cancellation_interval = 50ms;

[[nodiscard]] auto parse_process_id(const std::string_view text) -> std::optional<u64> {
    auto value = u64 {0};
    const char* const last = text.data() + text.size();
    const auto [end, code] = std::from_chars(text.data(), last, value);
    return code == std::errc {} && end == last && value > 0 ? std::optional<u64> {value} : std::nullopt;
}

[[nodiscard]] auto next_wait(const Clock::time_point deadline) -> std::chrono::milliseconds {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
    return std::clamp(left, std::chrono::milliseconds {0}, std::chrono::milliseconds {cancellation_interval});
}

} // namespace

#ifdef _WIN32

namespace {

class Handle final {
public:
    Handle() = default;
    explicit Handle(const HANDLE value) noexcept
        : value_ {value == INVALID_HANDLE_VALUE ? nullptr : value} {
    }
    Handle(const Handle&) = delete;
    auto operator=(const Handle&) -> Handle& = delete;
    Handle(Handle&& other) noexcept
        : value_ {std::exchange(other.value_, nullptr)} {
    }
    auto operator=(Handle&& other) noexcept -> Handle& {
        std::swap(value_, other.value_);
        return *this;
    }
    ~Handle() {
        if (value_ != nullptr) {
            CloseHandle(value_);
        }
    }

    [[nodiscard]] auto get() const noexcept -> HANDLE {
        return value_;
    }
    [[nodiscard]] auto valid() const noexcept -> bool {
        return value_ != nullptr;
    }

private:
    HANDLE value_ {nullptr};
};

struct LocalMemory final {
    LocalMemory() = default;
    LocalMemory(const LocalMemory&) = delete;
    auto operator=(const LocalMemory&) -> LocalMemory& = delete;
    LocalMemory(LocalMemory&&) = delete;
    auto operator=(LocalMemory&&) -> LocalMemory& = delete;
    ~LocalMemory() {
        LocalFree(pointer);
    }
    HLOCAL pointer {nullptr};
};

[[nodiscard]] auto new_event() -> Handle {
    return Handle {CreateEventW(nullptr, TRUE, FALSE, nullptr)};
}

[[nodiscard]] auto wide_ascii(const std::string_view text) -> std::wstring {
    return std::wstring {text.begin(), text.end()};
}

// The account this process runs as, as text such as S-1-5-21-...
[[nodiscard]] auto user_sid() -> std::string {
    auto token_value = HANDLE {nullptr};
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token_value) == 0) {
        return {};
    }
    const auto token = Handle {token_value};
    auto size = DWORD {0};
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    auto buffer = std::vector<std::byte>(size);
    if (size == 0 || GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size) == 0) {
        return {};
    }
    auto* const user = reinterpret_cast<TOKEN_USER*>(buffer.data());
    auto text = LPSTR {nullptr};
    if (ConvertSidToStringSidA(user->User.Sid, &text) == 0) {
        return {};
    }
    auto result = std::string {text};
    LocalFree(text);
    return result;
}

constexpr auto pipe_folder = std::string_view {R"(\\.\pipe\)"};

[[nodiscard]] auto pipe_prefix() -> std::string {
    return std::format("vidchopper-live-{}-", user_sid());
}

// Every handle here is opened for overlapped work: a plain one cannot write while a read on it waits.
class Transfer final {
public:
    Transfer()
        : event_ {new_event()} {
        overlapped_.hEvent = event_.get();
    }
    [[nodiscard]] auto event() const -> HANDLE {
        return event_.get();
    }
    // False when the other side is gone.
    [[nodiscard]] auto read(const HANDLE pipe, char* const buffer, const size_t capacity) -> bool {
        ResetEvent(event_.get());
        const BOOL done = ReadFile(pipe, buffer, static_cast<DWORD>(capacity), nullptr, &overlapped_);
        return done != 0 || GetLastError() == ERROR_IO_PENDING;
    }
    [[nodiscard]] auto write(const HANDLE pipe, const std::string_view bytes) -> bool {
        ResetEvent(event_.get());
        const BOOL done = WriteFile(pipe, bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &overlapped_);
        return done != 0 || GetLastError() == ERROR_IO_PENDING;
    }
    // The bytes moved, or 0 when the other side is gone.
    [[nodiscard]] auto finish(const HANDLE pipe) -> size_t {
        auto moved = DWORD {0};
        return GetOverlappedResult(pipe, &overlapped_, &moved, TRUE) == 0 ? 0 : static_cast<size_t>(moved);
    }
    // The buffer of a transfer that was started may not go away before this returns.
    auto cancel(const HANDLE pipe) -> void {
        if (CancelIoEx(pipe, &overlapped_) != 0 || GetLastError() != ERROR_NOT_FOUND) {
            static_cast<void>(finish(pipe));
        }
    }
    [[nodiscard]] auto overlapped() -> OVERLAPPED* {
        return &overlapped_;
    }

private:
    Handle event_;
    OVERLAPPED overlapped_ {};
};

[[nodiscard]] auto write_all(const HANDLE pipe, std::string_view bytes, const HANDLE stop) -> bool {
    auto transfer = Transfer {};
    while (!bytes.empty()) {
        const std::string_view part = bytes.substr(0, chunk_bytes);
        if (!transfer.write(pipe, part)) {
            return false;
        }
        const auto handles = std::array {transfer.event(), stop};
        const DWORD count = stop == nullptr ? 1 : 2;
        if (WaitForMultipleObjects(count, handles.data(), FALSE, INFINITE) != WAIT_OBJECT_0) {
            transfer.cancel(pipe);
            return false;
        }
        const size_t moved = transfer.finish(pipe);
        if (moved == 0) {
            return false;
        }
        bytes.remove_prefix(moved);
    }
    return true;
}

} // namespace

struct Reply::State {
    std::mutex mutex;
    std::optional<std::string> line;
    bool caller_left {false};
    Handle ready {new_event()};

    auto announce() -> void {
        SetEvent(ready.get());
    }
};

struct LocalServer::Implementation {
    struct Client {
        std::thread thread;
        std::atomic<bool> finished {false};
    };

    ServerHandlers handlers;
    std::string address;
    Handle stopping {new_event()};
    std::thread listener;
    std::list<Client> clients;
    u64 last_connection {0};
    LocalMemory descriptor;

    [[nodiscard]] auto create_pipe(const bool first) -> Handle {
        auto attributes = SECURITY_ATTRIBUTES {
            .nLength = sizeof(SECURITY_ATTRIBUTES),
            .lpSecurityDescriptor = descriptor.pointer,
            .bInheritHandle = FALSE,
        };
        const DWORD first_flag = first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0;
        return Handle {CreateNamedPipeW(wide_ascii(address).c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | first_flag,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES,
            static_cast<DWORD>(chunk_bytes),
            static_cast<DWORD>(chunk_bytes),
            0,
            &attributes)};
    }

    auto serve(const Handle& pipe, const u64 connection) -> void {
        auto transfer = Transfer {};
        auto buffer = std::vector<char>(chunk_bytes);
        auto line = std::string {};
        auto complete = false;
        while (!complete) {
            if (!transfer.read(pipe.get(), buffer.data(), buffer.size())) {
                return;
            }
            const auto handles = std::array {transfer.event(), stopping.get()};
            if (WaitForMultipleObjects(2, handles.data(), FALSE, INFINITE) != WAIT_OBJECT_0) {
                transfer.cancel(pipe.get());
                return;
            }
            const size_t count = transfer.finish(pipe.get());
            if (count == 0 || line.size() + count > maximum_line_bytes) {
                return;
            }
            line.append(buffer.data(), count);
            if (const size_t end = line.find('\n', line.size() - count); end != std::string::npos) {
                line.resize(end);
                complete = true;
            }
        }

        const auto state = std::make_shared<Reply::State>();
        handlers.request(connection, std::move(line), Reply {state});

        // The next read only ends when the caller closes the connection.
        const bool watching = transfer.read(pipe.get(), buffer.data(), buffer.size());
        const auto handles = std::array {state->ready.get(), stopping.get(), transfer.event()};
        const DWORD woken = watching ? WaitForMultipleObjects(3, handles.data(), FALSE, INFINITE) : WAIT_OBJECT_0 + 2;
        auto answer = std::optional<std::string> {};
        {
            const auto lock = std::scoped_lock {state->mutex};
            answer = state->line;
            state->caller_left = !answer.has_value();
        }
        if (answer.has_value()) {
            // The caller closes first, so a reply is never cut off by the end of the pipe.
            if (write_all(pipe.get(), *answer + "\n", stopping.get()) && watching) {
                const auto closing = std::array {transfer.event(), stopping.get()};
                WaitForMultipleObjects(2, closing.data(), FALSE, 5000);
            }
        } else if (woken == WAIT_OBJECT_0 + 2) {
            handlers.caller_left(connection);
        }
        if (watching) {
            transfer.cancel(pipe.get());
        }
        DisconnectNamedPipe(pipe.get());
    }

    auto collect_finished() -> void {
        std::erase_if(clients, [](Client& client) -> bool {
            if (!client.finished.load()) {
                return false;
            }
            client.thread.join();
            return true;
        });
    }

    auto listen(Handle pipe) -> void {
        while (pipe.valid()) {
            auto transfer = Transfer {};
            const BOOL connected = ConnectNamedPipe(pipe.get(), transfer.overlapped());
            const DWORD error = connected != 0 ? ERROR_PIPE_CONNECTED : GetLastError();
            if (error == ERROR_IO_PENDING) {
                const auto handles = std::array {transfer.event(), stopping.get()};
                if (WaitForMultipleObjects(2, handles.data(), FALSE, INFINITE) != WAIT_OBJECT_0) {
                    transfer.cancel(pipe.get());
                    return;
                }
            } else if (error != ERROR_PIPE_CONNECTED) {
                // The caller came and went. Take the next one.
                DisconnectNamedPipe(pipe.get());
                if (WaitForSingleObject(stopping.get(), 1) == WAIT_OBJECT_0) {
                    return;
                }
                continue;
            }
            // The next instance exists before this one is served, so a caller always finds one.
            Handle next = create_pipe(false);
            collect_finished();
            if (clients.size() < maximum_connections) {
                Client& client = clients.emplace_back();
                client.thread = std::thread {
                    [this, &client, connection = ++last_connection, served = std::move(pipe)]() -> void {
                        serve(served, connection);
                        client.finished.store(true);
                    }};
            }
            pipe = std::move(next);
        }
    }
};

auto list_endpoints() -> std::vector<Endpoint> {
    const std::string prefix = pipe_prefix();
    auto result = std::vector<Endpoint> {};
    auto found = WIN32_FIND_DATAW {};
    const HANDLE search = FindFirstFileW(LR"(\\.\pipe\*)", &found);
    if (search == INVALID_HANDLE_VALUE) {
        return result;
    }
    do {
        auto name = std::string {};
        for (const wchar_t* letter = found.cFileName; *letter != L'\0'; ++letter) {
            name.push_back(*letter < 128 ? static_cast<char>(*letter) : '?');
        }
        if (!name.starts_with(prefix)) {
            continue;
        }
        if (const std::optional<u64> process = parse_process_id(std::string_view {name}.substr(prefix.size()));
            process.has_value()) {
            result.push_back(Endpoint {.address = std::string {pipe_folder} + name, .process_id = *process});
        }
    } while (FindNextFileW(search, &found) != 0);
    FindClose(search);
    std::ranges::sort(result, {}, &Endpoint::process_id);
    const auto repeated = std::ranges::unique(result);
    result.erase(repeated.begin(), repeated.end());
    return result;
}

auto LocalServer::start(ServerHandlers handlers) -> std::string {
    const std::string user = user_sid();
    if (user.empty()) {
        return "Windows did not say which user this is.";
    }
    implementation_->handlers = std::move(handlers);
    implementation_->address = std::string {pipe_folder} + pipe_prefix() + std::to_string(GetCurrentProcessId());
    // This user owns the pipe and is the only one who may open it.
    const std::wstring rules = wide_ascii(std::format("O:{0}D:P(A;;GA;;;{0})", user));
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            rules.c_str(), SDDL_REVISION_1, &implementation_->descriptor.pointer, nullptr)
        == 0) {
        return std::format("Windows refused the access rules (error {}).", GetLastError());
    }
    Handle first = implementation_->create_pipe(true);
    if (!first.valid()) {
        return std::format("The connection for agents could not be opened (error {}).", GetLastError());
    }
    implementation_->listener = std::thread {
        [server = implementation_.get(), pipe = std::move(first)]() mutable -> void { server->listen(std::move(pipe)); }};
    return {};
}

auto LocalServer::stop() -> void {
    if (!implementation_->listener.joinable()) {
        return;
    }
    SetEvent(implementation_->stopping.get());
    implementation_->listener.join();
    for (Implementation::Client& client : implementation_->clients) {
        client.thread.join();
    }
    implementation_->clients.clear();
}

namespace {

[[nodiscard]] auto belongs_to_this_user(const HANDLE pipe) -> bool {
    auto owner = PSID {nullptr};
    auto descriptor = LocalMemory {};
    if (GetSecurityInfo(pipe,
            SE_KERNEL_OBJECT,
            OWNER_SECURITY_INFORMATION,
            &owner,
            nullptr,
            nullptr,
            nullptr,
            &descriptor.pointer)
        != ERROR_SUCCESS) {
        return false;
    }
    auto text = LPSTR {nullptr};
    if (ConvertSidToStringSidA(owner, &text) == 0) {
        return false;
    }
    const bool same = user_sid() == text;
    LocalFree(text);
    return same;
}

} // namespace

auto call(const std::string& address,
    const std::string_view line,
    const std::chrono::milliseconds timeout,
    const std::stop_token stop_token) -> CallResult {
    const Clock::time_point deadline = Clock::now() + timeout;
    const std::wstring name = wide_ascii(address);
    auto pipe = Handle {};
    while (!pipe.valid()) {
        // The window may learn who calls, and may not act as the caller.
        pipe = Handle {CreateFileW(name.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
            nullptr)};
        if (pipe.valid()) {
            break;
        }
        const DWORD error = GetLastError();
        if (error == ERROR_ACCESS_DENIED) {
            return CallResult {.status = CallStatus::Untrusted};
        }
        if (error != ERROR_PIPE_BUSY) {
            return CallResult {.status = CallStatus::NotFound};
        }
        if (stop_token.stop_requested() || Clock::now() >= deadline) {
            return CallResult {.status = stop_token.stop_requested() ? CallStatus::Cancelled : CallStatus::TimedOut};
        }
        WaitNamedPipeW(name.c_str(), static_cast<DWORD>(cancellation_interval.count()));
    }
    if (!belongs_to_this_user(pipe.get())) {
        return CallResult {.status = CallStatus::Untrusted};
    }
    if (!write_all(pipe.get(), std::string {line} + "\n", nullptr)) {
        return CallResult {.status = CallStatus::Closed};
    }

    auto transfer = Transfer {};
    auto buffer = std::vector<char>(chunk_bytes);
    auto received = std::string {};
    while (true) {
        if (!transfer.read(pipe.get(), buffer.data(), buffer.size())) {
            return CallResult {.status = CallStatus::Closed};
        }
        while (WaitForSingleObject(transfer.event(), static_cast<DWORD>(next_wait(deadline).count())) != WAIT_OBJECT_0) {
            const bool cancelled = stop_token.stop_requested();
            if (cancelled || Clock::now() >= deadline) {
                transfer.cancel(pipe.get());
                return CallResult {.status = cancelled ? CallStatus::Cancelled : CallStatus::TimedOut};
            }
        }
        const size_t count = transfer.finish(pipe.get());
        if (count == 0 || received.size() + count > maximum_line_bytes) {
            return CallResult {.status = CallStatus::Closed};
        }
        received.append(buffer.data(), count);
        if (const size_t end = received.find('\n', received.size() - count); end != std::string::npos) {
            received.resize(end);
            return CallResult {.status = CallStatus::Ok, .line = std::move(received)};
        }
    }
}

#else // POSIX

namespace {

class Descriptor final {
public:
    Descriptor() = default;
    explicit Descriptor(const int value) noexcept
        : value_ {value} {
    }
    Descriptor(const Descriptor&) = delete;
    auto operator=(const Descriptor&) -> Descriptor& = delete;
    Descriptor(Descriptor&& other) noexcept
        : value_ {std::exchange(other.value_, -1)} {
    }
    auto operator=(Descriptor&& other) noexcept -> Descriptor& {
        std::swap(value_, other.value_);
        return *this;
    }
    ~Descriptor() {
        if (value_ >= 0) {
            ::close(value_);
        }
    }

    [[nodiscard]] auto get() const noexcept -> int {
        return value_;
    }
    [[nodiscard]] auto valid() const noexcept -> bool {
        return value_ >= 0;
    }

private:
    int value_ {-1};
};

// FFmpeg must not inherit a connection, or it would stay open after the window closed it.
auto prepare(const int descriptor) -> void {
    ::fcntl(descriptor, F_SETFD, FD_CLOEXEC);
    ::fcntl(descriptor, F_SETFL, ::fcntl(descriptor, F_GETFL) | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
    const auto on = int {1};
    ::setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
}

#ifdef MSG_NOSIGNAL
constexpr auto send_flags = int {MSG_NOSIGNAL};
#else
constexpr auto send_flags = int {0};
#endif

// Wakes a thread that waits in poll().
class Signal final {
public:
    Signal() {
        auto ends = std::array<int, 2> {-1, -1};
        if (::pipe(ends.data()) == 0) {
            reader_ = Descriptor {ends[0]};
            writer_ = Descriptor {ends[1]};
            prepare(ends[0]);
            prepare(ends[1]);
        }
    }
    auto raise() const -> void {
        const auto byte = char {1};
        static_cast<void>(!::write(writer_.get(), &byte, 1));
    }
    [[nodiscard]] auto descriptor() const -> int {
        return reader_.get();
    }

private:
    Descriptor reader_;
    Descriptor writer_;
};

[[nodiscard]] auto would_block() -> bool {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

// A folder only this user can enter, at a place that does not depend on the environment: an agent may start its
// programs with an empty one.
[[nodiscard]] auto private_folder(const std::string& path, const bool create) -> bool {
    if (create && ::mkdir(path.c_str(), S_IRWXU) != 0 && errno != EEXIST) {
        return false;
    }
    struct ::stat information {};
    if (::lstat(path.c_str(), &information) != 0) {
        return false;
    }
    return S_ISDIR(information.st_mode) && information.st_uid == ::geteuid()
        && (information.st_mode & (S_IRWXG | S_IRWXO)) == 0;
}

[[nodiscard]] auto socket_folder(const bool create) -> std::string {
#ifdef __APPLE__
    auto buffer = std::array<char, 512> {};
    const size_t length = ::confstr(_CS_DARWIN_USER_TEMP_DIR, buffer.data(), buffer.size());
    if (length > 0 && length <= buffer.size()) {
        std::string folder = std::string {buffer.data()} + "vidchopper";
        if (private_folder(folder, create)) {
            return folder;
        }
    }
#else
    if (const std::string runtime = std::format("/run/user/{}", ::geteuid()); private_folder(runtime, false)) {
        std::string folder = runtime + "/vidchopper";
        if (private_folder(folder, create)) {
            return folder;
        }
    }
#endif
    std::string folder = std::format("/tmp/vidchopper-{}", ::geteuid());
    return private_folder(folder, create) ? folder : std::string {};
}

constexpr auto socket_suffix = std::string_view {".sock"};

[[nodiscard]] auto process_is_gone(const u64 process) -> bool {
    return ::kill(static_cast<pid_t>(process), 0) != 0 && errno == ESRCH;
}

[[nodiscard]] auto socket_address(const std::string& path) -> std::optional<sockaddr_un> {
    auto address = sockaddr_un {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) {
        return std::nullopt;
    }
    std::memcpy(static_cast<char*>(address.sun_path), path.c_str(), path.size() + 1);
    return address;
}

[[nodiscard]] auto as_generic(const sockaddr_un& address) -> const sockaddr* {
    return reinterpret_cast<const sockaddr*>(&address);
}

// Waits until `descriptor` is ready for `events`, or until `stop` is raised (then false).
[[nodiscard]] auto wait_ready(const int descriptor, const short events, const int stop) -> bool {
    while (true) {
        auto entries = std::array {pollfd {.fd = descriptor, .events = events, .revents = 0},
            pollfd {.fd = stop, .events = POLLIN, .revents = 0}};
        const int ready = ::poll(entries.data(), entries.size(), -1);
        if (ready < 0 && errno != EINTR) {
            return false;
        }
        if (entries[1].revents != 0) {
            return false;
        }
        if (entries[0].revents != 0) {
            return true;
        }
    }
}

} // namespace

struct Reply::State {
    std::mutex mutex;
    std::optional<std::string> line;
    bool caller_left {false};
    Signal ready;

    auto announce() -> void {
        ready.raise();
    }
};

struct LocalServer::Implementation {
    struct Client {
        std::thread thread;
        std::atomic<bool> finished {false};
    };

    ServerHandlers handlers;
    std::string address;
    Signal stopping;
    std::thread listener;
    std::list<Client> clients;
    Descriptor socket;
    u64 last_connection {0};

    auto serve(const Descriptor& peer, const u64 connection) -> void {
        auto buffer = std::vector<char>(chunk_bytes);
        auto line = std::string {};
        auto complete = false;
        while (!complete) {
            if (!wait_ready(peer.get(), POLLIN, stopping.descriptor())) {
                return;
            }
            const ssize_t count = ::recv(peer.get(), buffer.data(), buffer.size(), 0);
            if (count < 0 && would_block()) {
                continue;
            }
            const auto received = static_cast<size_t>((std::max)(count, ssize_t {0}));
            if (received == 0 || line.size() + received > maximum_line_bytes) {
                return;
            }
            line.append(buffer.data(), received);
            if (const size_t end = line.find('\n', line.size() - received); end != std::string::npos) {
                line.resize(end);
                complete = true;
            }
        }

        const auto state = std::make_shared<Reply::State>();
        handlers.request(connection, std::move(line), Reply {state});

        auto left = false;
        while (true) {
            auto entries = std::array {pollfd {.fd = state->ready.descriptor(), .events = POLLIN, .revents = 0},
                pollfd {.fd = stopping.descriptor(), .events = POLLIN, .revents = 0},
                pollfd {.fd = peer.get(), .events = POLLIN, .revents = 0}};
            if (::poll(entries.data(), entries.size(), -1) < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (entries[0].revents != 0 || entries[1].revents != 0) {
                break;
            }
            // A caller sends nothing after its request, so this is the end of the connection.
            const ssize_t count = ::recv(peer.get(), buffer.data(), buffer.size(), 0);
            if (count == 0 || (count < 0 && !would_block())) {
                left = true;
                break;
            }
        }
        auto answer = std::optional<std::string> {};
        {
            const auto lock = std::scoped_lock {state->mutex};
            answer = state->line;
            state->caller_left = !answer.has_value();
        }
        if (!answer.has_value()) {
            if (left) {
                handlers.caller_left(connection);
            }
            return;
        }
        const std::string bytes = *answer + "\n";
        auto rest = std::string_view {bytes};
        while (!rest.empty() && wait_ready(peer.get(), POLLOUT, stopping.descriptor())) {
            const ssize_t count = ::send(peer.get(), rest.data(), rest.size(), send_flags);
            if (count < 0 && !would_block()) {
                return;
            }
            rest.remove_prefix(static_cast<size_t>((std::max)(count, ssize_t {0})));
        }
    }

    auto collect_finished() -> void {
        for (auto client = clients.begin(); client != clients.end();) {
            if (client->finished.load()) {
                client->thread.join();
                client = clients.erase(client);
            } else {
                ++client;
            }
        }
    }

    auto listen() -> void {
        while (wait_ready(socket.get(), POLLIN, stopping.descriptor())) {
            auto peer = Descriptor {::accept(socket.get(), nullptr, nullptr)};
            collect_finished();
            if (!peer.valid() || clients.size() >= maximum_connections) {
                continue;
            }
            prepare(peer.get());
            Client& client = clients.emplace_back();
            client.thread =
                std::thread {[this, &client, connection = ++last_connection, served = std::move(peer)]() mutable -> void {
                    serve(served, connection);
                    served = Descriptor {};
                    client.finished.store(true);
                }};
        }
    }
};

auto list_endpoints() -> std::vector<Endpoint> {
    auto result = std::vector<Endpoint> {};
    const std::string folder = socket_folder(false);
    if (folder.empty()) {
        return result;
    }
    auto error = std::error_code {};
    for (auto entry = std::filesystem::directory_iterator {folder, error};
        !error && entry != std::filesystem::directory_iterator {};
        entry.increment(error)) {
        const std::string name = entry->path().filename().string();
        if (!name.ends_with(socket_suffix)) {
            continue;
        }
        const std::optional<u64> process =
            parse_process_id(std::string_view {name}.substr(0, name.size() - socket_suffix.size()));
        if (process.has_value() && !process_is_gone(*process)) {
            result.push_back(Endpoint {.address = entry->path().string(), .process_id = *process});
        }
    }
    std::ranges::sort(result, {}, &Endpoint::process_id);
    return result;
}

auto LocalServer::start(ServerHandlers handlers) -> std::string {
    const std::string folder = socket_folder(true);
    if (folder.empty()) {
        return "There is no private folder for the connection.";
    }
    // Sockets of windows that crashed.
    auto error = std::error_code {};
    for (const auto& entry : std::filesystem::directory_iterator {folder, error}) {
        const std::string stem = entry.path().stem().string();
        const std::optional<u64> process = parse_process_id(stem);
        if (entry.path().extension().string() == socket_suffix && process.has_value() && process_is_gone(*process)) {
            ::unlink(entry.path().c_str());
        }
    }

    implementation_->handlers = std::move(handlers);
    implementation_->address = std::format("{}/{}{}", folder, ::getpid(), socket_suffix);
    const std::optional<sockaddr_un> address = socket_address(implementation_->address);
    if (!address.has_value()) {
        return "The path for the connection is too long.";
    }
    ::unlink(implementation_->address.c_str());
    auto socket = Descriptor {::socket(AF_UNIX, SOCK_STREAM, 0)};
    if (!socket.valid()) {
        return std::format("The connection for agents could not be opened: {}.", std::strerror(errno));
    }
    prepare(socket.get());
    if (::bind(socket.get(), as_generic(*address), sizeof(*address)) != 0
        || ::chmod(implementation_->address.c_str(), S_IRUSR | S_IWUSR) != 0
        || ::listen(socket.get(), static_cast<int>(maximum_connections)) != 0) {
        return std::format("The connection for agents could not be opened: {}.", std::strerror(errno));
    }
    implementation_->socket = std::move(socket);
    implementation_->listener = std::thread {[server = implementation_.get()]() -> void { server->listen(); }};
    return {};
}

auto LocalServer::stop() -> void {
    if (!implementation_->listener.joinable()) {
        return;
    }
    implementation_->stopping.raise();
    implementation_->listener.join();
    for (Implementation::Client& client : implementation_->clients) {
        client.thread.join();
    }
    implementation_->clients.clear();
    ::unlink(implementation_->address.c_str());
    // A caller can be connected and not yet accepted. This is what tells it that nobody will answer.
    implementation_->socket = Descriptor {};
}

namespace {

[[nodiscard]] auto belongs_to_this_user(const int socket) -> bool {
#ifdef __APPLE__
    auto user = uid_t {0};
    auto group = gid_t {0};
    return ::getpeereid(socket, &user, &group) == 0 && user == ::geteuid();
#else
    auto peer = ucred {};
    auto size = socklen_t {sizeof(peer)};
    return ::getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == ::geteuid();
#endif
}

} // namespace

auto call(const std::string& address,
    const std::string_view line,
    const std::chrono::milliseconds timeout,
    const std::stop_token stop_token) -> CallResult {
    const Clock::time_point deadline = Clock::now() + timeout;
    const std::optional<sockaddr_un> target = socket_address(address);
    auto socket = Descriptor {::socket(AF_UNIX, SOCK_STREAM, 0)};
    if (!target.has_value() || !socket.valid()) {
        return CallResult {.status = CallStatus::NotFound};
    }
    prepare(socket.get());

    // Returns a result when the wait is over for another reason than the socket being ready.
    const auto wait_for = [&](const short events) -> std::optional<CallResult> {
        while (true) {
            auto entry = pollfd {.fd = socket.get(), .events = events, .revents = 0};
            const int ready = ::poll(&entry, 1, static_cast<int>(next_wait(deadline).count()));
            if (ready > 0) {
                return std::nullopt;
            }
            if (stop_token.stop_requested()) {
                return CallResult {.status = CallStatus::Cancelled};
            }
            if (Clock::now() >= deadline) {
                return CallResult {.status = CallStatus::TimedOut};
            }
        }
    };

    while (::connect(socket.get(), as_generic(*target), sizeof(*target)) != 0) {
        if (errno == EISCONN) {
            break;
        }
        if (errno == EACCES || errno == EPERM) {
            return CallResult {.status = CallStatus::Untrusted};
        }
        // Linux says EAGAIN when the queue of the window is full.
        if (!would_block() && errno != EINPROGRESS && errno != EALREADY) {
            return CallResult {.status = CallStatus::NotFound};
        }
        if (stop_token.stop_requested() || Clock::now() >= deadline) {
            return CallResult {.status = stop_token.stop_requested() ? CallStatus::Cancelled : CallStatus::TimedOut};
        }
        std::this_thread::sleep_for(2ms);
    }
    if (!belongs_to_this_user(socket.get())) {
        return CallResult {.status = CallStatus::Untrusted};
    }

    const std::string bytes = std::string {line} + "\n";
    auto rest = std::string_view {bytes};
    while (!rest.empty()) {
        if (std::optional<CallResult> ended = wait_for(POLLOUT); ended.has_value()) {
            return *ended;
        }
        const ssize_t count = ::send(socket.get(), rest.data(), rest.size(), send_flags);
        if (count < 0 && !would_block()) {
            return CallResult {.status = CallStatus::Closed};
        }
        rest.remove_prefix(static_cast<size_t>((std::max)(count, ssize_t {0})));
    }

    auto buffer = std::vector<char>(chunk_bytes);
    auto received = std::string {};
    while (true) {
        if (std::optional<CallResult> ended = wait_for(POLLIN); ended.has_value()) {
            return *ended;
        }
        const ssize_t count = ::recv(socket.get(), buffer.data(), buffer.size(), 0);
        if (count < 0 && would_block()) {
            continue;
        }
        const auto size = static_cast<size_t>((std::max)(count, ssize_t {0}));
        if (size == 0 || received.size() + size > maximum_line_bytes) {
            return CallResult {.status = CallStatus::Closed};
        }
        received.append(buffer.data(), size);
        if (const size_t end = received.find('\n', received.size() - size); end != std::string::npos) {
            received.resize(end);
            return CallResult {.status = CallStatus::Ok, .line = std::move(received)};
        }
    }
}

#endif

Reply::Reply(std::shared_ptr<State> state)
    : state_ {std::move(state)} {
}

auto Reply::send(std::string line) const -> void {
    const auto lock = std::scoped_lock {state_->mutex};
    if (!state_->line.has_value() && !state_->caller_left) {
        state_->line = std::move(line);
        state_->announce();
    }
}

auto Reply::caller_left() const -> bool {
    const auto lock = std::scoped_lock {state_->mutex};
    return state_->caller_left;
}

LocalServer::LocalServer()
    : implementation_ {std::make_unique<Implementation>()} {
}

LocalServer::~LocalServer() {
    stop();
}

auto LocalServer::address() const -> const std::string& {
    return implementation_->address;
}

} // namespace vidchopper::live
