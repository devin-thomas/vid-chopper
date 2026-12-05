#include "acquisition/config_file.hpp"
#include "acquisition_test_support.hpp"

#include <filesystem>
#include <string>

using namespace vidchopper;
using acq_test::TempDir;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

auto creates_a_missing_file() -> void {
    TempDir directory {"create"};
    const Path file = directory.path() / "new folder" / "config.json";
    const ConfigFileRead read = read_config_file(file);
    test_support::expect_true(read.ok && !read.exists, "a missing file reads as absent");
    const ConfigWriteResult written = write_config_file(file, false, "", "{}\n");
    test_support::expect_true(written.status == ConfigWriteStatus::Written, "created: " + written.error);
    test_support::expect_true(written.backup_path.empty(), "nothing to back up");
    test_support::expect_eq(read_file(file), std::string {"{}\n"}, "content");
    // A second create is refused: the file now exists, so what was read is stale.
    const ConfigWriteResult second = write_config_file(file, false, "", "other");
    test_support::expect_true(second.status == ConfigWriteStatus::Changed, "an existing file is never created over");
    test_support::expect_eq(read_file(file), std::string {"{}\n"}, "unchanged");
}

auto replaces_with_a_backup() -> void {
    TempDir directory {"replace"};
    const Path file = directory.path() / "config.toml";
    write_file(file, "before\n");
#ifndef _WIN32
    std::filesystem::permissions(file,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
#endif
    const ConfigWriteResult written = write_config_file(file, true, "before\n", "after\n");
    test_support::expect_true(written.status == ConfigWriteStatus::Written, "written: " + written.error);
    test_support::expect_eq(read_file(file), std::string {"after\n"}, "new content");
    test_support::expect_eq(
        read_file(written.backup_path), std::string {"before\n"}, "the backup holds the original bytes");
    test_support::expect_true(
        path_to_utf8(written.backup_path.filename()).starts_with("config.toml.vidchopper-backup-"), "backup name");
    const auto names = acq_test::names_in(directory.path());
    test_support::expect_eq(names.size(), size_t {2}, "only the file and its backup remain; the staging file is gone");
#ifndef _WIN32
    const auto mode = std::filesystem::status(file).permissions();
    test_support::expect_true((mode & (std::filesystem::perms::group_all | std::filesystem::perms::others_all))
            == std::filesystem::perms::none,
        "permissions are kept on the file");
    const auto backup_mode = std::filesystem::status(written.backup_path).permissions();
    test_support::expect_true((backup_mode & (std::filesystem::perms::group_all | std::filesystem::perms::others_all))
            == std::filesystem::perms::none,
        "and on the backup");
#endif
}

auto refuses_a_changed_file() -> void {
    TempDir directory {"changed"};
    const Path file = directory.path() / "config.json";
    write_file(file, "one");
    const ConfigWriteResult written = write_config_file(file, true, "stale", "two");
    test_support::expect_true(
        written.status == ConfigWriteStatus::Changed, "a file that is not what was read is not replaced");
    test_support::expect_eq(read_file(file), std::string {"one"}, "left alone");
    test_support::expect_eq(
        acq_test::names_in(directory.path()).size(), size_t {1}, "no backup or staging file is left");
}

auto keeps_a_symbolic_link() -> void {
#ifndef _WIN32
    TempDir directory {"link"};
    const Path real = directory.path() / "dotfiles" / "config.json";
    write_file(real, "linked\n");
    const Path link = directory.path() / "config.json";
    std::filesystem::create_symlink(real, link);
    const ConfigFileRead read = read_config_file(link);
    const ConfigWriteResult written = write_config_file(link, true, read.text, "edited\n");
    test_support::expect_true(written.status == ConfigWriteStatus::Written, "written through the link");
    test_support::expect_true(std::filesystem::is_symlink(link), "the link is still a link");
    test_support::expect_eq(read_file(real), std::string {"edited\n"}, "the target was edited");
    test_support::expect_true(
        std::filesystem::exists(written.backup_path.parent_path() / written.backup_path.filename())
            && written.backup_path.parent_path() == real.parent_path(),
        "the backup sits beside the real file");

    const Path dangling = directory.path() / "dangling.json";
    std::filesystem::create_symlink(directory.path() / "nowhere", dangling);
    test_support::expect_true(!read_config_file(dangling).ok, "a dangling link is refused");
#endif
}

auto refuses_odd_paths() -> void {
    TempDir directory {"odd"};
    test_support::expect_true(!read_config_file(directory.path()).ok, "a directory is not a configuration file");
    const Path big = directory.path() / "big.json";
    write_file(big, "{}");
    test_support::expect_true(read_config_file(big).ok, "a small file is read");
}

} // namespace

auto main() -> int {
    creates_a_missing_file();
    replaces_with_a_backup();
    refuses_a_changed_file();
    keeps_a_symbolic_link();
    refuses_odd_paths();
    return 0;
}
