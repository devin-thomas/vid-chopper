#include "mcp/exclusive_file.hpp"

#include <cerrno>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace vidchopper::mcp {

#ifdef _WIN32

namespace {

[[nodiscard]] auto windows_status(const DWORD code) -> CreateFileStatus {
    if (code == ERROR_FILE_EXISTS || code == ERROR_ALREADY_EXISTS) {
        return CreateFileStatus::AlreadyExists;
    }
    if (code == ERROR_PATH_NOT_FOUND || code == ERROR_FILE_NOT_FOUND) {
        return CreateFileStatus::ParentMissing;
    }
    if (code == ERROR_ACCESS_DENIED || code == ERROR_WRITE_PROTECT || code == ERROR_SHARING_VIOLATION) {
        return CreateFileStatus::PermissionDenied;
    }
    return CreateFileStatus::IoError;
}

} // namespace

auto create_file_exclusive(const Path& path, const std::string_view contents) -> CreateFileResult {
    const HANDLE handle =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        return CreateFileResult {
            .status = windows_status(code),
            .message = "Windows error " + std::to_string(code),
        };
    }

    auto offset = size_t {0};
    auto failed = false;
    while (offset < contents.size()) {
        DWORD written = 0;
        const auto request = static_cast<DWORD>(contents.size() - offset);
        if (WriteFile(handle, contents.data() + offset, request, &written, nullptr) == FALSE || written == 0) {
            failed = true;
            break;
        }
        offset += written;
    }
    if (!failed && FlushFileBuffers(handle) == FALSE) {
        failed = true;
    }
    const DWORD write_error = failed ? GetLastError() : 0;
    CloseHandle(handle);
    if (failed) {
        DeleteFileW(path.c_str());
        return CreateFileResult {
            .status = CreateFileStatus::IoError,
            .message = "Windows error " + std::to_string(write_error) + " while writing",
        };
    }
    return CreateFileResult {.status = CreateFileStatus::Created};
}

#else

namespace {

[[nodiscard]] auto posix_status(const int code) -> CreateFileStatus {
    if (code == EEXIST) {
        return CreateFileStatus::AlreadyExists;
    }
    if (code == ENOENT || code == ENOTDIR) {
        return CreateFileStatus::ParentMissing;
    }
    if (code == EACCES || code == EPERM || code == EROFS) {
        return CreateFileStatus::PermissionDenied;
    }
    return CreateFileStatus::IoError;
}

} // namespace

auto create_file_exclusive(const Path& path, const std::string_view contents) -> CreateFileResult {
    const int descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (descriptor < 0) {
        const int code = errno;
        return CreateFileResult {.status = posix_status(code), .message = std::strerror(code)};
    }

    auto offset = size_t {0};
    auto failed = false;
    auto write_error = 0;
    while (offset < contents.size()) {
        const ssize_t written = ::write(descriptor, contents.data() + offset, contents.size() - offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            failed = true;
            write_error = errno;
            break;
        }
        offset += static_cast<size_t>(written);
    }
    if (!failed && ::fsync(descriptor) != 0) {
        failed = true;
        write_error = errno;
    }
    ::close(descriptor);
    if (failed) {
        // This call created the file a moment ago with O_EXCL, so it is ours to remove.
        ::unlink(path.c_str());
        return CreateFileResult {
            .status = CreateFileStatus::IoError,
            .message = std::string {std::strerror(write_error)} + " while writing",
        };
    }
    return CreateFileResult {.status = CreateFileStatus::Created};
}

#endif

} // namespace vidchopper::mcp
