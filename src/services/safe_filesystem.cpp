#include "services/safe_filesystem.hpp"

#include "core/path_utils.hpp"
#include "core/string_utils.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#include <aclapi.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#ifdef __APPLE__
#include <cstdio>
#endif
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <random>
#include <string_view>
#include <system_error>
#include <thread>

namespace vidchopper {

namespace {

#ifdef _WIN32

[[nodiscard]] auto windows_error_text(const DWORD error_code) -> std::string {
    return std::format("Windows error {}", error_code);
}

class FileHandle final {
public:
    explicit FileHandle(const HANDLE value) noexcept
        : value_ {value} {
    }
    FileHandle(const FileHandle&) = delete;
    auto operator=(const FileHandle&) -> FileHandle& = delete;
    ~FileHandle() {
        if (valid()) {
            CloseHandle(value_);
        }
    }

    [[nodiscard]] auto valid() const noexcept -> bool {
        return value_ != INVALID_HANDLE_VALUE;
    }
    [[nodiscard]] auto get() const noexcept -> HANDLE {
        return value_;
    }

private:
    HANDLE value_ {INVALID_HANDLE_VALUE};
};

[[nodiscard]] auto file_identity_of(const HANDLE handle) -> EntryIdentity {
    auto information = BY_HANDLE_FILE_INFORMATION {};
    if (GetFileInformationByHandle(handle, &information) == FALSE) {
        return {};
    }
    return EntryIdentity {
        .device = information.dwVolumeSerialNumber,
        .index = (static_cast<u64>(information.nFileIndexHigh) << 32) | information.nFileIndexLow,
        .valid = true,
    };
}

#else

class Descriptor final {
public:
    explicit Descriptor(const int value) noexcept
        : value_ {value} {
    }
    Descriptor(const Descriptor&) = delete;
    auto operator=(const Descriptor&) -> Descriptor& = delete;
    ~Descriptor() {
        if (valid()) {
            static_cast<void>(::close(value_));
        }
    }

    [[nodiscard]] auto valid() const noexcept -> bool {
        return value_ >= 0;
    }
    [[nodiscard]] auto get() const noexcept -> int {
        return value_;
    }
    // Closes explicitly so a failed close can be reported.
    [[nodiscard]] auto close() noexcept -> bool {
        const int value = value_;
        value_ = -1;
        return value < 0 || ::close(value) == 0;
    }

private:
    int value_ {-1};
};

[[nodiscard]] auto errno_text(const std::string_view operation, const int error_number) -> std::string {
    return std::format("{}: {}", operation, std::strerror(error_number));
}

// The creation time of `path`, or of the open file `descriptor` when `path` is empty. 0 when it is not recorded.
[[nodiscard]] auto creation_time_ns(
    [[maybe_unused]] const int descriptor, [[maybe_unused]] const char* const path) noexcept -> u64 {
#ifdef __linux__
    struct statx details {};
    if (::statx(descriptor, path, AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW, STATX_BTIME, &details) == 0
        && (details.stx_mask & STATX_BTIME) != 0) {
        return static_cast<u64>(details.stx_btime.tv_sec) * 1'000'000'000 + details.stx_btime.tv_nsec;
    }
#endif
    return 0;
}

[[nodiscard]] auto identity_of(const struct stat& status, const u64 creation_time) -> EntryIdentity {
    return EntryIdentity {
        .device = static_cast<u64>(status.st_dev),
        .index = static_cast<u64>(status.st_ino),
        .creation_time_ns = creation_time,
        .valid = true,
    };
}

[[nodiscard]] auto is_same_entry(const EntryIdentity& current, const EntryIdentity& created) noexcept -> bool {
    const bool times_differ = current.creation_time_ns != 0 && created.creation_time_ns != 0
        && current.creation_time_ns != created.creation_time_ns;
    return current.valid && current.device == created.device && current.index == created.index && !times_differ;
}

// Flushes file data to stable storage. Filesystems that cannot flush (EINVAL, ENOTSUP) are not an error.
[[nodiscard]] auto flush_path(const Path& path) -> std::string {
    const auto descriptor = Descriptor {::open(path.c_str(), O_RDONLY | O_CLOEXEC)};
    if (!descriptor.valid()) {
        return errno_text("Could not open the staged file to flush it", errno);
    }
    if (::fsync(descriptor.get()) != 0 && errno != EINVAL && errno != ENOTSUP) {
        return errno_text("Could not flush the staged file", errno);
    }
    return {};
}

// A no-replace rename: 0 on success, otherwise errno. ENOSYS stands for "not available on this platform".
[[nodiscard]] auto rename_no_replace_native(const char* from, const char* to, std::string& method) -> int {
#if defined(__APPLE__)
    // renamex_np(2): RENAME_EXCL fails with EEXIST when the destination exists, on filesystems that report
    // VOL_CAP_INT_RENAME_EXCL (APFS, HFS+). Other filesystems fail with ENOTSUP or EINVAL.
    method = "renamex_np(RENAME_EXCL)";
    return ::renamex_np(from, to, RENAME_EXCL) == 0 ? 0 : errno;
#elif defined(__linux__)
    // rename(2): RENAME_NOREPLACE fails with EEXIST when the destination exists and needs filesystem support
    // (EINVAL otherwise). The raw system call avoids depending on the glibc 2.28 wrapper.
    constexpr auto no_replace_flag = 1U;
    method = "renameat2(RENAME_NOREPLACE)";
    return ::syscall(SYS_renameat2, AT_FDCWD, from, AT_FDCWD, to, no_replace_flag) == 0 ? 0 : errno;
#else
    static_cast<void>(from);
    static_cast<void>(to);
    method = "none";
    return ENOSYS;
#endif
}

[[nodiscard]] auto native_rename_unavailable(const int error_number) noexcept -> bool {
    return error_number == ENOTSUP || error_number == EINVAL || error_number == ENOSYS || error_number == EOPNOTSUPP;
}

#endif

} // namespace

auto PublishResult::published() const noexcept -> bool {
    return status == PublishStatus::Published;
}

auto random_hex(const size_t byte_count) -> std::string {
    static constexpr auto digits = std::string_view {"0123456789abcdef"};
    auto device = std::random_device {};
    auto text = std::string {};
    text.reserve(byte_count * 2);
    for (size_t index = 0; index < byte_count; ++index) {
        const auto value = static_cast<u8>(device() & 0xFFU);
        text.push_back(digits[value >> 4U]);
        text.push_back(digits[value & 0x0FU]);
    }
    return text;
}

auto folded_name(const Path& path) -> std::string {
    return to_lower_copy(path_to_utf8(path));
}

auto entry_state(const Path& path, std::string& detail) -> EntryState {
    auto error = std::error_code {};
    const std::filesystem::file_status status = std::filesystem::symlink_status(path, error);
    if (status.type() == std::filesystem::file_type::not_found) {
        return EntryState::Absent;
    }
    if (error) {
        detail = std::format("Could not inspect '{}': {}", path_to_utf8(path), error.message());
        return EntryState::Unknown;
    }
    return EntryState::Present;
}

#ifdef _WIN32

auto publish_no_replace(const Path& staged, const Path& target) -> PublishResult {
    auto result = PublishResult {.method = "MoveFileExW"};
    {
        // Flush the staged data before it becomes visible under its final name.
        const auto handle = FileHandle {CreateFileW(staged.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr)};
        if (!handle.valid() || FlushFileBuffers(handle.get()) == FALSE) {
            result.detail = "Could not flush the staged file: " + windows_error_text(GetLastError());
            return result;
        }
    }
    // MoveFileExW: without MOVEFILE_REPLACE_EXISTING an existing destination makes the call fail, and without
    // MOVEFILE_COPY_ALLOWED a move across volumes fails instead of degrading to copy and delete.
    //
    // While another process is renaming its file onto the same name, Windows can answer with a sharing violation or
    // access denied instead of "already exists". That rename finishes within moments, after which the same call gets
    // "already exists", so those two answers are retried briefly. A sharing violation that does not clear (for
    // example a scanner holding the staged file) stays a failure.
    constexpr auto transient_retries = 100;
    constexpr auto transient_wait = std::chrono::milliseconds {5};
    auto error_code = DWORD {0};
    for (auto attempt = 0; attempt <= transient_retries; ++attempt) {
        if (MoveFileExW(staged.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE) {
            result.status = PublishStatus::Published;
            result.staged_name_removed = true;
            return result;
        }
        error_code = GetLastError();
        if (error_code != ERROR_SHARING_VIOLATION && error_code != ERROR_ACCESS_DENIED) {
            break;
        }
        std::this_thread::sleep_for(transient_wait);
    }
    result.detail = windows_error_text(error_code);
    if (error_code == ERROR_ALREADY_EXISTS || error_code == ERROR_FILE_EXISTS) {
        result.status = PublishStatus::TargetExists;
    }
    return result;
}

auto create_file_exclusive(const Path& path, const std::string_view content) -> CreateResult {
    const auto handle = FileHandle {CreateFileW(path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr)};
    if (!handle.valid()) {
        const DWORD error_code = GetLastError();
        // An existing link to a folder (a symbolic link or a junction) answers access denied, not "exists". The
        // entry is there, so that is what is reported.
        auto probe_detail = std::string {};
        const bool exists = error_code == ERROR_FILE_EXISTS || error_code == ERROR_ALREADY_EXISTS
            || (error_code == ERROR_ACCESS_DENIED && entry_state(path, probe_detail) == EntryState::Present);
        return CreateResult {
            .status = exists ? CreateStatus::AlreadyExists : CreateStatus::Failed,
            .detail = windows_error_text(error_code),
        };
    }
    const EntryIdentity identity = file_identity_of(handle.get());
    auto written_total = size_t {0};
    while (written_total < content.size()) {
        auto written = DWORD {0};
        const auto chunk = static_cast<DWORD>((std::min<size_t>)(content.size() - written_total, 1U << 20U));
        if (WriteFile(handle.get(), content.data() + written_total, chunk, &written, nullptr) == FALSE
            || written == 0) {
            return CreateResult {
                .status = CreateStatus::Failed,
                .detail = "Could not write: " + windows_error_text(GetLastError()),
                .identity = identity,
            };
        }
        written_total += written;
    }
    if (FlushFileBuffers(handle.get()) == FALSE) {
        return CreateResult {
            .status = CreateStatus::Failed,
            .detail = "Could not flush: " + windows_error_text(GetLastError()),
            .identity = identity,
        };
    }
    return CreateResult {.status = CreateStatus::Created, .identity = identity};
}

auto create_directory_exclusive(const Path& path) -> CreateResult {
    if (CreateDirectoryW(path.c_str(), nullptr) == FALSE) {
        const DWORD error_code = GetLastError();
        return CreateResult {
            .status = error_code == ERROR_ALREADY_EXISTS ? CreateStatus::AlreadyExists : CreateStatus::Failed,
            .detail = windows_error_text(error_code),
        };
    }
    return CreateResult {.status = CreateStatus::Created, .identity = entry_identity(path)};
}

auto copy_access_rights(const Path& from, const Path& to) -> std::string {
    auto descriptor = PSECURITY_DESCRIPTOR {nullptr};
    auto list = static_cast<PACL>(nullptr);
    DWORD error_code = GetNamedSecurityInfoW(
        from.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list, nullptr, &descriptor);
    if (error_code != ERROR_SUCCESS) {
        return std::format(
            "Could not read the access rights of '{}': {}", path_to_utf8(from), windows_error_text(error_code));
    }
    // An access list that is protected has stopped inheriting from its folder, and the copy must stop too, or it
    // would gain whatever the folder gives. One that inherits is rebuilt from the copy's own folder, which is the same
    // folder when the copy sits beside the file.
    auto control = SECURITY_DESCRIPTOR_CONTROL {0};
    auto revision = DWORD {0};
    const bool protected_list =
        GetSecurityDescriptorControl(descriptor, &control, &revision) != FALSE && (control & SE_DACL_PROTECTED) != 0;
    error_code = SetNamedSecurityInfoW(const_cast<LPWSTR>(to.c_str()),
        SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION
            | (protected_list ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION),
        nullptr,
        nullptr,
        list,
        nullptr);
    LocalFree(descriptor);
    if (error_code != ERROR_SUCCESS) {
        return std::format(
            "Could not set the access rights of '{}': {}", path_to_utf8(to), windows_error_text(error_code));
    }
    const DWORD source = GetFileAttributesW(from.c_str());
    const DWORD copy = GetFileAttributesW(to.c_str());
    if (source != INVALID_FILE_ATTRIBUTES && copy != INVALID_FILE_ATTRIBUTES) {
        const DWORD wanted = (copy & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY)) | (source & FILE_ATTRIBUTE_READONLY);
        if (wanted != copy && SetFileAttributesW(to.c_str(), wanted) == FALSE) {
            return std::format(
                "Could not set the attributes of '{}': {}", path_to_utf8(to), windows_error_text(GetLastError()));
        }
    }
    return {};
}

auto entry_identity(const Path& path) -> EntryIdentity {
    const auto handle = FileHandle {CreateFileW(path.c_str(),
        0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr)};
    return handle.valid() ? file_identity_of(handle.get()) : EntryIdentity {};
}

auto remove_owned_file(const Path& path, const EntryIdentity& identity) -> std::string {
    auto detail = std::string {};
    if (entry_state(path, detail) == EntryState::Absent) {
        return {};
    }
    auto error = std::error_code {};
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error)) || error) {
        return std::format("Not removing '{}': it is no longer a regular file.", path_to_utf8(path));
    }
    const EntryIdentity current = entry_identity(path);
    if (identity.valid && (!current.valid || current.device != identity.device || current.index != identity.index)) {
        return std::format("Not removing '{}': it is no longer the file this run created.", path_to_utf8(path));
    }
    if (DeleteFileW(path.c_str()) == FALSE) {
        auto error_code = GetLastError();
        // This run created the file, and may itself have marked it read-only (a staged copy of a read-only file keeps
        // the mark). Windows will not delete a read-only file, so the mark of this file, and only this file, is lifted.
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (error_code == ERROR_ACCESS_DENIED && attributes != INVALID_FILE_ATTRIBUTES
            && (attributes & FILE_ATTRIBUTE_READONLY) != 0
            && SetFileAttributesW(path.c_str(), attributes & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY)) != FALSE) {
            if (DeleteFileW(path.c_str()) != FALSE) {
                return {};
            }
            error_code = GetLastError();
        }
        return std::format("Could not remove '{}': {}", path_to_utf8(path), windows_error_text(error_code));
    }
    return {};
}

auto remove_owned_directory(const Path& path, const EntryIdentity& identity) -> std::string {
    auto detail = std::string {};
    if (entry_state(path, detail) == EntryState::Absent) {
        return {};
    }
    const EntryIdentity current = entry_identity(path);
    if (identity.valid && (!current.valid || current.device != identity.device || current.index != identity.index)) {
        return std::format("Not removing '{}': it is no longer the directory this run created.", path_to_utf8(path));
    }
    if (RemoveDirectoryW(path.c_str()) == FALSE) {
        return std::format("Could not remove '{}': {}", path_to_utf8(path), windows_error_text(GetLastError()));
    }
    return {};
}

#else

auto publish_no_replace(const Path& staged, const Path& target) -> PublishResult {
    auto result = PublishResult {};
    if (const std::string flush_error = flush_path(staged); !flush_error.empty()) {
        result.method = "fsync";
        result.detail = flush_error;
        return result;
    }

    const int native_error = rename_no_replace_native(staged.c_str(), target.c_str(), result.method);
    if (native_error == 0) {
        result.status = PublishStatus::Published;
        result.staged_name_removed = true;
        return result;
    }
    if (native_error == EEXIST) {
        result.status = PublishStatus::TargetExists;
        result.detail = errno_text(result.method, native_error);
        return result;
    }
    if (!native_rename_unavailable(native_error)) {
        result.detail = errno_text(result.method, native_error);
        return result;
    }

    // The filesystem has no no-replace rename. link(2) never overwrites an existing name (EEXIST), so linking the
    // staged file under its final name and then dropping the staged name publishes it just as atomically.
    result.method = "link+unlink";
    if (::link(staged.c_str(), target.c_str()) != 0) {
        const int link_error = errno;
        if (link_error == EEXIST) {
            result.status = PublishStatus::TargetExists;
        } else if (link_error == EPERM || link_error == ENOTSUP || link_error == EOPNOTSUPP) {
            result.status = PublishStatus::Unsupported;
        }
        result.detail = errno_text("link", link_error) + " after " + errno_text("no-replace rename", native_error);
        return result;
    }
    result.status = PublishStatus::Published;
    if (::unlink(staged.c_str()) == 0) {
        result.staged_name_removed = true;
    } else {
        result.detail = errno_text("The target was published but the staged name could not be removed", errno);
    }
    return result;
}

auto create_file_exclusive(const Path& path, const std::string_view content) -> CreateResult {
    auto descriptor = Descriptor {::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666)};
    if (!descriptor.valid()) {
        const int error_number = errno;
        return CreateResult {
            .status = error_number == EEXIST ? CreateStatus::AlreadyExists : CreateStatus::Failed,
            .detail = errno_text("open", error_number),
        };
    }
    struct stat status {};
    const EntryIdentity identity = ::fstat(descriptor.get(), &status) == 0
        ? identity_of(status, creation_time_ns(descriptor.get(), ""))
        : EntryIdentity {};
    auto written_total = size_t {0};
    while (written_total < content.size()) {
        const ssize_t written =
            ::write(descriptor.get(), content.data() + written_total, content.size() - written_total);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) {
            return CreateResult {
                .status = CreateStatus::Failed,
                .detail = errno_text("write", errno),
                .identity = identity,
            };
        }
        written_total += static_cast<size_t>(written);
    }
    if (::fsync(descriptor.get()) != 0 && errno != EINVAL && errno != ENOTSUP) {
        return CreateResult {
            .status = CreateStatus::Failed, .detail = errno_text("fsync", errno), .identity = identity};
    }
    if (!descriptor.close()) {
        return CreateResult {
            .status = CreateStatus::Failed, .detail = errno_text("close", errno), .identity = identity};
    }
    return CreateResult {.status = CreateStatus::Created, .identity = identity};
}

auto create_directory_exclusive(const Path& path) -> CreateResult {
    if (::mkdir(path.c_str(), 0700) != 0) {
        const int error_number = errno;
        return CreateResult {
            .status = error_number == EEXIST ? CreateStatus::AlreadyExists : CreateStatus::Failed,
            .detail = errno_text("mkdir", error_number),
        };
    }
    return CreateResult {.status = CreateStatus::Created, .identity = entry_identity(path)};
}

auto copy_access_rights(const Path& from, const Path& to) -> std::string {
    auto error = std::error_code {};
    const auto rights = std::filesystem::status(from, error).permissions();
    if (error) {
        return std::format("Could not read the permissions of '{}': {}", path_to_utf8(from), error.message());
    }
    std::filesystem::permissions(to, rights, std::filesystem::perm_options::replace, error);
    if (error) {
        return std::format("Could not set the permissions of '{}': {}", path_to_utf8(to), error.message());
    }
    return {};
}

auto entry_identity(const Path& path) -> EntryIdentity {
    struct stat status {};
    return ::lstat(path.c_str(), &status) == 0 ? identity_of(status, creation_time_ns(AT_FDCWD, path.c_str()))
                                               : EntryIdentity {};
}

auto remove_owned_file(const Path& path, const EntryIdentity& identity) -> std::string {
    struct stat status {};
    if (::lstat(path.c_str(), &status) != 0) {
        return errno == ENOENT ? std::string {} : errno_text("Could not inspect " + path_to_utf8(path), errno);
    }
    if (!S_ISREG(status.st_mode)) {
        return std::format("Not removing '{}': it is no longer a regular file.", path_to_utf8(path));
    }
    if (identity.valid && !is_same_entry(entry_identity(path), identity)) {
        return std::format("Not removing '{}': it is no longer the file this run created.", path_to_utf8(path));
    }
    if (::unlink(path.c_str()) != 0 && errno != ENOENT) {
        return errno_text("Could not remove " + path_to_utf8(path), errno);
    }
    return {};
}

auto remove_owned_directory(const Path& path, const EntryIdentity& identity) -> std::string {
    struct stat status {};
    if (::lstat(path.c_str(), &status) != 0) {
        return errno == ENOENT ? std::string {} : errno_text("Could not inspect " + path_to_utf8(path), errno);
    }
    if (!S_ISDIR(status.st_mode)) {
        return std::format("Not removing '{}': it is no longer a directory.", path_to_utf8(path));
    }
    if (identity.valid && !is_same_entry(entry_identity(path), identity)) {
        return std::format("Not removing '{}': it is no longer the directory this run created.", path_to_utf8(path));
    }
    if (::rmdir(path.c_str()) != 0 && errno != ENOENT) {
        return errno_text("Could not remove " + path_to_utf8(path), errno);
    }
    return {};
}

#endif

} // namespace vidchopper
