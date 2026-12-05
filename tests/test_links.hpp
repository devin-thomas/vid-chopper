#pragma once

// Directory entries that lead somewhere else, files with more than one name, and files and folders nobody may write
// to, for the filesystem tests on POSIX and on Windows.
//
// POSIX makes these with std::filesystem and chmod. Windows makes them with its own primitives: symbolic links
// (CreateSymbolicLinkW), directory junctions (a mount point reparse point), hard links (CreateHardLinkW), the
// read-only file attribute, and a deny entry for adding files and folders in a folder's access control list. A
// scenario that needs an entry the system will not make, such as a symbolic link on a Windows account without
// Developer Mode, is reported as skipped with the reason and never counted as passed: `scenario` records the skip and
// `exit_code` ends the test with the code CTest treats as skipped (SKIP_RETURN_CODE in CMakeLists.txt).

#include "core/path_utils.hpp"
#include "test_support.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <winioctl.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace test_links {

using vidchopper::Path;

// The system or the volume refuses to make an entry a scenario needs. The scenario is skipped, not failed.
class Unavailable final : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// The exit code CTest reports as skipped.
inline constexpr auto skipped_exit_code = 77;

[[nodiscard]] inline auto skipped_scenarios() -> std::vector<std::string>& {
    static auto skipped = std::vector<std::string> {};
    return skipped;
}

// Runs one scenario and prints that it ran. A scenario that cannot be set up is printed as skipped with its reason;
// any other failure propagates and fails the test.
template <typename Body>
auto scenario(const std::string_view name, Body&& body) -> void {
    try {
        body();
        std::cout << "RAN " << name << std::endl;
    } catch (const Unavailable& refusal) {
        const std::string line = std::format("SKIPPED {}: {}", name, refusal.what());
        skipped_scenarios().push_back(line);
        std::cout << line << std::endl;
    }
}

// 0 when every scenario ran, the skipped code when any was skipped. A failure never gets here: it throws.
[[nodiscard]] inline auto exit_code() -> int {
    return skipped_scenarios().empty() ? 0 : skipped_exit_code;
}

// One way of making a link to a file or to a folder.
struct LinkKind {
    std::string name;
    // Makes `link` lead to `target`, which exists.
    std::function<auto(const Path& target, const Path& link)->void> create;
    // Makes `link` lead to `missing`, which does not exist and is not created.
    std::function<auto(const Path& missing, const Path& link)->void> create_dangling;
};

#ifdef _WIN32

[[nodiscard]] inline auto windows_message(const DWORD code) -> std::string {
    auto buffer = std::string(512, '\0');
    const DWORD length = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        code,
        0,
        buffer.data(),
        static_cast<DWORD>(buffer.size()),
        nullptr);
    buffer.resize(length);
    while (!buffer.empty() && (buffer.back() == '\n' || buffer.back() == '\r' || buffer.back() == ' ')) {
        buffer.pop_back();
    }
    return std::format("Windows error {}: {}", code, buffer);
}

// The reason a Windows error code from making a symbolic link means "this system will not do it here", or nothing
// when the error is a real failure.
[[nodiscard]] inline auto symlink_refusal(const DWORD code) -> std::optional<std::string> {
    switch (code) {
    case ERROR_PRIVILEGE_NOT_HELD:
        return "this account may not create symbolic links (Windows Developer Mode is off and the account lacks the "
               "create-symbolic-links privilege); turn on Developer Mode in Settings, System, For developers";
    case ERROR_INVALID_PARAMETER:
        return "this Windows version cannot create symbolic links without elevation";
    case ERROR_INVALID_FUNCTION:
    case ERROR_NOT_SUPPORTED:
        return "the volume does not support symbolic links";
    default:
        return std::nullopt;
    }
}

[[nodiscard]] inline auto native_absolute(const Path& path) -> std::wstring {
    return std::filesystem::absolute(path).lexically_normal().make_preferred().wstring();
}

// The test setting VIDCHOPPER_TEST_SYMLINK_ERROR=<Windows error number> makes every symbolic link request fail with
// that error, to show what a test run on a system that refuses symbolic links reports.
[[nodiscard]] inline auto forced_symlink_error() -> std::optional<DWORD> {
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, "VIDCHOPPER_TEST_SYMLINK_ERROR") != 0 || text == nullptr) {
        return std::nullopt;
    }
    const std::unique_ptr<char, decltype(&std::free)> owner {text, &std::free};
    return static_cast<DWORD>(std::strtoul(text, nullptr, 10));
}

inline auto create_symlink(const Path& target, const Path& link, const bool directory) -> void {
    auto error = DWORD {0};
    if (const std::optional<DWORD> forced = forced_symlink_error(); forced.has_value()) {
        error = *forced;
    } else {
        const DWORD flags =
            SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE | (directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0);
        if (CreateSymbolicLinkW(link.c_str(), native_absolute(target).c_str(), flags) != 0) {
            return;
        }
        error = GetLastError();
    }
    if (const std::optional<std::string> refusal = symlink_refusal(error); refusal.has_value()) {
        throw Unavailable {*refusal};
    }
    throw std::runtime_error {std::format("A symbolic link could not be created: {}", windows_message(error))};
}

// A directory junction: a directory whose reparse point is a mount point leading to another folder on a local volume.
inline auto create_junction(const Path& target, const Path& link) -> void {
    struct MountPointBuffer {
        ULONG tag;
        USHORT data_length;
        USHORT reserved;
        USHORT substitute_offset;
        USHORT substitute_length;
        USHORT print_offset;
        USHORT print_length;
        WCHAR names[1];
    };
    const std::wstring destination = native_absolute(target);
    const std::wstring substitute = L"\\??\\" + destination;
    const size_t names_bytes = (substitute.size() + 1 + destination.size() + 1) * sizeof(WCHAR);
    auto storage = std::vector<char>(offsetof(MountPointBuffer, names) + names_bytes, '\0');
    auto* buffer = reinterpret_cast<MountPointBuffer*>(storage.data());
    buffer->tag = IO_REPARSE_TAG_MOUNT_POINT;
    buffer->data_length = static_cast<USHORT>(storage.size() - offsetof(MountPointBuffer, substitute_offset));
    buffer->substitute_offset = 0;
    buffer->substitute_length = static_cast<USHORT>(substitute.size() * sizeof(WCHAR));
    buffer->print_offset = static_cast<USHORT>((substitute.size() + 1) * sizeof(WCHAR));
    buffer->print_length = static_cast<USHORT>(destination.size() * sizeof(WCHAR));
    std::copy(substitute.begin(), substitute.end(), buffer->names);
    std::copy(destination.begin(), destination.end(), buffer->names + substitute.size() + 1);

    if (CreateDirectoryW(link.c_str(), nullptr) == 0) {
        throw std::runtime_error {
            std::format("A junction folder could not be created: {}", windows_message(GetLastError()))};
    }
    const HANDLE handle = CreateFileW(link.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    auto error = DWORD {0};
    if (handle == INVALID_HANDLE_VALUE) {
        error = GetLastError();
    } else {
        auto returned = DWORD {0};
        if (DeviceIoControl(handle,
                FSCTL_SET_REPARSE_POINT,
                storage.data(),
                static_cast<DWORD>(storage.size()),
                nullptr,
                0,
                &returned,
                nullptr)
            == 0) {
            error = GetLastError();
        }
        CloseHandle(handle);
    }
    if (error != 0) {
        RemoveDirectoryW(link.c_str());
        if (error == ERROR_INVALID_FUNCTION || error == ERROR_NOT_SUPPORTED) {
            throw Unavailable {"the volume does not support directory junctions"};
        }
        throw std::runtime_error {std::format("A junction could not be created: {}", windows_message(error))};
    }
}

inline auto create_hard_link(const Path& existing, const Path& link) -> void {
    if (CreateHardLinkW(link.c_str(), existing.c_str(), nullptr) != 0) {
        return;
    }
    const DWORD error = GetLastError();
    if (error == ERROR_INVALID_FUNCTION || error == ERROR_NOT_SUPPORTED) {
        throw Unavailable {"the volume does not support hard links"};
    }
    throw std::runtime_error {std::format("A hard link could not be created: {}", windows_message(error))};
}

[[nodiscard]] inline auto file_symlink_kind() -> LinkKind {
    return LinkKind {.name = "symbolic link to a file",
        .create = [](const Path& target, const Path& link) { create_symlink(target, link, false); },
        .create_dangling = [](const Path& missing, const Path& link) { create_symlink(missing, link, false); }};
}

[[nodiscard]] inline auto directory_symlink_kind() -> LinkKind {
    return LinkKind {.name = "symbolic link to a folder",
        .create = [](const Path& target, const Path& link) { create_symlink(target, link, true); },
        .create_dangling = [](const Path& missing, const Path& link) { create_symlink(missing, link, true); }};
}

[[nodiscard]] inline auto junction_kind() -> LinkKind {
    return LinkKind {.name = "directory junction",
        .create = [](const Path& target, const Path& link) { create_junction(target, link); },
        .create_dangling =
            [](const Path& missing, const Path& link) {
                // A junction can only be made on an existing folder, so the folder it leads to is removed afterwards.
                std::filesystem::create_directories(missing);
                create_junction(missing, link);
                std::filesystem::remove(missing);
            }};
}

// The ways this platform has of making a folder that stands for another folder.
[[nodiscard]] inline auto directory_links() -> std::vector<LinkKind> {
    return {directory_symlink_kind(), junction_kind()};
}

// The security identifier of the account running the test, as text.
[[nodiscard]] inline auto current_user_sid_text() -> std::string {
    auto token = HANDLE {nullptr};
    test_support::expect_true(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) != 0, "process token");
    auto size = DWORD {0};
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    auto user = std::vector<char>(size);
    test_support::expect_true(GetTokenInformation(token, TokenUser, user.data(), size, &size) != 0, "token user");
    CloseHandle(token);
    auto* text = static_cast<LPSTR>(nullptr);
    test_support::expect_true(
        ConvertSidToStringSidA(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, &text) != 0, "sid text");
    auto sid = std::string {text};
    LocalFree(text);
    return sid;
}

// Makes the file private to the account running the test: an access list that does not inherit anything and has one
// entry, for this account. The Windows form of mode 0600.
inline auto make_private_to_current_user(const Path& file) -> void {
    auto token = HANDLE {nullptr};
    test_support::expect_true(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) != 0, "process token");
    auto size = DWORD {0};
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    auto user = std::vector<char>(size);
    test_support::expect_true(GetTokenInformation(token, TokenUser, user.data(), size, &size) != 0, "token user");
    CloseHandle(token);
    auto allow = EXPLICIT_ACCESSW {};
    allow.grfAccessPermissions = FILE_ALL_ACCESS;
    allow.grfAccessMode = SET_ACCESS;
    allow.grfInheritance = NO_INHERITANCE;
    allow.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    allow.Trustee.TrusteeType = TRUSTEE_IS_USER;
    allow.Trustee.ptstrName = static_cast<LPWSTR>(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid);
    auto list = static_cast<PACL>(nullptr);
    test_support::expect_eq(
        SetEntriesInAclW(1, &allow, nullptr, &list), static_cast<DWORD>(ERROR_SUCCESS), "access list");
    const DWORD error = SetNamedSecurityInfoW(const_cast<LPWSTR>(file.c_str()),
        SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        nullptr,
        nullptr,
        list,
        nullptr);
    LocalFree(list);
    test_support::expect_eq(error, static_cast<DWORD>(ERROR_SUCCESS), "the file's access list can be set");
}

// The accounts and groups the file's access list gives access to, as security identifier text, sorted.
[[nodiscard]] inline auto principals_with_access(const Path& file) -> std::vector<std::string> {
    auto descriptor = PSECURITY_DESCRIPTOR {nullptr};
    auto list = static_cast<PACL>(nullptr);
    test_support::expect_eq(
        GetNamedSecurityInfoW(
            file.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list, nullptr, &descriptor),
        static_cast<DWORD>(ERROR_SUCCESS),
        "the file's access list can be read");
    auto principals = std::vector<std::string> {};
    for (DWORD index = 0; list != nullptr && index < list->AceCount; ++index) {
        auto* entry = static_cast<void*>(nullptr);
        test_support::expect_true(GetAce(list, index, &entry) != 0, "an entry of the access list");
        const auto* header = static_cast<const ACE_HEADER*>(entry);
        if (header->AceType == ACCESS_ALLOWED_ACE_TYPE) {
            auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(entry);
            auto* text = static_cast<LPSTR>(nullptr);
            test_support::expect_true(
                ConvertSidToStringSidA(reinterpret_cast<PSID>(&allowed->SidStart), &text) != 0, "sid");
            principals.emplace_back(text);
            LocalFree(text);
        }
    }
    LocalFree(descriptor);
    std::ranges::sort(principals);
    return principals;
}

#else

inline auto create_hard_link(const Path& existing, const Path& link) -> void {
    std::filesystem::create_hard_link(existing, link);
}

[[nodiscard]] inline auto file_symlink_kind() -> LinkKind {
    return LinkKind {.name = "symbolic link to a file",
        .create = [](const Path& target, const Path& link) { std::filesystem::create_symlink(target, link); },
        .create_dangling = [](const Path& missing,
                               const Path& link) { std::filesystem::create_symlink(missing, link); }};
}

[[nodiscard]] inline auto directory_symlink_kind() -> LinkKind {
    return LinkKind {.name = "symbolic link to a folder",
        .create = [](const Path& target, const Path& link) { std::filesystem::create_directory_symlink(target, link); },
        .create_dangling = [](const Path& missing,
                               const Path& link) { std::filesystem::create_directory_symlink(missing, link); }};
}

[[nodiscard]] inline auto directory_links() -> std::vector<LinkKind> {
    return {directory_symlink_kind()};
}

#endif

// Every way this platform has of making an entry that leads to a file or folder that is not there.
[[nodiscard]] inline auto dangling_links() -> std::vector<LinkKind> {
    auto kinds = std::vector<LinkKind> {file_symlink_kind()};
    for (LinkKind& kind : directory_links()) {
        kinds.push_back(std::move(kind));
    }
    return kinds;
}

// A folder nobody may add files or folders to, as far as this account is concerned: mode 0555 on POSIX, and a deny
// entry for adding files and folders in the folder's access control list on Windows (the read-only attribute of a
// Windows folder does not stop anything being added to it). Restored when destroyed. Throws Unavailable when the
// restriction has no effect on this account, which is how a folder behaves for root.
class UnwritableFolder final {
public:
    explicit UnwritableFolder(Path folder)
        : folder_ {std::move(folder)} {
        restrict_folder();
        // Whether it holds is checked, never assumed.
        const Path probe = folder_ / "probe-that-must-not-be-created";
        auto stream = std::ofstream {probe};
        if (stream.is_open()) {
            stream.close();
            std::filesystem::remove(probe);
            restore();
            throw Unavailable {"the folder restriction does not stop this account writing there"};
        }
    }
    UnwritableFolder(const UnwritableFolder&) = delete;
    auto operator=(const UnwritableFolder&) -> UnwritableFolder& = delete;
    ~UnwritableFolder() {
        restore();
    }

private:
    Path folder_;
#ifdef _WIN32
    PSECURITY_DESCRIPTOR descriptor_ {nullptr};
    PACL original_ {nullptr};
    bool applied_ {false};

    auto restrict_folder() -> void {
        auto error = GetNamedSecurityInfoW(folder_.c_str(),
            SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION,
            nullptr,
            nullptr,
            &original_,
            nullptr,
            &descriptor_);
        test_support::expect_eq(error, static_cast<DWORD>(ERROR_SUCCESS), "the folder's access list can be read");
        auto token = HANDLE {nullptr};
        test_support::expect_true(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) != 0, "process token");
        auto size = DWORD {0};
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        auto user = std::vector<char>(size);
        test_support::expect_true(GetTokenInformation(token, TokenUser, user.data(), size, &size) != 0, "token user");
        CloseHandle(token);
        auto deny = EXPLICIT_ACCESSW {};
        deny.grfAccessPermissions = FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY;
        deny.grfAccessMode = DENY_ACCESS;
        deny.grfInheritance = NO_INHERITANCE;
        deny.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        deny.Trustee.TrusteeType = TRUSTEE_IS_USER;
        deny.Trustee.ptstrName = static_cast<LPWSTR>(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid);
        auto restricted = static_cast<PACL>(nullptr);
        error = SetEntriesInAclW(1, &deny, original_, &restricted);
        test_support::expect_eq(error, static_cast<DWORD>(ERROR_SUCCESS), "the deny entry can be built");
        error = SetNamedSecurityInfoW(const_cast<LPWSTR>(folder_.c_str()),
            SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION,
            nullptr,
            nullptr,
            restricted,
            nullptr);
        LocalFree(restricted);
        if (error != ERROR_SUCCESS) {
            LocalFree(descriptor_);
            descriptor_ = nullptr;
            throw Unavailable {std::format("the folder's access list cannot be changed: {}", windows_message(error))};
        }
        applied_ = true;
    }

    auto restore() noexcept -> void {
        if (applied_) {
            SetNamedSecurityInfoW(const_cast<LPWSTR>(folder_.c_str()),
                SE_FILE_OBJECT,
                DACL_SECURITY_INFORMATION,
                nullptr,
                nullptr,
                original_,
                nullptr);
            applied_ = false;
        }
        if (descriptor_ != nullptr) {
            LocalFree(descriptor_);
            descriptor_ = nullptr;
        }
    }
#else
    bool applied_ {false};

    auto restrict_folder() -> void {
        if (::geteuid() == 0) {
            throw Unavailable {"running as root, whom folder permissions do not restrict"};
        }
        std::filesystem::create_directories(folder_);
        ::chmod(folder_.c_str(), 0555);
        applied_ = true;
    }

    auto restore() noexcept -> void {
        if (applied_) {
            ::chmod(folder_.c_str(), 0755);
            applied_ = false;
        }
    }
#endif
};

// A file that is marked read-only: mode 0444 on POSIX, the read-only attribute on Windows. Restored when destroyed.
class ReadOnlyFile final {
public:
    explicit ReadOnlyFile(Path file)
        : file_ {std::move(file)} {
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(file_.c_str());
        test_support::expect_true(attributes != INVALID_FILE_ATTRIBUTES, "the file exists");
        test_support::expect_true(
            SetFileAttributesW(file_.c_str(), attributes | FILE_ATTRIBUTE_READONLY) != 0, "mark read-only");
#else
        ::chmod(file_.c_str(), 0444);
#endif
    }
    ReadOnlyFile(const ReadOnlyFile&) = delete;
    auto operator=(const ReadOnlyFile&) -> ReadOnlyFile& = delete;
    ~ReadOnlyFile() {
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(file_.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES) {
            SetFileAttributesW(file_.c_str(), attributes & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY));
        }
#else
        ::chmod(file_.c_str(), 0644);
#endif
    }

    // Whether the file still carries the mark.
    [[nodiscard]] auto marked() const -> bool {
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(file_.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0;
#else
        struct stat status {};
        return ::stat(file_.c_str(), &status) == 0 && (status.st_mode & 0222) == 0;
#endif
    }

private:
    Path file_;
};

} // namespace test_links
