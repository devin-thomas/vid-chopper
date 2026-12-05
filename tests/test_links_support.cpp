// The entries the filesystem tests rely on are what they claim to be, and a system that refuses to make one is
// reported as skipped, never as passed.
#include "core/path_utils.hpp"
#include "test_links.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#include <filesystem>
#include <fstream>
#include <string>

using namespace vidchopper;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

[[nodiscard]] auto can_create_file(const Path& path) -> bool {
    auto stream = std::ofstream {path};
    return stream.is_open();
}

auto links_lead_where_they_say() -> void {
    const Path root = std::filesystem::temp_directory_path() / "vidchopper-links-support";
    std::filesystem::remove_all(root);
    write_file(root / "target.txt", "target bytes");
    write_file(root / "folder" / "inside.txt", "inside bytes");

    test_links::scenario("a symbolic link to a file", [&]() -> void {
        test_links::file_symlink_kind().create(root / "target.txt", root / "file-link");
        test_support::expect_true(
            std::filesystem::is_symlink(root / "file-link"), "the entry is a symbolic link, not a copy");
        test_support::expect_eq(read_file(root / "file-link"), std::string {"target bytes"}, "it leads to the file");
    });
    auto number = 0;
    for (const test_links::LinkKind& kind : test_links::directory_links()) {
        const std::string link = "folder-link-" + std::to_string(++number);
        test_links::scenario(kind.name, [&]() -> void {
            kind.create(root / "folder", root / link);
            test_support::expect_true(std::filesystem::is_directory(root / link), "the link is a folder");
            const std::filesystem::file_type type = std::filesystem::symlink_status(root / link).type();
            test_support::expect_true(
                type != std::filesystem::file_type::directory && type != std::filesystem::file_type::not_found,
                "and the entry itself is a link, not a plain folder");
            test_support::expect_eq(
                read_file(root / link / "inside.txt"), std::string {"inside bytes"}, "it leads to the folder");
        });
    }
    for (const test_links::LinkKind& kind : test_links::dangling_links()) {
        const std::string link = "dangling-" + std::to_string(++number);
        test_links::scenario("dangling " + kind.name, [&]() -> void {
            kind.create_dangling(root / ("missing-" + link), root / link);
            auto error = std::error_code {};
            test_support::expect_true(
                std::filesystem::symlink_status(root / link, error).type() != std::filesystem::file_type::not_found,
                "the entry exists");
            test_support::expect_true(!std::filesystem::exists(root / link, error), "but leads nowhere");
            test_support::expect_true(
                !std::filesystem::exists(root / ("missing-" + link), error), "and nothing is created");
        });
    }
    test_links::scenario("a hard link", [&]() -> void {
        test_links::create_hard_link(root / "target.txt", root / "second-name.txt");
        test_support::expect_true(
            std::filesystem::equivalent(root / "target.txt", root / "second-name.txt"), "both names are the same file");
        test_support::expect_eq(std::filesystem::hard_link_count(root / "target.txt"), std::uintmax_t {2}, "two names");
    });
    std::filesystem::remove_all(root);
}

auto folders_and_files_can_be_locked() -> void {
    const Path root = std::filesystem::temp_directory_path() / "vidchopper-links-support-locks";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "closed");
    test_links::scenario("a folder nobody can write to", [&]() -> void {
        {
            const test_links::UnwritableFolder closed {root / "closed"};
            test_support::expect_true(!can_create_file(root / "closed" / "new.txt"), "nothing can be created inside");
        }
        test_support::expect_true(can_create_file(root / "closed" / "new.txt"), "and it is writable again afterwards");
    });
    write_file(root / "file.txt", "bytes");
    {
        const test_links::ReadOnlyFile marked {root / "file.txt"};
        test_support::expect_true(marked.marked(), "the file carries the mark");
        test_support::expect_eq(read_file(root / "file.txt"), std::string {"bytes"}, "it can still be read");
    }
    write_file(root / "file.txt", "writable again");
    test_support::expect_eq(
        read_file(root / "file.txt"), std::string {"writable again"}, "the mark is lifted afterwards");
    std::filesystem::remove_all(root);
}

#ifdef _WIN32

// A system that refuses a symbolic link is a skip with the reason; the real Windows errors are told apart.
auto a_refusal_is_a_skip() -> void {
    test_support::expect_true(
        test_links::symlink_refusal(ERROR_PRIVILEGE_NOT_HELD).has_value(), "a missing privilege is a refusal");
    test_support::expect_true(
        test_links::symlink_refusal(ERROR_PRIVILEGE_NOT_HELD)->find("Developer Mode") != std::string::npos,
        "that names what to turn on");
    test_support::expect_true(
        !test_links::symlink_refusal(ERROR_ACCESS_DENIED).has_value(), "access denied is a failure, not a refusal");
    test_support::expect_true(
        !test_links::symlink_refusal(ERROR_FILE_NOT_FOUND).has_value(), "a missing folder is a failure, not a refusal");

    const Path root = std::filesystem::temp_directory_path() / "vidchopper-links-support-refusal";
    std::filesystem::remove_all(root);
    write_file(root / "target.txt", "x");
    test_support::expect_eq(_putenv_s("VIDCHOPPER_TEST_SYMLINK_ERROR", "1314"), 0, "set the forced error");
    auto reached = false;
    test_links::scenario("a refused symbolic link", [&]() -> void {
        test_links::file_symlink_kind().create(root / "target.txt", root / "link");
        reached = true;
    });
    test_support::expect_eq(_putenv_s("VIDCHOPPER_TEST_SYMLINK_ERROR", ""), 0, "clear the forced error");
    test_support::expect_true(!reached, "the scenario stopped at the refusal");
    test_support::expect_eq(test_links::skipped_scenarios().size(), size_t {1}, "the refusal was recorded as a skip");
    test_support::expect_true(
        test_links::skipped_scenarios().front().find("Developer Mode") != std::string::npos, "with its reason");
    test_support::expect_eq(test_links::exit_code(), test_links::skipped_exit_code, "so the test ends as skipped");
    test_support::expect_true(!std::filesystem::exists(root / "link"), "and no link was made");
    test_links::skipped_scenarios().clear();
    std::filesystem::remove_all(root);
}

#endif

} // namespace

auto main() -> int {
    links_lead_where_they_say();
    folders_and_files_can_be_locked();
#ifdef _WIN32
    a_refusal_is_a_skip();
#endif
    return test_links::exit_code();
}
