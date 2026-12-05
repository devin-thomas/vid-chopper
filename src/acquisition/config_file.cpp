#include "acquisition/config_file.hpp"

#include "core/path_utils.hpp"
#include "services/safe_filesystem.hpp"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace vidchopper {

namespace {

[[nodiscard]] auto read_all(const Path& path, std::string& text) -> bool {
    auto stream = std::ifstream {path, std::ios::binary};
    if (!stream) {
        return false;
    }
    text.assign(std::istreambuf_iterator<char> {stream}, std::istreambuf_iterator<char> {});
    return !stream.bad();
}

[[nodiscard]] auto sibling(const Path& target, const std::string& suffix) -> Path {
    return target.parent_path() / (path_to_utf8(target.filename()) + suffix);
}

} // namespace

auto read_config_file(const Path& path) -> ConfigFileRead {
    auto result = ConfigFileRead {.resolved_path = path};
    auto error = std::error_code {};
    const std::filesystem::file_status status = std::filesystem::status(path, error);
    if (status.type() == std::filesystem::file_type::not_found) {
        // Something is there that leads nowhere: a symbolic link, or on Windows a junction.
        auto detail = std::string {};
        if (entry_state(path, detail) == EntryState::Present) {
            result.error = "The path is a link to a file that does not exist.";
            return result;
        }
        result.ok = true;
        return result;
    }
    if (error || status.type() != std::filesystem::file_type::regular) {
        result.error = "The path is not a regular file.";
        return result;
    }
    const u64 size = std::filesystem::file_size(path, error);
    if (error || size > maximum_config_file_bytes) {
        result.error = "The file is too large to read as client configuration.";
        return result;
    }
    if (!read_all(path, result.text)) {
        result.error = "The file could not be read.";
        return result;
    }
    const Path resolved = std::filesystem::canonical(path, error);
    result.resolved_path = error ? path : resolved;
    result.exists = true;
    result.ok = true;
    return result;
}

auto create_config_backup(const Path& target, const std::string& original) -> ConfigBackup {
    const auto stamp =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    for (auto attempt = 0; attempt < 4; ++attempt) {
        const Path candidate = sibling(target, std::format(".vidchopper-backup-{}-{}", stamp, random_hex(3)));
        const CreateResult created = create_file_exclusive(candidate, original);
        if (created.status == CreateStatus::Created) {
            // The backup holds the same content, so it gets the same access rights.
            static_cast<void>(copy_access_rights(target, candidate));
            return ConfigBackup {.ok = true, .path = candidate};
        }
        if (created.status == CreateStatus::Failed) {
            return ConfigBackup {.error = "Could not create the backup: " + created.detail};
        }
    }
    return ConfigBackup {.error = "Could not find an unused backup name."};
}

auto write_config_file(const Path& path,
    const bool existed,
    const std::string& original,
    const std::string& new_text) -> ConfigWriteResult {
    const ConfigFileRead current = read_config_file(path);
    if (!current.ok) {
        return ConfigWriteResult {.error = current.error};
    }
    if (current.exists != existed || current.text != original) {
        return ConfigWriteResult {
            .status = ConfigWriteStatus::Changed, .error = "The file changed while it was being edited."};
    }
    const Path target = current.resolved_path;
    auto error = std::error_code {};

    if (!existed) {
        std::filesystem::create_directories(target.parent_path(), error);
        if (error) {
            return ConfigWriteResult {.error = "Could not create the folder: " + error.message()};
        }
        const CreateResult created = create_file_exclusive(target, new_text);
        if (created.status == CreateStatus::AlreadyExists) {
            return ConfigWriteResult {
                .status = ConfigWriteStatus::Changed, .error = "The file appeared while it was being created."};
        }
        if (created.status != CreateStatus::Created) {
            return ConfigWriteResult {.error = "Could not create the file: " + created.detail};
        }
        return ConfigWriteResult {.status = ConfigWriteStatus::Written, .written_path = target};
    }

    const ConfigBackup copy = create_config_backup(target, original);
    if (!copy.ok) {
        return ConfigWriteResult {.error = copy.error};
    }
    const Path backup = copy.path;
    const auto original_permissions = std::filesystem::status(target, error).permissions();
    const EntryIdentity backup_identity = entry_identity(backup);

    const Path temporary = sibling(target, ".vidchopper-tmp-" + random_hex(8));
    const CreateResult staged = create_file_exclusive(temporary, new_text);
    const auto discard = [&]() -> void {
        if (staged.status == CreateStatus::Created) {
            static_cast<void>(remove_owned_file(temporary, staged.identity));
        }
    };
    if (staged.status != CreateStatus::Created) {
        static_cast<void>(remove_owned_file(backup, backup_identity));
        return ConfigWriteResult {.error = "Could not stage the new file: " + staged.detail};
    }
    static_cast<void>(copy_access_rights(target, temporary));

    // The last check before the rename: a client that rewrote the file meanwhile wins, and nothing is lost.
    std::string latest;
    if (!read_all(target, latest) || latest != original) {
        discard();
        static_cast<void>(remove_owned_file(backup, backup_identity));
        return ConfigWriteResult {
            .status = ConfigWriteStatus::Changed, .error = "The file changed while it was being edited."};
    }
    std::filesystem::rename(temporary, target, error);
    if (error) {
        discard();
        auto message = "Could not replace the file: " + error.message();
        if ((original_permissions & std::filesystem::perms::owner_write) == std::filesystem::perms::none) {
            message += " The file is marked read-only, and it was left as it was.";
        }
        return ConfigWriteResult {.error = std::move(message), .backup_path = backup};
    }
    return ConfigWriteResult {.status = ConfigWriteStatus::Written, .written_path = target, .backup_path = backup};
}

} // namespace vidchopper
