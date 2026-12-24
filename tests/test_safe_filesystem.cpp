#include "core/path_utils.hpp"
#include "services/process_runner.hpp"
#include "services/safe_filesystem.hpp"
#include "test_links.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#include <chrono>
#include <filesystem>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace vidchopper;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

constexpr auto child_published = 0;
constexpr auto child_target_exists = 10;
constexpr auto child_other = 11;

// Child mode: wait for the start file, then try to publish. The exit code reports what the primitive said.
auto publish_child(const Path& staged, const Path& target, const Path& start_file) -> int {
    if (!test_process_support::wait_for_file(start_file, std::chrono::seconds {20})) {
        return child_other;
    }
    switch (publish_no_replace(staged, target).status) {
    case PublishStatus::Published:
        return child_published;
    case PublishStatus::TargetExists:
        return child_target_exists;
    case PublishStatus::Unsupported:
    case PublishStatus::Failed:
        break;
    }
    return child_other;
}

// Starts `writers` processes that all publish a different staged file to one target as soon as the start file
// appears, and returns each child's exit code.
[[nodiscard]] auto race(
    const Path& root, const Path& target, const size_t writers, const std::string& round) -> std::vector<int> {
    const Path start_file = root / ("start-" + round);
    auto codes = std::vector<int>(writers, -1);
    auto threads = std::vector<std::thread> {};
    for (size_t index = 0; index < writers; ++index) {
        const Path staged = root / ("staged-" + round + "-" + std::to_string(index));
        write_file(staged, "writer " + std::to_string(index));
        threads.emplace_back([&codes, index, staged, target, start_file]() {
            const ProcessResult result = run_process(ProcessRequest {
                .executable = test_process_support::executable_path(),
                .arguments = {"--publish", path_to_utf8(staged), path_to_utf8(target), path_to_utf8(start_file)},
                .timeout = std::chrono::seconds {30},
            });
            codes[index] = result.state == ProcessExitState::Success ? 0 : result.exit_code;
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds {300});
    write_file(start_file, "go");
    for (std::thread& thread : threads) {
        thread.join();
    }
    return codes;
}

} // namespace

auto main(const int argument_count, char** arguments) -> int {
    if (argument_count == 5 && std::string {arguments[1]} == "--publish") {
        return publish_child(path_from_utf8(arguments[2]), path_from_utf8(arguments[3]), path_from_utf8(arguments[4]));
    }

    const Path root = std::filesystem::temp_directory_path() / "vidchopper-safe-filesystem";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    // A free target is published, byte for byte, and the staged name is gone.
    write_file(root / "a.staged", "clip a");
    const PublishResult first = publish_no_replace(root / "a.staged", root / "a.mp4");
    test_support::expect_eq(first.status, PublishStatus::Published, "a free target should be published");
    test_support::expect_true(!first.method.empty(), "the native method used should be reported");
    test_support::expect_eq(read_file(root / "a.mp4"), std::string {"clip a"}, "published bytes should be intact");
    test_support::expect_true(!std::filesystem::exists(root / "a.staged"), "the staged name should be gone");

    // An existing regular file is never replaced.
    write_file(root / "b.mp4", "precious");
    write_file(root / "b.staged", "newcomer");
    const PublishResult second = publish_no_replace(root / "b.staged", root / "b.mp4");
    test_support::expect_eq(second.status, PublishStatus::TargetExists, "an existing file should be reported");
    test_support::expect_eq(read_file(root / "b.mp4"), std::string {"precious"}, "the existing file should be intact");
    test_support::expect_eq(read_file(root / "b.staged"), std::string {"newcomer"}, "the staged file should remain");

    // An existing directory is never replaced either.
    std::filesystem::create_directories(root / "d.mp4");
    write_file(root / "d.staged", "x");
    test_support::expect_eq(publish_no_replace(root / "d.staged", root / "d.mp4").status,
        PublishStatus::TargetExists,
        "an existing directory should be reported");

    // Links are entries too, even dangling ones, and are not followed: a symbolic link on any platform and a
    // junction on Windows, whether they lead to a file, to a folder or to nothing.
    auto link_number = 0;
    for (const test_links::LinkKind& kind : test_links::dangling_links()) {
        const std::string tag = std::to_string(++link_number);
        test_links::scenario("a dangling " + kind.name, [&]() -> void {
            const Path missing = root / ("nowhere" + tag);
            const Path dangling = root / ("dangling" + tag + ".mp4");
            kind.create_dangling(missing, dangling);
            write_file(root / ("s" + tag + ".staged"), "x");
            test_support::expect_eq(publish_no_replace(root / ("s" + tag + ".staged"), dangling).status,
                PublishStatus::TargetExists,
                "a dangling link should be reported");
            const CreateResult created = create_file_exclusive(dangling, "x");
            test_support::expect_eq(created.status,
                CreateStatus::AlreadyExists,
                "exclusive creation must not follow a link (" + kind.name + ": " + created.detail + ")");
            test_support::expect_true(!std::filesystem::exists(missing), "no file may appear behind a link");
            auto detail = std::string {};
            test_support::expect_eq(entry_state(dangling, detail), EntryState::Present, "a dangling link is an entry");
        });
    }
    test_links::scenario("a symbolic link to a file", [&]() -> void {
        const test_links::LinkKind kind = test_links::file_symlink_kind();
        kind.create(root / "b.mp4", root / "alias.mp4");
        write_file(root / "s2.staged", "x");
        test_support::expect_eq(publish_no_replace(root / "s2.staged", root / "alias.mp4").status,
            PublishStatus::TargetExists,
            "a symbolic link to a file should be reported");
        test_support::expect_eq(
            read_file(root / "b.mp4"), std::string {"precious"}, "a link must not be written through");
    });
    for (const test_links::LinkKind& kind : test_links::directory_links()) {
        const std::string tag = std::to_string(++link_number);
        test_links::scenario("publishing onto a " + kind.name, [&]() -> void {
            write_file(root / ("real" + tag) / "inside.txt", "inside");
            kind.create(root / ("real" + tag), root / ("folder-link" + tag));
            write_file(root / ("s" + tag + ".staged"), "x");
            test_support::expect_eq(
                publish_no_replace(root / ("s" + tag + ".staged"), root / ("folder-link" + tag)).status,
                PublishStatus::TargetExists,
                "a link to a folder should be reported");
            test_support::expect_eq(read_file(root / ("real" + tag) / "inside.txt"),
                std::string {"inside"},
                "the folder behind the link is unchanged");
            test_support::expect_eq(test_process_support::list_names(root / ("real" + tag)),
                std::vector<std::string> {"inside.txt"},
                "nothing was added behind the link");
        });
    }

    // A second name for a file is the file: publishing onto it reports it and changes nothing.
    test_links::scenario("a hard link", [&]() -> void {
        test_links::create_hard_link(root / "b.mp4", root / "second-name.mp4");
        write_file(root / "s3.staged", "x");
        test_support::expect_eq(publish_no_replace(root / "s3.staged", root / "second-name.mp4").status,
            PublishStatus::TargetExists,
            "a hard link should be reported");
        test_support::expect_eq(read_file(root / "b.mp4"), std::string {"precious"}, "the file is unchanged");
    });

    // A read-only file is an existing target like any other.
    {
        write_file(root / "locked.mp4", "kept");
        const test_links::ReadOnlyFile marked {root / "locked.mp4"};
        write_file(root / "locked.staged", "newcomer");
        test_support::expect_eq(publish_no_replace(root / "locked.staged", root / "locked.mp4").status,
            PublishStatus::TargetExists,
            "a read-only file should be reported");
        test_support::expect_eq(read_file(root / "locked.mp4"), std::string {"kept"}, "a read-only file is unchanged");
        test_support::expect_true(marked.marked(), "and is still read-only");
    }

    // A folder that cannot be written to fails the publication: nothing appears and the staged file stays.
    test_links::scenario("a folder nobody can write to", [&]() -> void {
        std::filesystem::create_directories(root / "closed");
        write_file(root / "closed.staged", "newcomer");
        const test_links::UnwritableFolder closed {root / "closed"};
        test_support::expect_eq(publish_no_replace(root / "closed.staged", root / "closed" / "a.mp4").status,
            PublishStatus::Failed,
            "publishing into an unwritable folder should fail");
        test_support::expect_true(!std::filesystem::exists(root / "closed" / "a.mp4"), "nothing is published");
        test_support::expect_eq(
            read_file(root / "closed.staged"), std::string {"newcomer"}, "the staged file stays where it was");
    });

    // Entry state sees every kind of entry.
    auto detail = std::string {};
    test_support::expect_eq(entry_state(root / "missing", detail), EntryState::Absent, "missing entry");
    test_support::expect_eq(entry_state(root / "b.mp4", detail), EntryState::Present, "file entry");
    test_support::expect_eq(entry_state(root / "d.mp4", detail), EntryState::Present, "directory entry");

    // Exclusive creation never truncates.
    const CreateResult created = create_file_exclusive(root / "m.json", "first");
    test_support::expect_eq(created.status, CreateStatus::Created, "a new file should be created");
    const CreateResult again = create_file_exclusive(root / "m.json", "second");
    test_support::expect_eq(again.status, CreateStatus::AlreadyExists, "an existing file should be refused");
    test_support::expect_eq(read_file(root / "m.json"), std::string {"first"}, "exclusive creation must not truncate");

    // Owned removal: only the entry that was created, never a replacement.
    test_support::expect_true(remove_owned_file(root / "m.json", created.identity).empty(), "owned file removal");
    test_support::expect_true(!std::filesystem::exists(root / "m.json"), "the owned file should be gone");
    const CreateResult impostor_original = create_file_exclusive(root / "o.tmp", "original");
    test_support::expect_true(std::filesystem::remove(root / "o.tmp"), "swap setup");
    // Linux can give the new file the old index. Its creation time moves in steps of up to 10 ms.
    std::this_thread::sleep_for(std::chrono::milliseconds {30});
    write_file(root / "o.tmp", "someone else's file");
    test_support::expect_true(!remove_owned_file(root / "o.tmp", impostor_original.identity).empty(),
        "a replaced entry should not be removed");
    test_support::expect_eq(read_file(root / "o.tmp"), std::string {"someone else's file"}, "the replacement survives");

    const CreateResult directory = create_directory_exclusive(root / "stage");
    test_support::expect_eq(directory.status, CreateStatus::Created, "a private directory should be created");
    test_support::expect_eq(create_directory_exclusive(root / "stage").status,
        CreateStatus::AlreadyExists,
        "an existing directory should be refused");
    write_file(root / "stage" / "inside", "x");
    test_support::expect_true(
        !remove_owned_directory(root / "stage", directory.identity).empty(), "a non-empty directory is not removed");
    test_support::expect_true(std::filesystem::exists(root / "stage" / "inside"), "contents survive a refused removal");
    test_support::expect_true(remove_owned_file(root / "stage" / "inside", EntryIdentity {}).empty(), "cleanup");
    test_support::expect_true(remove_owned_directory(root / "stage", directory.identity).empty(), "empty removal");

    // random_hex is hex, sized, and not repeating.
    auto seen = std::set<std::string> {};
    for (auto index = 0; index < 64; ++index) {
        const std::string value = random_hex(6);
        test_support::expect_eq(value.size(), size_t {12}, "two characters per byte");
        test_support::expect_true(seen.insert(value).second, "random text should not repeat");
    }

    // Separate processes publish to one path at the same instant: exactly one wins, the target is never replaced.
    for (auto round = 0; round < 6; ++round) {
        const Path target = root / ("race-" + std::to_string(round) + ".mp4");
        const std::vector<int> codes = race(root, target, 6, std::to_string(round));
        auto winners = size_t {0};
        auto losers = size_t {0};
        auto winner_index = size_t {0};
        for (size_t index = 0; index < codes.size(); ++index) {
            if (codes[index] == child_published) {
                ++winners;
                winner_index = index;
            } else if (codes[index] == child_target_exists) {
                ++losers;
            }
        }
        test_support::expect_eq(winners, size_t {1}, "exactly one process should publish");
        test_support::expect_eq(losers, codes.size() - 1, "every other process should see the existing target");
        test_support::expect_eq(read_file(target),
            "writer " + std::to_string(winner_index),
            "the target should hold exactly the winner's bytes");
    }

    // The same race against a target that already exists: nobody wins and the bytes never change.
    write_file(root / "owned-by-user.mp4", "user data");
    const std::vector<int> blocked = race(root, root / "owned-by-user.mp4", 4, "blocked");
    for (const int code : blocked) {
        test_support::expect_eq(code, child_target_exists, "every process should be refused");
    }
    test_support::expect_eq(
        read_file(root / "owned-by-user.mp4"), std::string {"user data"}, "an existing target must be byte-identical");

    std::filesystem::remove_all(root);
    return test_links::exit_code();
}
