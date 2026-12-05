#include "acquisition/config_file.hpp"
#include "acquisition_test_support.hpp"
#include "test_links.hpp"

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

#ifdef _WIN32

// The Windows counterpart of the permissions check above: a file that is private to its owner stays private, and so
// does its backup. Windows keeps who may open a file in its access list, not in mode bits.
auto keeps_who_may_open_the_file() -> void {
    TempDir directory {"private"};
    const Path file = directory.path() / "config.toml";
    write_file(file, "before\n");
    test_links::make_private_to_current_user(file);
    const std::vector<std::string> before = test_links::principals_with_access(file);
    test_support::expect_eq(
        before, std::vector<std::string> {test_links::current_user_sid_text()}, "setup: only the owner");
    const ConfigWriteResult written = write_config_file(file, true, "before\n", "after\n");
    test_support::expect_true(written.status == ConfigWriteStatus::Written, "written: " + written.error);
    test_support::expect_eq(read_file(file), std::string {"after\n"}, "new content");
    test_support::expect_eq(test_links::principals_with_access(file), before, "the file is still private to its owner");
    test_support::expect_eq(test_links::principals_with_access(written.backup_path), before, "and so is the backup");
}

// The read-only mark is the owner's way of saying "leave this file alone", and Windows will not replace a file that
// carries it. It is reported with that reason, and nothing is left behind but the backup that was announced.
auto leaves_a_read_only_file_alone() -> void {
    TempDir directory {"read-only"};
    const Path file = directory.path() / "config.toml";
    write_file(file, "before\n");
    const test_links::ReadOnlyFile marked {file};
    const ConfigWriteResult written = write_config_file(file, true, "before\n", "after\n");
    test_support::expect_true(written.status != ConfigWriteStatus::Written, "a read-only file is not replaced");
    test_support::expect_eq(read_file(file), std::string {"before\n"}, "its bytes are unchanged");
    test_support::expect_true(marked.marked(), "and it is still read-only");
    test_support::expect_true(
        written.error.find("read-only") != std::string::npos, "the refusal says why: " + written.error);
    test_support::expect_eq(acq_test::names_in(directory.path()).size(),
        size_t {2},
        "only the file and the backup of it remain; the staged copy is gone");
}

#endif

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
    test_links::scenario("a symbolic link to the file", []() -> void {
        TempDir directory {"link"};
        const Path real = directory.path() / "dotfiles" / "config.json";
        write_file(real, "linked\n");
        const Path link = directory.path() / "config.json";
        test_links::file_symlink_kind().create(real, link);
        const ConfigFileRead read = read_config_file(link);
        const ConfigWriteResult written = write_config_file(link, true, read.text, "edited\n");
        test_support::expect_true(written.status == ConfigWriteStatus::Written, "written through the link");
        test_support::expect_true(std::filesystem::is_symlink(link), "the link is still a link");
        test_support::expect_eq(read_file(real), std::string {"edited\n"}, "the target was edited");
        test_support::expect_true(
            std::filesystem::exists(written.backup_path.parent_path() / written.backup_path.filename())
                && written.backup_path.parent_path() == real.parent_path(),
            "the backup sits beside the real file");
    });

    // A folder that is a link (a symbolic link, and on Windows a junction) holds the file: the real file is edited.
    auto folder_number = 0;
    for (const test_links::LinkKind& kind : test_links::directory_links()) {
        test_links::scenario("the file reached through a " + kind.name, [&]() -> void {
            TempDir directory {"folder-link" + std::to_string(++folder_number)};
            const Path real = directory.path() / "dotfiles" / "config.json";
            write_file(real, "linked\n");
            const Path folder = directory.path() / "config folder";
            kind.create(real.parent_path(), folder);
            const ConfigFileRead read = read_config_file(folder / "config.json");
            test_support::expect_true(read.ok && read.exists, "the file is read through the folder link");
            const ConfigWriteResult written = write_config_file(folder / "config.json", true, read.text, "edited\n");
            test_support::expect_true(written.status == ConfigWriteStatus::Written, "written: " + written.error);
            test_support::expect_eq(read_file(real), std::string {"edited\n"}, "the real file was edited");
            test_support::expect_eq(acq_test::names_in(real.parent_path()).size(),
                size_t {2},
                "only the file and its backup sit in the real folder");
        });
    }

    // A link that leads nowhere is refused, never created through.
    auto dangling_number = 0;
    for (const test_links::LinkKind& kind : test_links::dangling_links()) {
        test_links::scenario("a dangling " + kind.name, [&]() -> void {
            TempDir directory {"dangling" + std::to_string(++dangling_number)};
            const Path dangling = directory.path() / "dangling.json";
            kind.create_dangling(directory.path() / "nowhere", dangling);
            test_support::expect_true(!read_config_file(dangling).ok, "a dangling " + kind.name + " is refused");
            test_support::expect_true(
                write_config_file(dangling, false, "", "{}\n").status != ConfigWriteStatus::Written,
                "nothing is created through it");
            test_support::expect_true(
                !std::filesystem::exists(directory.path() / "nowhere"), "and nothing appears behind it");
        });
    }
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
#ifdef _WIN32
    keeps_who_may_open_the_file();
    leaves_a_read_only_file_alone();
#endif
    keeps_a_symbolic_link();
    refuses_odd_paths();
    return test_links::exit_code();
}
