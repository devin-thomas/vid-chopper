#pragma once

#include "core/types.hpp"

#include <string>
#include <string_view>

namespace vidchopper {

// Native create-only filesystem primitives. Nothing here can replace or truncate an existing directory entry:
// a target that already exists is reported, never overwritten.

enum class PublishStatus : u8 {
    Published = 0,
    TargetExists = 1,
    // The filesystem offers neither a no-replace rename nor hard links. Publication fails closed.
    Unsupported = 2,
    Failed = 3,
};

struct PublishResult {
    PublishStatus status {PublishStatus::Failed};
    // The native operation used, for example "renameat2(RENAME_NOREPLACE)" or "link+unlink".
    std::string method;
    std::string detail;
    // False when the staged name could not be removed after the target was created (link+unlink only).
    bool staged_name_removed {false};

    [[nodiscard]] auto published() const noexcept -> bool;
};

// Atomically gives the file at `staged` the name `target` only if `target` does not exist, whatever its type,
// including a dangling symbolic link. `staged` and `target` must be on the same volume. The staged file is
// flushed to disk first.
[[nodiscard]] auto publish_no_replace(const Path& staged, const Path& target) -> PublishResult;

enum class CreateStatus : u8 {
    Created = 0,
    AlreadyExists = 1,
    Failed = 2,
};

// Identifies a directory entry this process created, so cleanup can prove it still removes the same entry.
struct EntryIdentity {
    u64 device {0};
    u64 index {0};
    // Linux only, 0 when unknown. Linux can give a deleted file's index to the next new file, which has a later time.
    u64 creation_time_ns {0};
    bool valid {false};
};

struct CreateResult {
    CreateStatus status {CreateStatus::Failed};
    std::string detail;
    EntryIdentity identity;
};

// Creates a new regular file that must not exist (O_EXCL / CREATE_NEW, never following a final symbolic link),
// writes `content`, flushes it to disk and closes it.
[[nodiscard]] auto create_file_exclusive(const Path& path, std::string_view content) -> CreateResult;

// Creates a new private directory (owner-only access on POSIX) that must not exist.
[[nodiscard]] auto create_directory_exclusive(const Path& path) -> CreateResult;

// Removes a regular file this process created. Refuses (returns an explanation) when the entry is no longer a
// regular file, or no longer the entry that was created. Empty string means removed or already gone.
[[nodiscard]] auto remove_owned_file(const Path& path, const EntryIdentity& identity) -> std::string;

// Removes a directory this process created, without recursion. Fails when it is not empty.
[[nodiscard]] auto remove_owned_directory(const Path& path, const EntryIdentity& identity) -> std::string;

enum class EntryState : u8 {
    Absent = 0,
    Present = 1,
    Unknown = 2,
};

// Whether any directory entry exists at `path`, without following a final symbolic link: a dangling link, a
// directory and a file all count as present.
[[nodiscard]] auto entry_state(const Path& path, std::string& detail) -> EntryState;

// Identity of the entry at `path` without following a final symbolic link (invalid when absent).
[[nodiscard]] auto entry_identity(const Path& path) -> EntryIdentity;

// Gives `to` the access rights `from` has, so a copy of a private file is as private as the file: the permission bits
// on POSIX; on Windows the access control list, with whether it inherits, and the read-only mark. Returns an
// explanation when the rights could not be copied (the copy then has the rights its folder gives new files).
[[nodiscard]] auto copy_access_rights(const Path& from, const Path& to) -> std::string;

// Random lowercase hexadecimal text from the operating system's entropy source, 2 characters per byte.
[[nodiscard]] auto random_hex(size_t byte_count) -> std::string;

// Lowercase form used for case-insensitive collision keys on every platform.
[[nodiscard]] auto folded_name(const Path& path) -> std::string;

} // namespace vidchopper
