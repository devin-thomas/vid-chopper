#include "core/path_utils.hpp"
#include "services/output_reservation.hpp"
#include "services/process_runner.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <string>
#include <thread>
#include <vector>

using namespace vidchopper;
using test_process_support::read_file;
using test_process_support::wait_for_file;
using test_process_support::write_file;

// A batch of thousands of clips must not need thousands of open files. The default soft limit on macOS is 256, so
// the tests lower it to that value in this process (and the child processes inherit it) and reserve more outputs
// than that.
namespace {

constexpr auto open_file_limit = 256;
constexpr auto outputs_in_one_directory = 5000;
constexpr auto outputs_across_directories = 300;

constexpr auto child_ok = 0;
constexpr auto child_error = 21;

// Lowers the soft open-file limit to `open_file_limit`. Windows has no such limit. Returns the limit in force.
auto limit_open_files() -> size_t {
#ifdef _WIN32
    return 0;
#else
    auto limit = rlimit {};
    test_support::expect_eq(getrlimit(RLIMIT_NOFILE, &limit), 0, "the open-file limit should be readable");
    if (limit.rlim_cur > static_cast<rlim_t>(open_file_limit)) {
        limit.rlim_cur = static_cast<rlim_t>(open_file_limit);
        test_support::expect_eq(setrlimit(RLIMIT_NOFILE, &limit), 0, "the soft limit can be lowered");
    }
    test_support::expect_eq(getrlimit(RLIMIT_NOFILE, &limit), 0, "the open-file limit should be readable");
    return static_cast<size_t>(limit.rlim_cur);
#endif
}

// How many descriptors this process has open, by probing every one the limit allows.
auto open_descriptors() -> size_t {
#ifdef _WIN32
    return 0;
#else
    auto count = size_t {0};
    for (auto descriptor = 0; descriptor < open_file_limit; ++descriptor) {
        if (::fcntl(descriptor, F_GETFD) != -1) {
            ++count;
        }
    }
    return count;
#endif
}

[[nodiscard]] auto media(const Path& path, const size_t job = 0) -> PlannedArtifact {
    return PlannedArtifact {.path = path, .kind = ArtifactKind::Media, .job_index = job, .chapter_index = u16 {0}};
}

[[nodiscard]] auto many_in_one_directory(
    const Path& directory, const std::string& prefix) -> std::vector<PlannedArtifact> {
    auto planned = std::vector<PlannedArtifact> {};
    planned.reserve(outputs_in_one_directory);
    for (auto index = 0; index < outputs_in_one_directory; ++index) {
        planned.push_back(media(directory / std::format("{}-{:05}.mp4", prefix, index), static_cast<size_t>(index)));
    }
    return planned;
}

[[nodiscard]] auto one_per_directory(const Path& root) -> std::vector<PlannedArtifact> {
    auto planned = std::vector<PlannedArtifact> {};
    planned.reserve(outputs_across_directories);
    for (auto index = 0; index < outputs_across_directories; ++index) {
        planned.push_back(media(root / std::format("job-{:03}", index) / "clip.mp4", static_cast<size_t>(index)));
    }
    return planned;
}

[[nodiscard]] auto count_entries(const Path& directory) -> size_t {
    auto count = size_t {0};
    auto error = std::error_code {};
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        static_cast<void>(entry);
        ++count;
    }
    return count;
}

// Child modes. --hold <ready> <release> <directory>: reserve the outputs of one directory and of many directories,
// signal, and hold them until the release file appears. --hold-crash <ready> <directory>: the same, then die
// without releasing anything.
auto child_main(const std::string& mode, char** arguments) -> int {
    static_cast<void>(limit_open_files());
    const bool crash = mode == "--hold-crash";
    const Path ready = path_from_utf8(arguments[2]);
    const Path release = crash ? Path {} : path_from_utf8(arguments[3]);
    const Path directory = path_from_utf8(arguments[crash ? 3 : 4]);
    auto planned = many_in_one_directory(directory / "single", "shared");
    const std::vector<PlannedArtifact> spread = one_per_directory(directory / "spread");
    planned.insert(planned.end(), spread.begin(), spread.end());
    ReservationOutcome outcome = reserve_outputs(planned, {}, "child");
    if (!outcome.ok()) {
        write_file(ready, "error");
        return child_error;
    }
    write_file(ready, "reserved");
    if (crash) {
        // No destructors: the operating system alone must give the reservations up.
        std::_Exit(child_ok);
    }
    static_cast<void>(wait_for_file(release, std::chrono::seconds {60}));
    return child_ok;
}

[[nodiscard]] auto child_arguments(const std::vector<std::string>& arguments) -> ProcessRequest {
    return ProcessRequest {
        .executable = test_process_support::executable_path(),
        .arguments = arguments,
        .timeout = std::chrono::seconds {120},
    };
}

} // namespace

auto main(const int argument_count, char** arguments) -> int {
    if (argument_count >= 4 && std::string {arguments[1]}.starts_with("--hold")) {
        return child_main(arguments[1], arguments);
    }

    const size_t limit = limit_open_files();
    const Path root = std::filesystem::temp_directory_path() / "vidchopper-reservation-scale";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const size_t baseline = open_descriptors();

    // Thousands of outputs in one directory.
    {
        const Path directory = root / "one-directory";
        const std::vector<PlannedArtifact> planned = many_in_one_directory(directory, "clip");
        ReservationOutcome outcome = reserve_outputs(planned, {}, "scale");
        test_support::expect_true(outcome.ok(), "5000 outputs in one directory are reserved");
        test_support::expect_eq(outcome.reservations.size(), size_t {outputs_in_one_directory}, "every output");
        test_support::expect_true(
            open_descriptors() <= baseline + 1, "open files do not grow with the number of outputs");
        for (const PlannedArtifact& artifact : planned) {
            test_support::expect_true(outcome.reservations.covers(artifact.path), "every output is covered");
        }
        test_support::expect_eq(outcome.reservations.resolved_path(planned.back().path).filename(),
            planned.back().path.filename(),
            "the reserved path is the planned file name");
        // All of them are visible to other runs, ignoring case.
        ReservationOutcome folded = reserve_outputs({media(directory / "CLIP-00042.MP4")}, {}, "folded");
        test_support::expect_true(!folded.ok(), "a case variant of a reserved output collides");
        ReservationOutcome second = reserve_outputs(planned, {}, "second");
        test_support::expect_true(!second.ok(), "the same 5000 outputs collide");
        test_support::expect_eq(second.collisions.size(), size_t {outputs_in_one_directory}, "each is reported");
        test_support::expect_eq(second.collisions.front().reason, CollisionReason::ReservedByOtherRun, "reason");
        test_support::expect_eq(second.reservations.size(), size_t {0}, "all or none");
        // One more output joins them without disturbing the 5000.
        ReservationOutcome extra = reserve_outputs({media(directory / "extra.mp4")}, {}, "extra");
        test_support::expect_true(extra.ok(), "a different name in the same directory");
    }
    test_support::expect_eq(count_entries(root / "one-directory"), size_t {0}, "release leaves the directory empty");

    // Hundreds of destination directories.
    {
        const std::vector<PlannedArtifact> planned = one_per_directory(root / "spread");
        ReservationOutcome outcome = reserve_outputs(planned, {}, "spread");
        test_support::expect_true(outcome.ok(), "300 outputs in 300 directories are reserved");
        test_support::expect_eq(outcome.reservations.size(), size_t {outputs_across_directories}, "every output");
        test_support::expect_true(
            open_descriptors() <= baseline + 1, "open files do not grow with the number of directories");
        ReservationOutcome second = reserve_outputs(planned, {}, "spread-again");
        test_support::expect_true(!second.ok(), "each directory's reservation is visible");
        test_support::expect_eq(second.collisions.size(), size_t {outputs_across_directories}, "each is reported");
    }
    test_support::expect_true(!std::filesystem::exists(root / "spread"), "the directories it created are removed");

    // Another process holds thousands of outputs under the same limit: every one collides here, and none does once
    // it has released them.
    {
        const Path ready = root / "child-ready";
        const Path release = root / "child-release";
        const Path held = root / "held";
        auto holder = std::thread {[&]() {
            static_cast<void>(run_process(
                child_arguments({"--hold", path_to_utf8(ready), path_to_utf8(release), path_to_utf8(held)})));
        }};
        test_support::expect_true(wait_for_file(ready, std::chrono::seconds {60}), "the child should reserve");
        test_support::expect_eq(read_file(ready), std::string {"reserved"}, "the child's reservation succeeded");
        ReservationOutcome blocked = reserve_outputs(many_in_one_directory(held / "single", "shared"), {}, "parent");
        test_support::expect_eq(
            blocked.collisions.size(), size_t {outputs_in_one_directory}, "every output the child holds collides");
        ReservationOutcome blocked_spread = reserve_outputs(one_per_directory(held / "spread"), {}, "parent");
        test_support::expect_eq(blocked_spread.collisions.size(),
            size_t {outputs_across_directories},
            "every directory the child holds collides");
        ReservationOutcome free_name = reserve_outputs({media(held / "single" / "other.mp4")}, {}, "parent");
        test_support::expect_true(free_name.ok(), "a name the child does not hold is free");
        write_file(release, "release");
        holder.join();
        free_name.reservations.release();
        ReservationOutcome after = reserve_outputs(many_in_one_directory(held / "single", "shared"), {}, "parent");
        test_support::expect_true(after.ok(), "released by the other process");
    }

    // A process that dies holding thousands of outputs leaves nothing busy.
    {
        const Path ready = root / "crash-ready";
        const ProcessResult crashed =
            run_process(child_arguments({"--hold-crash", path_to_utf8(ready), path_to_utf8(root / "crashed")}));
        test_support::expect_eq(read_file(ready), std::string {"reserved"}, "the crashing child reserved");
        test_support::expect_true(crashed.state == ProcessExitState::Success, "the child exited");
        ReservationOutcome recovered =
            reserve_outputs(many_in_one_directory(root / "crashed" / "single", "shared"), {}, "parent");
        test_support::expect_true(recovered.ok(), "abandoned reservations are recovered");
        ReservationOutcome recovered_spread =
            reserve_outputs(one_per_directory(root / "crashed" / "spread"), {}, "parent");
        test_support::expect_true(recovered_spread.ok(), "abandoned reservations across directories are recovered");
    }

    test_support::expect_true(open_descriptors() <= baseline, "no descriptor is left open");
    test_support::expect_true(
        limit == 0 || limit <= static_cast<size_t>(open_file_limit), "the soft limit stayed at 256 throughout");
    std::filesystem::remove_all(root);
    return 0;
}
