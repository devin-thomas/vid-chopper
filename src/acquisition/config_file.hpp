#pragma once

#include "core/types.hpp"

#include <string>

namespace vidchopper {

// Reading and replacing a client's configuration file without losing what is in it. Registration is not a media
// export, so the create-only publication of exports does not apply: the file must be replaced. The replacement is
// as safe as the platform allows: a create-only backup first, then a new file written beside the original with
// the original's permissions, checked against the bytes that were read, and moved over the original in one
// rename.

struct ConfigFileRead {
    bool ok {false};
    bool exists {false};
    std::string text;
    // The file the path leads to when the path is a symbolic link, so a link into a dotfiles repository keeps
    // pointing there.
    Path resolved_path;
    std::string error;
};

// Largest configuration file read. It stops a device or a runaway file from filling memory; real client
// configuration is kilobytes.
inline constexpr auto maximum_config_file_bytes = u64 {64} * 1024 * 1024;

[[nodiscard]] auto read_config_file(const Path& path) -> ConfigFileRead;

enum class ConfigWriteStatus : u8 {
    Written = 0,
    // The file is not what was read: another program changed it. Nothing was written. Try again.
    Changed = 1,
    Failed = 2,
};

struct ConfigWriteResult {
    ConfigWriteStatus status {ConfigWriteStatus::Failed};
    std::string error;
    Path written_path;
    // The create-only copy of the original, empty when the file did not exist before.
    Path backup_path;
};

// A create-only copy of a file beside it, with the same access rights. Used before a client's own command line
// rewrites its file.
struct ConfigBackup {
    bool ok {false};
    Path path;
    std::string error;
};

[[nodiscard]] auto create_config_backup(const Path& target, const std::string& original) -> ConfigBackup;

// Writes `new_text` over the file whose text was `original` (when `existed`) or creates it (when not).
[[nodiscard]] auto write_config_file(
    const Path& path, bool existed, const std::string& original, const std::string& new_text) -> ConfigWriteResult;

} // namespace vidchopper
