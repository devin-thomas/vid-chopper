#pragma once

#include "core/types.hpp"

#include <string>
#include <string_view>

namespace vidchopper::mcp {

enum class CreateFileStatus : u8 {
    Created = 0,
    // Something already exists at the path: a file, a directory or a link, even a dangling one.
    AlreadyExists = 1,
    ParentMissing = 2,
    PermissionDenied = 3,
    IoError = 4,
};

struct CreateFileResult {
    CreateFileStatus status {CreateFileStatus::IoError};
    // The operating system's explanation for any status other than Created.
    std::string message;

    [[nodiscard]] auto ok() const noexcept -> bool {
        return status == CreateFileStatus::Created;
    }
};

// Creates a new file holding `contents`, or fails. It uses the operating system's exclusive create (O_EXCL on
// POSIX, CREATE_NEW on Windows), so an existing file, directory or link is never opened, truncated or replaced,
// and there is no window between a check and the create. If the write fails after the create, the file this call
// made is removed again; nothing else is ever deleted.
//
// This is the interim writer for save_chapter_file. VIDMCP-003 owns the shared create-only publication
// primitives; when that branch lands, this call moves onto them.
[[nodiscard]] auto create_file_exclusive(const Path& path, std::string_view contents) -> CreateFileResult;

} // namespace vidchopper::mcp
