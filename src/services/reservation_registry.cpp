#include "services/reservation_registry.hpp"

#include "core/path_utils.hpp"
#include "services/safe_filesystem.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_set>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto registry_name = std::string_view {".vidchopper-reserve-registry"};
constexpr auto header_text = std::string_view {"VIDCHOPPER-RESERVATIONS 1"};
constexpr auto end_text = std::string_view {"END"};

// How long a change waits for another process's change to finish before the reservation fails as inaccessible.
// Changes hold the lock for the few milliseconds a read and a write take, so the limit only matters when a holder
// is stopped or hung; without it such a holder would hang every export into the folder, uninterruptibly.
constexpr auto registry_wait = std::chrono::seconds {10};

enum class Liveness : u8 {
    Alive = 0,
    Dead = 1,
    // The owner's lock could not be inspected, for example for lack of permission. Treated as alive.
    Unknown = 2,
};

// ---------------------------------------------------------------------------------------------------------------
// Operating-system layer. Everything platform-specific is in this section.
// ---------------------------------------------------------------------------------------------------------------

#ifdef _WIN32

using OwnerHandle = HANDLE;
inline const auto no_owner_handle = INVALID_HANDLE_VALUE;

[[nodiscard]] auto current_process_id() -> u64 {
    return GetCurrentProcessId();
}

[[nodiscard]] auto windows_error(const char* what) -> std::string {
    return std::format("{}: Windows error {}", what, GetLastError());
}

// The liveness lock: a share-nothing handle. While this process holds it no other process can open the file, and
// Windows deletes the file when the last handle closes, including when the process dies. CreateFileW with a
// dwShareMode of zero refuses every other open until the handle is closed (ERROR_SHARING_VIOLATION).
[[nodiscard]] auto create_owner_lock(
    const Path& path, const std::string_view text, std::string& detail) -> OwnerHandle {
    const HANDLE handle = CreateFileW(path.c_str(),
        GENERIC_READ | GENERIC_WRITE | DELETE,
        0,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        detail = windows_error("CreateFileW");
        return no_owner_handle;
    }
    auto written = DWORD {0};
    // Diagnostic text only; a failed write does not weaken the lock.
    static_cast<void>(WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr));
    return handle;
}

auto close_owner_lock(const Path&, const OwnerHandle handle) -> void {
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
    }
}

// A file that opens with no sharing is held by nobody: its owner is gone. A missing file is the same, because
// Windows removes it when the owner's handle closes.
[[nodiscard]] auto probe_owner(const Path& path) -> Liveness {
    const HANDLE handle = CreateFileW(path.c_str(),
        GENERIC_READ,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
        static_cast<void>(DeleteFileW(path.c_str()));
        return Liveness::Dead;
    }
    const DWORD error_code = GetLastError();
    if (error_code == ERROR_FILE_NOT_FOUND || error_code == ERROR_PATH_NOT_FOUND) {
        return Liveness::Dead;
    }
    if (error_code == ERROR_SHARING_VIOLATION || error_code == ERROR_LOCK_VIOLATION) {
        return Liveness::Alive;
    }
    return Liveness::Unknown;
}

// Windows deletes the liveness file when the owner's last handle closes, including when the owner dies, so a crash
// leaves nothing to sweep.
auto sweep_abandoned_owner_locks(const Path&) -> void {
}

#else

using OwnerHandle = int;
inline constexpr auto no_owner_handle = -1;

[[nodiscard]] auto current_process_id() -> u64 {
    return static_cast<u64>(::getpid());
}

// flock(2): an exclusive advisory lock held on the open file description, released when the last descriptor for it
// closes, including when the process dies. LOCK_NB makes a held lock fail with EWOULDBLOCK instead of waiting.
// O_CLOEXEC keeps ffmpeg and other children from inheriting the descriptor and so from keeping the lock alive.
[[nodiscard]] auto create_owner_lock(
    const Path& path, const std::string_view text, std::string& detail) -> OwnerHandle {
    const int descriptor = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (descriptor < 0) {
        detail = std::format("open: {}", std::strerror(errno));
        return no_owner_handle;
    }
    if (::flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
        detail = std::format("flock: {}", std::strerror(errno));
        static_cast<void>(::unlink(path.c_str()));
        static_cast<void>(::close(descriptor));
        return no_owner_handle;
    }
    // Diagnostic text only; a failed write does not weaken the lock.
    [[maybe_unused]] const ssize_t written = ::write(descriptor, text.data(), text.size());
    return descriptor;
}

auto close_owner_lock(const Path& path, const OwnerHandle descriptor) -> void {
    if (descriptor >= 0) {
        static_cast<void>(::unlink(path.c_str()));
        static_cast<void>(::close(descriptor));
    }
}

// A lock nobody holds exclusively belongs to a process that is gone; a missing file means the owner released it
// or was swept already. A shared lock attempt cannot disturb a live holder.
[[nodiscard]] auto probe_owner(const Path& path) -> Liveness {
    const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (descriptor < 0) {
        return errno == ENOENT || errno == ENOTDIR ? Liveness::Dead : Liveness::Unknown;
    }
    auto result = Liveness::Unknown;
    if (::flock(descriptor, LOCK_SH | LOCK_NB) == 0) {
        static_cast<void>(::unlink(path.c_str()));
        result = Liveness::Dead;
    } else if (errno == EWOULDBLOCK || errno == EAGAIN) {
        result = Liveness::Alive;
    }
    static_cast<void>(::close(descriptor));
    return result;
}

// Whether a process with this id exists. EPERM means it exists and belongs to another user.
[[nodiscard]] auto process_exists(const long long process_id) -> bool {
    return ::kill(static_cast<pid_t>(process_id), 0) == 0 || errno != ESRCH;
}

// The process id in a liveness file name, "vidchopper-owner-<process id>-<random>.lock"; 0 for any other name.
[[nodiscard]] auto owner_lock_process_id(const std::string_view name) -> long long {
    constexpr auto prefix = std::string_view {"vidchopper-owner-"};
    constexpr auto suffix = std::string_view {".lock"};
    if (!name.starts_with(prefix) || !name.ends_with(suffix)) {
        return 0;
    }
    const std::string_view rest = name.substr(prefix.size());
    auto process_id = 0LL;
    const auto parsed = std::from_chars(rest.data(), rest.data() + rest.size(), process_id);
    if (parsed.ec != std::errc {} || parsed.ptr == rest.data() || parsed.ptr == rest.data() + rest.size()
        || *parsed.ptr != '-') {
        return 0;
    }
    return process_id;
}

// A process killed without a chance to clean up (SIGKILL, a crash, power loss) leaves its liveness file in the
// temporary directory, and nothing reads that file again unless another run reserves in a folder the dead process
// had reserved in. Removes every such file in `directory`. A file is touched only when its process id names no
// running process, which also rules out a file a live process has created but not yet locked, and when no process
// holds its lock (probe_owner removes the file of a lock nobody holds).
auto sweep_abandoned_owner_locks(const Path& directory) -> void {
    auto error = std::error_code {};
    auto entries = std::filesystem::directory_iterator {
        directory, std::filesystem::directory_options::skip_permission_denied, error};
    const auto end = std::filesystem::directory_iterator {};
    while (!error && entries != end) {
        const Path path = entries->path();
        const long long process_id = owner_lock_process_id(path.filename().string());
        if (process_id > 0 && !process_exists(process_id)) {
            static_cast<void>(probe_owner(path));
        }
        entries.increment(error);
    }
}

#endif

// An exclusive lock on one registry file, held only while the registry is read and rewritten.
class LockedRegistry final {
public:
    enum class Status : u8 {
        Locked = 0,
        Absent = 1,
        Failed = 2,
    };

    LockedRegistry() noexcept = default;
    LockedRegistry(const LockedRegistry&) = delete;
    auto operator=(const LockedRegistry&) -> LockedRegistry& = delete;
    LockedRegistry(LockedRegistry&& other) noexcept
        : path_ {std::move(other.path_)}
        , handle_ {std::exchange(other.handle_, invalid_handle)} {
    }
    auto operator=(LockedRegistry&& other) noexcept -> LockedRegistry& {
        if (this != &other) {
            close();
            path_ = std::move(other.path_);
            handle_ = std::exchange(other.handle_, invalid_handle);
        }
        return *this;
    }
    ~LockedRegistry() {
        close();
    }

    // Opens, creating it when `create`, and locks the registry at `path`. Waits for other holders up to
    // `registry_wait`. A file that is removed by its last holder while this call waits is opened again.
    [[nodiscard]] static auto open(
        const Path& path, bool create, std::string& detail) -> std::pair<Status, LockedRegistry>;

    [[nodiscard]] auto read(std::string& text, std::string& detail) const -> bool;
    // Replaces the whole content with `text`.
    [[nodiscard]] auto write(std::string_view text, std::string& detail) const -> bool;
    // Deletes the registry file while still holding its lock, so a process waiting on it finds it gone and retries.
    auto remove() -> void;

private:
#ifdef _WIN32
    using Handle = HANDLE;
    static inline const auto invalid_handle = INVALID_HANDLE_VALUE;
#else
    using Handle = int;
    static constexpr auto invalid_handle = -1;
#endif

    auto close() noexcept -> void {
        if (handle_ == invalid_handle) {
            return;
        }
#ifdef _WIN32
        CloseHandle(handle_);
#else
        static_cast<void>(::close(handle_));
#endif
        handle_ = invalid_handle;
    }

    Path path_;
    Handle handle_ {invalid_handle};
};

#ifdef _WIN32

auto LockedRegistry::open(
    const Path& path, const bool create, std::string& detail) -> std::pair<Status, LockedRegistry> {
    const auto deadline = std::chrono::steady_clock::now() + registry_wait;
    auto delay = std::chrono::milliseconds {1};
    while (true) {
        // Every opener shares read, write and delete, so a holder can delete the file while others wait on it.
        const HANDLE handle = CreateFileW(path.c_str(),
            GENERIC_READ | GENERIC_WRITE | DELETE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            create ? OPEN_ALWAYS : OPEN_EXISTING,
            FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr);
        auto retry = false;
        if (handle == INVALID_HANDLE_VALUE) {
            const DWORD error_code = GetLastError();
            if ((error_code == ERROR_FILE_NOT_FOUND || error_code == ERROR_PATH_NOT_FOUND) && !create) {
                return {Status::Absent, LockedRegistry {}};
            }
            // A file another process has marked for deletion refuses new opens with ERROR_ACCESS_DENIED until its
            // last handle closes; that passes, so it is retried until the deadline.
            retry = error_code == ERROR_ACCESS_DENIED || error_code == ERROR_SHARING_VIOLATION;
            if (!retry) {
                detail = std::format("CreateFileW: Windows error {}", error_code);
                return {Status::Failed, LockedRegistry {}};
            }
        } else {
            // LockFileEx: an exclusive lock on the whole range, failing at once instead of waiting.
            auto range = OVERLAPPED {};
            if (LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &range)
                != 0) {
                auto info = FILE_STANDARD_INFO {};
                if (GetFileInformationByHandleEx(handle, FileStandardInfo, &info, sizeof(info)) != 0
                    && info.DeletePending == 0) {
                    auto locked = LockedRegistry {};
                    locked.path_ = path;
                    locked.handle_ = handle;
                    return {Status::Locked, std::move(locked)};
                }
                // Deleted by its last holder after this call opened it: use the file that replaced it.
                CloseHandle(handle);
                retry = true;
            } else {
                const DWORD error_code = GetLastError();
                CloseHandle(handle);
                if (error_code != ERROR_LOCK_VIOLATION) {
                    detail = std::format("LockFileEx: Windows error {}", error_code);
                    return {Status::Failed, LockedRegistry {}};
                }
                retry = true;
            }
        }
        if (retry && std::chrono::steady_clock::now() >= deadline) {
            detail = std::format("'{}' stayed in use by another process for {} seconds.",
                path_to_utf8(path),
                std::chrono::duration_cast<std::chrono::seconds>(registry_wait).count());
            return {Status::Failed, LockedRegistry {}};
        }
        std::this_thread::sleep_for(delay);
        delay = (std::min)(delay * 2, std::chrono::milliseconds {20});
    }
}

auto LockedRegistry::read(std::string& text, std::string& detail) const -> bool {
    auto size = LARGE_INTEGER {};
    auto start = LARGE_INTEGER {};
    if (GetFileSizeEx(handle_, &size) == 0 || SetFilePointerEx(handle_, start, nullptr, FILE_BEGIN) == 0) {
        detail = windows_error("GetFileSizeEx");
        return false;
    }
    text.assign(static_cast<size_t>(size.QuadPart), '\0');
    auto done = size_t {0};
    while (done < text.size()) {
        auto count = DWORD {0};
        if (ReadFile(handle_, text.data() + done, static_cast<DWORD>(text.size() - done), &count, nullptr) == 0
            || count == 0) {
            detail = windows_error("ReadFile");
            return false;
        }
        done += count;
    }
    return true;
}

auto LockedRegistry::write(const std::string_view text, std::string& detail) const -> bool {
    auto start = LARGE_INTEGER {};
    if (SetFilePointerEx(handle_, start, nullptr, FILE_BEGIN) == 0) {
        detail = windows_error("SetFilePointerEx");
        return false;
    }
    auto done = size_t {0};
    while (done < text.size()) {
        auto count = DWORD {0};
        if (WriteFile(handle_, text.data() + done, static_cast<DWORD>(text.size() - done), &count, nullptr) == 0) {
            detail = windows_error("WriteFile");
            return false;
        }
        done += count;
    }
    if (SetEndOfFile(handle_) == 0) {
        detail = windows_error("SetEndOfFile");
        return false;
    }
    return true;
}

auto LockedRegistry::remove() -> void {
    if (handle_ == INVALID_HANDLE_VALUE) {
        return;
    }
    // The file goes when the last handle closes; until then it is delete-pending and new opens retry.
    auto disposition = FILE_DISPOSITION_INFO {};
    disposition.DeleteFile = TRUE;
    static_cast<void>(SetFileInformationByHandle(handle_, FileDispositionInfo, &disposition, sizeof(disposition)));
    close();
}

#else

[[nodiscard]] auto same_entry(const int descriptor, const Path& path) -> bool {
    struct stat held {};
    struct stat named {};
    return ::fstat(descriptor, &held) == 0 && ::lstat(path.c_str(), &named) == 0 && held.st_dev == named.st_dev
        && held.st_ino == named.st_ino;
}

auto LockedRegistry::open(
    const Path& path, const bool create, std::string& detail) -> std::pair<Status, LockedRegistry> {
    const auto deadline = std::chrono::steady_clock::now() + registry_wait;
    auto delay = std::chrono::milliseconds {1};
    auto descriptor = -1;
    while (true) {
        if (descriptor < 0) {
            // O_NOFOLLOW: a symbolic link at this name is never opened. The mode is the usual file default, so a
            // folder shared by several accounts can be reserved in by all of them (the umask still applies).
            descriptor = ::open(path.c_str(), O_RDWR | (create ? O_CREAT : 0) | O_CLOEXEC | O_NOFOLLOW, 0666);
            if (descriptor < 0) {
                if (errno == ENOENT && !create) {
                    return {Status::Absent, LockedRegistry {}};
                }
                detail = std::format("open '{}': {}", path_to_utf8(path), std::strerror(errno));
                return {Status::Failed, LockedRegistry {}};
            }
        }
        if (::flock(descriptor, LOCK_EX | LOCK_NB) == 0) {
            // The last holder deletes an emptied registry while holding the lock. A waiter that locked the old
            // inode afterwards checks that the path still names it, and opens the file that replaced it otherwise.
            if (same_entry(descriptor, path)) {
                auto locked = LockedRegistry {};
                locked.path_ = path;
                locked.handle_ = descriptor;
                return {Status::Locked, std::move(locked)};
            }
            static_cast<void>(::close(descriptor));
            descriptor = -1;
        } else if (errno != EWOULDBLOCK && errno != EAGAIN) {
            detail = std::format("flock '{}': {}", path_to_utf8(path), std::strerror(errno));
            static_cast<void>(::close(descriptor));
            return {Status::Failed, LockedRegistry {}};
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            detail = std::format("'{}' stayed in use by another process for {} seconds.",
                path_to_utf8(path),
                std::chrono::duration_cast<std::chrono::seconds>(registry_wait).count());
            if (descriptor >= 0) {
                static_cast<void>(::close(descriptor));
            }
            return {Status::Failed, LockedRegistry {}};
        }
        if (descriptor >= 0) {
            std::this_thread::sleep_for(delay);
            delay = (std::min)(delay * 2, std::chrono::milliseconds {20});
        }
    }
}

auto LockedRegistry::read(std::string& text, std::string& detail) const -> bool {
    struct stat info {};
    if (::fstat(handle_, &info) != 0) {
        detail = std::format("fstat: {}", std::strerror(errno));
        return false;
    }
    text.assign(static_cast<size_t>(info.st_size), '\0');
    auto done = size_t {0};
    while (done < text.size()) {
        const ssize_t count = ::pread(handle_, text.data() + done, text.size() - done, static_cast<off_t>(done));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            detail = std::format("read: {}", count < 0 ? std::strerror(errno) : "unexpected end of file");
            return false;
        }
        done += static_cast<size_t>(count);
    }
    return true;
}

auto LockedRegistry::write(const std::string_view text, std::string& detail) const -> bool {
    auto done = size_t {0};
    while (done < text.size()) {
        const ssize_t count = ::pwrite(handle_, text.data() + done, text.size() - done, static_cast<off_t>(done));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            detail = std::format("write: {}", count < 0 ? std::strerror(errno) : "no progress");
            return false;
        }
        done += static_cast<size_t>(count);
    }
    if (::ftruncate(handle_, static_cast<off_t>(text.size())) != 0) {
        detail = std::format("truncate: {}", std::strerror(errno));
        return false;
    }
    return true;
}

auto LockedRegistry::remove() -> void {
    if (handle_ >= 0) {
        static_cast<void>(::unlink(path_.c_str()));
    }
    close();
}

#endif

// ---------------------------------------------------------------------------------------------------------------
// Registry text. One record per line, tab-separated, with every field percent-encoded so a name can hold any byte:
//
//   VIDCHOPPER-RESERVATIONS 1
//   O <token> <path of that process's liveness lock>
//   S <token> <set> <label>            diagnostic: which run the set belongs to
//   R <token> <set> <folded file name>
//   END
//
// A change rewrites the whole file in one write and then trims it, and a reader stops at END, so a process that
// dies between the write and the trim cannot leave stale lines that count. A trailing line without its newline
// (a torn write) is ignored.
// ---------------------------------------------------------------------------------------------------------------

[[nodiscard]] auto encode_field(const std::string_view text) -> std::string {
    auto encoded = std::string {};
    encoded.reserve(text.size());
    for (const char character : text) {
        const auto byte = static_cast<u8>(character);
        if (byte <= 0x20U || byte == 0x7FU || character == '%') {
            encoded += std::format("%{:02X}", byte);
        } else {
            encoded.push_back(character);
        }
    }
    return encoded;
}

[[nodiscard]] auto hex_value(const char digit) -> int {
    if (digit >= '0' && digit <= '9') {
        return digit - '0';
    }
    if (digit >= 'A' && digit <= 'F') {
        return digit - 'A' + 10;
    }
    if (digit >= 'a' && digit <= 'f') {
        return digit - 'a' + 10;
    }
    return -1;
}

[[nodiscard]] auto decode_field(const std::string_view text) -> std::string {
    auto decoded = std::string {};
    decoded.reserve(text.size());
    for (size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '%' && index + 2 < text.size() && hex_value(text[index + 1]) >= 0
            && hex_value(text[index + 2]) >= 0) {
            decoded.push_back(static_cast<char>(hex_value(text[index + 1]) * 16 + hex_value(text[index + 2])));
            index += 2;
        } else {
            decoded.push_back(text[index]);
        }
    }
    return decoded;
}

[[nodiscard]] auto split_fields(const std::string_view line) -> std::vector<std::string_view> {
    auto fields = std::vector<std::string_view> {};
    auto start = size_t {0};
    while (true) {
        const size_t tab = line.find('\t', start);
        if (tab == std::string_view::npos) {
            fields.push_back(line.substr(start));
            return fields;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

[[nodiscard]] auto parse_set_number(const std::string_view text, u64& value) -> bool {
    if (text.empty() || text.size() > 19) {
        return false;
    }
    value = 0;
    for (const char digit : text) {
        if (digit < '0' || digit > '9') {
            return false;
        }
        value = value * 10 + static_cast<u64>(digit - '0');
    }
    return true;
}

struct Reservation {
    std::string token;
    u64 set {0};
    std::string name;
};

struct SetLabel {
    std::string token;
    u64 set {0};
    std::string label;
};

struct Registry {
    std::map<std::string, std::string> locks;
    std::vector<SetLabel> labels;
    std::vector<Reservation> reservations;
};

// False when the text is not a registry at all (a file that merely has the registry's name): it must be left
// untouched. An empty file is an empty registry, which is how a registry looks between its creation and first write.
[[nodiscard]] auto parse_registry(const std::string_view text, Registry& registry) -> bool {
    if (text.empty()) {
        return true;
    }
    auto position = size_t {0};
    auto first = true;
    while (position < text.size()) {
        const size_t newline = text.find('\n', position);
        if (newline == std::string_view::npos) {
            break;
        }
        const std::string_view line = text.substr(position, newline - position);
        position = newline + 1;
        if (first) {
            if (line != header_text) {
                return false;
            }
            first = false;
            continue;
        }
        if (line == end_text) {
            break;
        }
        const std::vector<std::string_view> fields = split_fields(line);
        auto set = u64 {0};
        if (fields.size() == 3 && fields[0] == "O") {
            registry.locks[decode_field(fields[1])] = decode_field(fields[2]);
        } else if (fields.size() == 4 && fields[0] == "S" && parse_set_number(fields[2], set)) {
            registry.labels.push_back({.token = decode_field(fields[1]), .set = set, .label = decode_field(fields[3])});
        } else if (fields.size() == 4 && fields[0] == "R" && parse_set_number(fields[2], set)) {
            registry.reservations.push_back(
                {.token = decode_field(fields[1]), .set = set, .name = decode_field(fields[3])});
        }
    }
    return !first;
}

[[nodiscard]] auto serialize_registry(const Registry& registry) -> std::string {
    auto live_tokens = std::set<std::string> {};
    auto live_sets = std::set<std::pair<std::string, u64>> {};
    for (const Reservation& reservation : registry.reservations) {
        live_tokens.insert(reservation.token);
        live_sets.emplace(reservation.token, reservation.set);
    }
    auto text = std::string {};
    text.reserve(256 + registry.reservations.size() * 48);
    text += header_text;
    text += '\n';
    for (const std::string& token : live_tokens) {
        if (const auto lock = registry.locks.find(token); lock != registry.locks.end()) {
            text += std::format("O\t{}\t{}\n", encode_field(token), encode_field(lock->second));
        }
    }
    for (const SetLabel& label : registry.labels) {
        if (live_sets.contains({label.token, label.set})) {
            text += std::format("S\t{}\t{}\t{}\n", encode_field(label.token), label.set, encode_field(label.label));
        }
    }
    for (const Reservation& reservation : registry.reservations) {
        text += std::format(
            "R\t{}\t{}\t{}\n", encode_field(reservation.token), reservation.set, encode_field(reservation.name));
    }
    text += end_text;
    text += '\n';
    return text;
}

// Removes every entry of an owner that is gone, and deletes that owner's leftover liveness file. Returns whether
// anything was removed. `own_token` is this process: alive by definition, so its lock is never probed.
auto prune_dead_owners(Registry& registry, const std::string_view own_token) -> bool {
    auto tokens = std::set<std::string> {};
    for (const Reservation& reservation : registry.reservations) {
        tokens.insert(reservation.token);
    }
    auto dead = std::set<std::string> {};
    for (const std::string& token : tokens) {
        if (token == own_token) {
            continue;
        }
        const auto lock = registry.locks.find(token);
        // An entry with no recorded lock can never be shown to belong to a live run.
        if (lock == registry.locks.end() || probe_owner(path_from_utf8(lock->second)) == Liveness::Dead) {
            dead.insert(token);
        }
    }
    if (dead.empty()) {
        return false;
    }
    std::erase_if(registry.reservations, [&dead](const Reservation& item) { return dead.contains(item.token); });
    std::erase_if(registry.labels, [&dead](const SetLabel& item) { return dead.contains(item.token); });
    for (const std::string& token : dead) {
        registry.locks.erase(token);
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// This process's liveness lock.
// ---------------------------------------------------------------------------------------------------------------

struct ProcessOwner {
    std::mutex mutex;
    size_t leases {0};
    std::string token;
    Path lock_path;
    OwnerHandle handle {no_owner_handle};
    u64 next_set {1};
};

[[nodiscard]] auto process_owner() -> ProcessOwner& {
    static ProcessOwner owner;
    return owner;
}

} // namespace

OwnerLease::OwnerLease(OwnerLease&& other) noexcept
    : identity_ {std::move(other.identity_)}
    , held_ {std::exchange(other.held_, false)} {
}

auto OwnerLease::operator=(OwnerLease&& other) noexcept -> OwnerLease& {
    if (this != &other) {
        drop();
        identity_ = std::move(other.identity_);
        held_ = std::exchange(other.held_, false);
    }
    return *this;
}

OwnerLease::~OwnerLease() {
    drop();
}

auto OwnerLease::acquire(std::string& detail) -> OwnerLease {
    ProcessOwner& owner = process_owner();
    const std::scoped_lock guard {owner.mutex};
    if (owner.leases == 0) {
        auto error = std::error_code {};
        const Path directory = std::filesystem::temp_directory_path(error);
        if (error) {
            detail = std::format("No temporary directory for the reservation lock: {}", error.message());
            return {};
        }
        sweep_abandoned_owner_locks(directory);
        // The process id and a random part: unique per process lifetime, so a recycled process id never
        // inherits a dead process's entries.
        const auto token = std::format("{}-{}", current_process_id(), random_hex(8));
        const Path lock_path = directory / ("vidchopper-owner-" + token + ".lock");
        const OwnerHandle handle = create_owner_lock(lock_path, token + "\n", detail);
        if (handle == no_owner_handle) {
            detail = std::format("Could not create '{}': {}", path_to_utf8(lock_path), detail);
            return {};
        }
        owner.token = token;
        owner.lock_path = lock_path;
        owner.handle = handle;
    }
    ++owner.leases;
    auto lease = OwnerLease {};
    lease.identity_ =
        SetIdentity {.token = owner.token, .lock_path = path_to_utf8(owner.lock_path), .set = owner.next_set++};
    lease.held_ = true;
    return lease;
}

auto OwnerLease::valid() const noexcept -> bool {
    return held_;
}

auto OwnerLease::identity() const noexcept -> const SetIdentity& {
    return identity_;
}

auto OwnerLease::drop() noexcept -> void {
    if (!held_) {
        return;
    }
    held_ = false;
    ProcessOwner& owner = process_owner();
    const std::scoped_lock guard {owner.mutex};
    if (--owner.leases == 0) {
        close_owner_lock(owner.lock_path, owner.handle);
        owner.handle = no_owner_handle;
        owner.token.clear();
        owner.lock_path.clear();
    }
}

auto registry_reserve(const Path& directory,
    const SetIdentity& set,
    const std::string_view label,
    const std::vector<std::string>& names) -> RegistryReservation {
    auto outcome = RegistryReservation {.reserved = std::vector<bool>(names.size(), false)};
    const Path path = directory / std::string {registry_name};
    auto opened = LockedRegistry::open(path, true, outcome.failure);
    if (opened.first != LockedRegistry::Status::Locked) {
        return outcome;
    }
    const LockedRegistry& file = opened.second;
    auto text = std::string {};
    if (!file.read(text, outcome.failure)) {
        return outcome;
    }
    auto registry = Registry {};
    if (!parse_registry(text, registry)) {
        outcome.failure =
            std::format("'{}' is not a VidChopper reservation registry and was left untouched.", path_to_utf8(path));
        return outcome;
    }

    auto changed = prune_dead_owners(registry, set.token);
    auto held = std::unordered_set<std::string> {};
    held.reserve(registry.reservations.size() + names.size());
    for (const Reservation& reservation : registry.reservations) {
        held.insert(reservation.name);
    }
    auto added = false;
    for (size_t index = 0; index < names.size(); ++index) {
        if (held.insert(names[index]).second) {
            registry.reservations.push_back({.token = set.token, .set = set.set, .name = names[index]});
            outcome.reserved[index] = true;
            added = true;
        }
    }
    if (added) {
        registry.locks[set.token] = set.lock_path;
        registry.labels.push_back({.token = set.token, .set = set.set, .label = std::string {label}});
        changed = true;
    }

    if (registry.reservations.empty()) {
        // A registry that holds nothing (just created here, or emptied by removing dead owners) is not left behind.
        opened.second.remove();
        return outcome;
    }
    if (changed && !file.write(serialize_registry(registry), outcome.failure)) {
        std::fill(outcome.reserved.begin(), outcome.reserved.end(), false);
    }
    return outcome;
}

auto registry_release(const Path& directory, const SetIdentity& set) -> std::string {
    const Path path = directory / std::string {registry_name};
    auto failure = std::string {};
    auto opened = LockedRegistry::open(path, false, failure);
    if (opened.first == LockedRegistry::Status::Absent) {
        return {};
    }
    if (opened.first != LockedRegistry::Status::Locked) {
        return failure;
    }
    const LockedRegistry& file = opened.second;
    auto text = std::string {};
    auto registry = Registry {};
    if (!file.read(text, failure)) {
        return failure;
    }
    if (!parse_registry(text, registry)) {
        return {};
    }
    const auto before = registry.reservations.size();
    std::erase_if(registry.reservations,
        [&set](const Reservation& item) { return item.token == set.token && item.set == set.set; });
    const bool pruned = prune_dead_owners(registry, set.token);
    if (registry.reservations.empty()) {
        opened.second.remove();
        return {};
    }
    if ((registry.reservations.size() != before || pruned) && !file.write(serialize_registry(registry), failure)) {
        return failure;
    }
    return {};
}

} // namespace vidchopper
