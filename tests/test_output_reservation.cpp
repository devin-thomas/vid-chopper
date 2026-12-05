#include "core/path_utils.hpp"
#include "services/output_reservation.hpp"
#include "services/process_runner.hpp"
#include "services/safe_filesystem.hpp"
#include "test_links.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace vidchopper;
using test_process_support::list_names;
using test_process_support::read_file;
using test_process_support::wait_for_file;
using test_process_support::write_file;

namespace {

constexpr auto child_reserved = 0;
constexpr auto child_collision = 20;
constexpr auto child_error = 21;

[[nodiscard]] auto media(const Path& path, const size_t job = 0) -> PlannedArtifact {
    return PlannedArtifact {.path = path, .kind = ArtifactKind::Media, .job_index = job, .chapter_index = u16 {0}};
}

[[nodiscard]] auto count_owner_locks(const Path& directory) -> size_t {
    auto count = size_t {0};
    for (const std::string& name : list_names(directory)) {
        if (name.starts_with("vidchopper-owner-")) {
            ++count;
        }
    }
    return count;
}

[[nodiscard]] auto has_reservation_files(const Path& directory) -> bool {
    for (const std::string& name : list_names(directory)) {
        if (name.starts_with(".vidchopper-reserve-")) {
            return true;
        }
    }
    return false;
}

// Child modes. --reserve <ready> <release> <path>: reserve, signal, hold until the release file appears.
// --reserve-crash <ready> <path>: reserve, signal, and die without releasing anything.
auto child_main(const std::string& mode, char** arguments) -> int {
    if (mode == "--reserve" || mode == "--reserve-crash") {
        const bool crash = mode == "--reserve-crash";
        const Path ready = path_from_utf8(arguments[2]);
        const Path release = crash ? Path {} : path_from_utf8(arguments[3]);
        const Path target = path_from_utf8(arguments[crash ? 3 : 4]);
        ReservationOutcome outcome = reserve_outputs({media(target)}, {}, "child");
        if (!outcome.ok()) {
            write_file(ready,
                outcome.collisions.empty() ? "error"
                                           : std::string {collision_reason_name(outcome.collisions.front().reason)});
            return outcome.collisions.empty() ? child_error : child_collision;
        }
        write_file(ready, "reserved");
        if (crash) {
            // No destructors: the operating system alone must give the reservation up.
            std::_Exit(child_reserved);
        }
        static_cast<void>(wait_for_file(release, std::chrono::seconds {30}));
        return child_reserved;
    }
    return child_error;
}

[[nodiscard]] auto start_child(const std::vector<std::string>& arguments) -> std::thread {
    return std::thread {[arguments]() {
        static_cast<void>(run_process(ProcessRequest {
            .executable = test_process_support::executable_path(),
            .arguments = arguments,
            .timeout = std::chrono::seconds {60},
        }));
    }};
}

[[nodiscard]] auto run_child(const std::vector<std::string>& arguments) -> ProcessResult {
    return run_process(ProcessRequest {
        .executable = test_process_support::executable_path(),
        .arguments = arguments,
        .timeout = std::chrono::seconds {60},
    });
}

} // namespace

auto main(const int argument_count, char** arguments) -> int {
    if (argument_count >= 4 && std::string {arguments[1]}.starts_with("--reserve")) {
        return child_main(arguments[1], arguments);
    }

    const Path root = std::filesystem::temp_directory_path() / "vidchopper-output-reservation";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "out");
#ifndef _WIN32
    // The liveness files of this process and of its children go in a folder the test owns and removes, so a child
    // that dies without cleaning up cannot leave one in the real temporary folder.
    const Path owner_locks = root / "owner-locks";
    std::filesystem::create_directories(owner_locks);
    ::setenv("TMPDIR", owner_locks.c_str(), 1);
#endif

    // A reservation covers its paths, and releasing leaves no lock files behind.
    {
        ReservationOutcome outcome =
            reserve_outputs({media(root / "out" / "a.mp4"), media(root / "out" / "b.mp4")}, {}, "test");
        test_support::expect_true(outcome.ok(), "free paths should be reserved");
        test_support::expect_eq(outcome.reservations.size(), size_t {2}, "both paths reserved");
        test_support::expect_true(outcome.reservations.covers(root / "out" / "a.mp4"), "reserved path is covered");
        test_support::expect_true(!outcome.reservations.covers(root / "out" / "c.mp4"), "other path is not covered");
        test_support::expect_true(has_reservation_files(root / "out"), "a reservation is a visible registry file");
    }
    test_support::expect_true(!has_reservation_files(root / "out"), "released reservations remove their registry file");

    // A second claim on the same path collides, in the same process or another, ignoring case.
    {
        ReservationOutcome held = reserve_outputs({media(root / "out" / "clip.mp4")}, {}, "first");
        test_support::expect_true(held.ok(), "first claim");
        ReservationOutcome second = reserve_outputs({media(root / "out" / "clip.mp4")}, {}, "second");
        test_support::expect_true(!second.ok(), "second claim must collide");
        test_support::expect_eq(second.collisions.front().reason, CollisionReason::ReservedByOtherRun, "reason");
        ReservationOutcome folded = reserve_outputs({media(root / "out" / "CLIP.MP4")}, {}, "third");
        test_support::expect_true(!folded.ok(), "a case variant is the same destination");
        test_support::expect_eq(folded.collisions.front().reason, CollisionReason::ReservedByOtherRun, "folded reason");

        // All or none: the free path in a failed request is not left locked.
        ReservationOutcome mixed =
            reserve_outputs({media(root / "out" / "free.mp4"), media(root / "out" / "clip.mp4")}, {}, "fourth");
        test_support::expect_true(!mixed.ok(), "a request with one busy path fails as a whole");
        ReservationOutcome free_alone = reserve_outputs({media(root / "out" / "free.mp4")}, {}, "fifth");
        test_support::expect_true(free_alone.ok(), "the free path was released by the failed request");
    }

    // An existing entry of any kind is a collision, and nothing about it changes.
    write_file(root / "out" / "exists.mp4", "user clip");
    write_file(root / "input.mp4", "source video");
    {
        const std::vector<PlannedArtifact> planned = {
            media(root / "out" / "new.mp4"), media(root / "out" / "exists.mp4")};
        ReservationOutcome outcome = reserve_outputs(planned, {root / "input.mp4"}, "test");
        test_support::expect_true(!outcome.ok(), "an existing output is a collision");
        test_support::expect_eq(outcome.collisions.size(), size_t {1}, "one collision");
        test_support::expect_eq(outcome.collisions.front().reason, CollisionReason::TargetExists, "reason");
        test_support::expect_eq(outcome.collisions.front().artifact.path, root / "out" / "exists.mp4", "exact path");
        test_support::expect_eq(outcome.reservations.size(), size_t {0}, "no partial reservation is returned");
        test_support::expect_eq(read_file(root / "out" / "exists.mp4"), std::string {"user clip"}, "bytes unchanged");
        test_support::expect_true(!has_reservation_files(root / "out"), "all or none: nothing stays reserved");
        const std::vector<OutputCollision> inspected = inspect_outputs(planned, {root / "input.mp4"});
        test_support::expect_eq(inspected.size(), size_t {1}, "inspection reports the same collision");
    }

    // The same output named twice, or a case variant of another planned output.
    {
        const std::vector<OutputCollision> duplicates =
            inspect_outputs({media(root / "out" / "x.mp4"), media(root / "out" / "X.MP4")}, {});
        test_support::expect_eq(duplicates.size(), size_t {1}, "case-variant duplicate");
        test_support::expect_eq(duplicates.front().reason, CollisionReason::DuplicatePlannedPath, "duplicate reason");
        test_support::expect_true(duplicates.front().conflicting_path.has_value(), "the other path is named");
    }

    // An output may not be the input, or another name for it.
    {
        const std::vector<OutputCollision> same = inspect_outputs({media(root / "input.mp4")}, {root / "input.mp4"});
        test_support::expect_eq(same.size(), size_t {1}, "input as output");
        test_support::expect_eq(same.front().reason, CollisionReason::InputAlias, "input alias reason");
        const std::vector<OutputCollision> cased = inspect_outputs({media(root / "INPUT.mp4")}, {root / "input.mp4"});
        test_support::expect_eq(cased.front().reason, CollisionReason::InputAlias, "case alias of the input");
        test_links::scenario("a hard link to the input", [&]() -> void {
            test_links::create_hard_link(root / "input.mp4", root / "out" / "hard.mp4");
            const std::vector<OutputCollision> hard =
                inspect_outputs({media(root / "out" / "hard.mp4")}, {root / "input.mp4"});
            test_support::expect_eq(hard.front().reason, CollisionReason::InputAlias, "hard link to the input");
        });
        // The same folder under another name: a symbolic link, and on Windows a junction too.
        auto alias_number = 0;
        for (const test_links::LinkKind& kind : test_links::directory_links()) {
            const std::string alias = "linked" + std::to_string(++alias_number);
            test_links::scenario("the same folder through a " + kind.name, [&]() -> void {
                kind.create(root / "out", root / alias);
                const std::vector<OutputCollision> through_link =
                    inspect_outputs({media(root / "out" / ("viaLink" + alias + ".mp4")),
                                        media(root / alias / ("vialink" + alias + ".mp4"))},
                        {});
                test_support::expect_eq(through_link.size(), size_t {1}, "the same file through a folder link");
                test_support::expect_eq(
                    through_link.front().reason, CollisionReason::DuplicatePlannedPath, "link alias");
                const std::vector<OutputCollision> source_through_link =
                    inspect_outputs({media(root / alias / "exists.mp4")}, {root / "out" / "exists.mp4"});
                test_support::expect_eq(
                    source_through_link.front().reason, CollisionReason::InputAlias, "input via link");
            });
        }
        test_support::expect_eq(read_file(root / "input.mp4"), std::string {"source video"}, "input unchanged");
    }

    // A registry entry whose owner is gone is recovered; the entries of a live owner are never touched.
    {
        // What a process that died leaves behind: an entry whose liveness lock no longer exists.
        write_file(root / "out" / ".vidchopper-reserve-registry",
            "VIDCHOPPER-RESERVATIONS 1\nO\tdied-1\t" + path_to_utf8(root / "no-such-owner.lock")
                + "\nS\tdied-1\t1\ttest\nR\tdied-1\t1\tabandoned.mp4\nEND\n");
        ReservationOutcome swept = reserve_outputs({media(root / "out" / "sweep.mp4")}, {}, "test");
        test_support::expect_true(swept.ok(), "reserve after a stale registry entry");
        test_support::expect_true(
            read_file(root / "out" / ".vidchopper-reserve-registry").find("died-1") == std::string::npos,
            "an abandoned entry is removed");
        ReservationOutcome recovered = reserve_outputs({media(root / "out" / "abandoned.mp4")}, {}, "test");
        test_support::expect_true(recovered.ok(), "the abandoned name can be reserved");
        ReservationOutcome other = reserve_outputs({media(root / "out" / "sweep2.mp4")}, {}, "test");
        test_support::expect_true(other.ok(), "another reservation in the same directory");
        test_support::expect_eq(swept.reservations.size() + other.reservations.size() + recovered.reservations.size(),
            size_t {3},
            "a live reservation survives the sweep");
        test_support::expect_true(has_reservation_files(root / "out"), "the registry remains while entries are held");
    }
    test_support::expect_true(!has_reservation_files(root / "out"), "the registry goes with its last entry");

    // A link in the final position is an existing entry, even when it points nowhere.
    {
        auto dangling_number = 0;
        for (const test_links::LinkKind& kind : test_links::dangling_links()) {
            const std::string tag = std::to_string(++dangling_number);
            test_links::scenario("a dangling " + kind.name, [&]() -> void {
                kind.create_dangling(root / ("nowhere" + tag), root / "out" / ("dangling" + tag + ".mp4"));
                ReservationOutcome linked =
                    reserve_outputs({media(root / "out" / ("dangling" + tag + ".mp4"))}, {}, "test");
                test_support::expect_true(!linked.ok(), "a dangling link is a collision");
                test_support::expect_eq(linked.collisions.front().reason, CollisionReason::TargetExists, "link reason");
                test_support::expect_true(
                    !std::filesystem::exists(root / ("nowhere" + tag)), "nothing written through the link");
            });
        }
    }

    // A read-only file is an existing output: it collides and keeps its bytes and its mark.
    {
        write_file(root / "out" / "protected.mp4", "user clip");
        const test_links::ReadOnlyFile marked {root / "out" / "protected.mp4"};
        ReservationOutcome outcome = reserve_outputs({media(root / "out" / "protected.mp4")}, {}, "test");
        test_support::expect_true(!outcome.ok(), "a read-only output is a collision");
        test_support::expect_eq(outcome.collisions.front().reason, CollisionReason::TargetExists, "read-only reason");
        test_support::expect_eq(
            read_file(root / "out" / "protected.mp4"), std::string {"user clip"}, "bytes unchanged");
        test_support::expect_true(marked.marked(), "the read-only mark is unchanged");
    }

    // A parent that is a file.
    {
        const std::vector<OutputCollision> blocked = inspect_outputs({media(root / "input.mp4" / "x.mp4")}, {});
        test_support::expect_eq(blocked.size(), size_t {1}, "file as parent");
        test_support::expect_eq(blocked.front().reason, CollisionReason::ParentNotDirectory, "parent reason");
        ReservationOutcome reserved = reserve_outputs({media(root / "input.mp4" / "x.mp4")}, {}, "test");
        test_support::expect_true(!reserved.ok(), "reserving under a file fails");
    }

    // Missing destination directories are created for a reservation and removed again when the run uses none.
    {
        ReservationOutcome outcome = reserve_outputs({media(root / "fresh" / "deep" / "a.mp4")}, {}, "test");
        test_support::expect_true(outcome.ok(), "a new destination can be reserved");
        test_support::expect_true(std::filesystem::is_directory(root / "fresh" / "deep"), "destination created");
    }
    test_support::expect_true(!std::filesystem::exists(root / "fresh"), "unused created directories are removed");
    {
        ReservationOutcome failed =
            reserve_outputs({media(root / "fresh2" / "a.mp4"), media(root / "out" / "exists.mp4")}, {}, "test");
        test_support::expect_true(!failed.ok(), "collision");
        test_support::expect_true(
            !std::filesystem::exists(root / "fresh2"), "a failed admission leaves no new directory");
        const std::vector<OutputCollision> read_only = inspect_outputs({media(root / "fresh3" / "a.mp4")}, {});
        test_support::expect_true(
            read_only.empty() && !std::filesystem::exists(root / "fresh3"), "inspection creates nothing");
    }
    {
        // A directory that gained content is never removed.
        {
            ReservationOutcome outcome = reserve_outputs({media(root / "kept" / "a.mp4")}, {}, "test");
            test_support::expect_true(outcome.ok(), "reserve");
            write_file(root / "kept" / "a.mp4", "published");
        }
        test_support::expect_eq(
            read_file(root / "kept" / "a.mp4"), std::string {"published"}, "output survives release");
    }

    // Without write permission the destination cannot be reserved, and that is reported, not ignored.
    test_links::scenario("a folder nobody can write to", [&]() -> void {
        std::filesystem::create_directories(root / "readonly");
        const test_links::UnwritableFolder closed {root / "readonly"};
        ReservationOutcome outcome = reserve_outputs({media(root / "readonly" / "a.mp4")}, {}, "test");
        test_support::expect_true(!outcome.ok(), "a read-only destination fails closed");
        test_support::expect_eq(outcome.collisions.front().reason, CollisionReason::Inaccessible, "inaccessible");
    });

    // Another process: a held reservation collides; once released, the same path can be reserved.
    {
        const Path ready = root / "child-ready";
        const Path release = root / "child-release";
        std::thread holder = start_child(
            {"--reserve", path_to_utf8(ready), path_to_utf8(release), path_to_utf8(root / "out" / "shared.mp4")});
        test_support::expect_true(wait_for_file(ready, std::chrono::seconds {20}), "child should reserve");
        test_support::expect_eq(read_file(ready), std::string {"reserved"}, "child reservation succeeded");

        ReservationOutcome blocked = reserve_outputs({media(root / "out" / "shared.mp4")}, {}, "parent");
        test_support::expect_true(!blocked.ok(), "a path held by another process collides");
        test_support::expect_eq(blocked.collisions.front().reason, CollisionReason::ReservedByOtherRun, "reason");

        write_file(release, "release");
        holder.join();
        ReservationOutcome after = reserve_outputs({media(root / "out" / "shared.mp4")}, {}, "parent");
        test_support::expect_true(after.ok(), "released by the other process");

        // And the other direction: the parent holds, the child collides.
        const Path ready2 = root / "child-ready-2";
        const ProcessResult child = run_child({"--reserve",
            path_to_utf8(ready2),
            path_to_utf8(root / "never"),
            path_to_utf8(root / "out" / "shared.mp4")});
        test_support::expect_eq(child.exit_code, child_collision, "the child should collide with the parent");
        test_support::expect_eq(
            read_file(ready2), std::string {"reserved-by-other-run"}, "structured reason in the child");
    }

    // A process that dies holding a reservation does not leave the path busy.
    {
        const Path ready = root / "crash-ready";
        const ProcessResult crashed =
            run_child({"--reserve-crash", path_to_utf8(ready), path_to_utf8(root / "out" / "crash.mp4")});
        test_support::expect_eq(read_file(ready), std::string {"reserved"}, "the crashing child reserved");
        test_support::expect_true(crashed.state == ProcessExitState::Success, "the child exited");
        ReservationOutcome recovered = reserve_outputs({media(root / "out" / "crash.mp4")}, {}, "parent");
        test_support::expect_true(recovered.ok(), "an abandoned reservation is recovered");
    }
    test_support::expect_true(!has_reservation_files(root / "out"), "no stale registry survives recovery and release");

#ifndef _WIN32
    // Windows removes a dead process's liveness file itself. On POSIX a process killed without cleanup leaves the
    // file in the temporary folder, and the next process that takes a lock removes it, even when it reserves in
    // a folder the dead process never used.
    {
        const Path ready = root / "sweep-ready";
        const ProcessResult crashed =
            run_child({"--reserve-crash", path_to_utf8(ready), path_to_utf8(root / "sweep-a" / "dead.mp4")});
        test_support::expect_true(crashed.state == ProcessExitState::Success, "the child exited");
        test_support::expect_eq(count_owner_locks(owner_locks), size_t {1}, "the dead process left its liveness file");
        {
            ReservationOutcome other = reserve_outputs({media(root / "sweep-b" / "alive.mp4")}, {}, "parent");
            test_support::expect_true(other.ok(), "an unrelated folder is reserved");
            test_support::expect_eq(count_owner_locks(owner_locks), size_t {1}, "only this process's file is left");
        }
        test_support::expect_eq(count_owner_locks(owner_locks), size_t {0}, "releasing leaves no liveness file");
    }
#endif

    std::filesystem::remove_all(root);
    return test_links::exit_code();
}
