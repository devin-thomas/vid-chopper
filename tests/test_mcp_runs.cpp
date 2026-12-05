// Asynchronous export runs: the registry, its scheduler and the six tools, against a pretend FFmpeg that a test can
// hold, fail and collide at exact moments.
#include "core/encoder_model.hpp"
#include "mcp/descriptor_limit.hpp"
#include "mcp/server.hpp"
#include "mcp_run_support.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace vidchopper;
using namespace vidchopper::mcp;
using mcp_test::call_run_tool;
using mcp_test::error_code_of;
using mcp_test::expect_conforms;
using mcp_test::FakeMediaWorld;
using mcp_test::RunHarness;
using mcp_test::structured;
using mcp_test::TempDir;
using mcp_test::write_file;

namespace {

constexpr auto wait_limit = std::chrono::seconds {20};

struct Fixture {
    TempDir root {"runs"};
    FakeMediaWorld world;
    std::unique_ptr<RunHarness> harness;
    Path videos;

    explicit Fixture(const RunLimits limits = {},
        const std::initializer_list<const char*> names = {
            "event.mp4", "plain.mp4", "third.mp4", "fourth.mp4", "fifth.mp4", "long.mp4"}) {
        videos = root.path() / "my videos";
        for (const char* const name : names) {
            write_file(videos / name, std::string {"fake bytes of "} + name);
            world.add_source(name, std::string {name} == "long.mp4" ? "3000.0" : "6.0");
        }
        harness = mcp_test::make_run_harness(world, root.path(), limits);
    }

    [[nodiscard]] auto video(const std::string_view name) const -> std::string {
        return path_to_utf8(videos / path_from_utf8(name));
    }
    [[nodiscard]] auto clip(const std::string_view source_stem, const std::string_view file) const -> Path {
        return videos / path_from_utf8(std::string {source_stem} + "_chapters") / path_from_utf8(file);
    }
    [[nodiscard]] auto call(const std::string_view tool, const Json& arguments) const -> Json {
        const Json result = call_run_tool(*harness, tool, arguments);
        expect_conforms(*harness, tool, result);
        return result;
    }
    [[nodiscard]] auto job(const std::string_view name) const -> Json {
        return Json {{"source", video(name)},
            {"chapter_source",
                Json::parse(
                    R"({"kind":"inline","chapters":[{"name":"Opening","start":"00:00:00.000","end":"00:00:02.500"},)"
                    R"({"name":"Closing","start":"00:00:02.500","end":"00:00:06.000"}]})")}};
    }
    [[nodiscard]] auto start(const std::string_view name) const -> Json {
        return call("start_export", Json {{"jobs", Json::array({job(name)})}});
    }
    [[nodiscard]] auto status(const std::string& run_id) const -> Json {
        return structured(call("get_export_status", Json {{"run_id", run_id}}))["data"];
    }
    [[nodiscard]] auto result(const std::string& run_id) const -> Json {
        return structured(call("get_export_result", Json {{"run_id", run_id}}))["data"];
    }
    [[nodiscard]] auto wait_terminal(const std::string& run_id) const -> bool {
        return harness->runs->wait_until_terminal(run_id, wait_limit);
    }
    // Waits until a run reports this state.
    [[nodiscard]] auto wait_state(const std::string& run_id, const std::string_view state) const -> bool {
        const auto deadline = std::chrono::steady_clock::now() + wait_limit;
        while (std::chrono::steady_clock::now() < deadline) {
            if (status(run_id)["state"].get<std::string>() == state) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds {5});
        }
        return false;
    }
};

[[nodiscard]] auto run_id_of(const Json& start_result) -> std::string {
    test_support::expect_true(!start_result["isError"].get<bool>(), "the export should start: " + start_result.dump());
    return structured(start_result)["data"]["run_id"].get<std::string>();
}

[[nodiscard]] auto names_in(const Path& directory) -> std::vector<std::string> {
    auto names = std::vector<std::string> {};
    auto error = std::error_code {};
    for (const auto& entry : std::filesystem::directory_iterator {directory, error}) {
        names.push_back(path_to_utf8(entry.path().filename()));
    }
    std::ranges::sort(names);
    return names;
}

auto expect_no_leftovers(const Path& directory, const std::string_view when) -> void {
    for (const std::string& name : names_in(directory)) {
        test_support::expect_true(!name.starts_with('.'),
            std::format("{}: no hidden staging or lock file is left behind, found {}", when, name));
    }
}

auto test_state_names() -> void {
    for (const RunState state : {RunState::Queued,
             RunState::Running,
             RunState::Cancelling,
             RunState::Succeeded,
             RunState::Failed,
             RunState::Cancelled}) {
        test_support::expect_true(parse_run_state(run_state_name(state)) == state, "state names round trip");
    }
    test_support::expect_true(!parse_run_state("paused").has_value(), "an unknown state is not parsed");
    test_support::expect_true(
        !is_terminal(RunState::Queued) && !is_terminal(RunState::Running) && !is_terminal(RunState::Cancelling),
        "queued, running and cancelling are not final");
    test_support::expect_true(
        is_terminal(RunState::Succeeded) && is_terminal(RunState::Failed) && is_terminal(RunState::Cancelled),
        "succeeded, failed and cancelled are final");
    const RunRegistry clamped_low {RunLimits {.active = 0}, run_process};
    const RunRegistry clamped_high {RunLimits {.active = 99}, run_process};
    test_support::expect_eq(clamped_low.limits().active, size_t {1}, "the active limit is at least one");
    test_support::expect_eq(clamped_high.limits().active, size_t {8}, "and at most eight");
}

auto test_export_succeeds_end_to_end() -> void {
    Fixture fixture;
    const Json started = fixture.start("event.mp4");
    expect_conforms(*fixture.harness, "start_export", started);
    const std::string run_id = run_id_of(started);
    const Json& start_data = structured(started)["data"];
    test_support::expect_true(run_id.starts_with("run_"), "the run id is distinct from any request id");
    test_support::expect_true(start_data["next_step"].get<std::string>().find(run_id) != std::string::npos,
        "the reply says how to follow the run");
    auto media = size_t {0};
    auto manifests = size_t {0};
    for (const Json& artifact : start_data["artifacts"]) {
        const std::string kind = artifact["kind"].get<std::string>();
        media += kind == "media" ? 1 : 0;
        manifests += kind.starts_with("job_manifest") ? 1 : 0;
        test_support::expect_true(path_from_utf8(artifact["path"].get<std::string>()).is_absolute(),
            "every planned path is exact: " + artifact["path"].get<std::string>());
    }
    test_support::expect_eq(media, size_t {2}, "both clips are listed");
    test_support::expect_true(manifests >= 1, "and the manifests with their exact names");

    test_support::expect_true(fixture.wait_terminal(run_id), "the run finishes");
    const Json status = fixture.status(run_id);
    test_support::expect_eq(status["state"].get<std::string>(), std::string {"succeeded"}, "it succeeded");
    test_support::expect_true(status["terminal"].get<bool>(), "and says so");
    test_support::expect_eq(status["percent"].get<int>(), 100, "all the work is done");
    test_support::expect_eq(status["clips"]["published"].get<int>(), 2, "both clips are published");
    test_support::expect_true(!status.contains("retry_after_seconds"), "a finished run needs no more polling");
    test_support::expect_true(status.contains("finished_at") && status.contains("started_at"), "with its times");

    const Json result = fixture.result(run_id);
    test_support::expect_true(result["terminal"].get<bool>(), "the result is final");
    test_support::expect_eq(result["segments"].size(), size_t {2}, "both clips are listed");
    for (const Json& segment : result["segments"]) {
        test_support::expect_eq(segment["state"].get<std::string>(), std::string {"published"}, "each is published");
        test_support::expect_true(
            std::filesystem::is_regular_file(path_from_utf8(segment["output_path"].get<std::string>())),
            "and exists at its exact path");
        test_support::expect_true(
            segment["verification"]["checked"].get<bool>() && segment["verification"]["passed"].get<bool>(),
            "and was probed again after the run");
    }
    test_support::expect_eq(result["verification"]["passed"].get<int>(), 2, "the verification summary agrees");
    test_support::expect_true(result["errors"].empty(), "there are no errors");
    for (const Json& manifest : result["manifests"]) {
        test_support::expect_eq(
            manifest["state"].get<std::string>(), std::string {"created"}, "each manifest is written");
        const Path path = path_from_utf8(manifest["path"].get<std::string>());
        test_support::expect_true(std::filesystem::is_regular_file(path), "at its exact path");
        test_support::expect_true(
            path_to_utf8(path.filename()).find(status["execution_id"].get<std::string>()) != std::string::npos,
            "named with the run's identity");
    }
    expect_no_leftovers(fixture.videos / "event_chapters", "after a finished run");

    // The run stays readable, unchanged, for the rest of the session.
    test_support::expect_true(fixture.result(run_id) == result, "a finished result never changes");
}

auto test_two_runs_a_queue_and_overflow() -> void {
    Fixture fixture {RunLimits {.active = 2, .waiting = 2}};
    for (const char* const name : {"event.mp4", "plain.mp4", "third.mp4", "fourth.mp4", "fifth.mp4"}) {
        fixture.world.hold(name);
    }
    const std::string first = run_id_of(fixture.start("event.mp4"));
    const std::string second = run_id_of(fixture.start("plain.mp4"));
    const std::string third = run_id_of(fixture.start("third.mp4"));
    const std::string fourth = run_id_of(fixture.start("fourth.mp4"));
    test_support::expect_true(fixture.world.wait_for_active(2), "two exports encode at once");

    const Json third_status = fixture.status(third);
    test_support::expect_eq(third_status["state"].get<std::string>(), std::string {"queued"}, "the third waits");
    test_support::expect_eq(third_status["queue_position"].get<int>(), 1, "first in line");
    test_support::expect_eq(fixture.status(fourth)["queue_position"].get<int>(), 2, "the fourth is second in line");
    test_support::expect_eq(
        fixture.status(first)["state"].get<std::string>(), std::string {"running"}, "the first runs");
    test_support::expect_true(third_status.contains("retry_after_seconds"), "a waiting run is polled too");
    test_support::expect_true(third_status["summary"].get<std::string>().find("position 1") != std::string::npos,
        "and described in a sentence");

    // Overflow is refused before anything is reserved or created.
    const auto before = mcp_test::tree_snapshot(fixture.root.path());
    const Json overflow = fixture.start("fifth.mp4");
    test_support::expect_eq(error_code_of(overflow), std::string {"QUEUE_FULL"}, "a full queue refuses the export");
    test_support::expect_true(structured(overflow)["error"]["retryable"].get<bool>(), "and says to try later");
    test_support::expect_true(before == mcp_test::tree_snapshot(fixture.root.path()), "without touching the disk");

    std::this_thread::sleep_for(std::chrono::milliseconds {100});
    test_support::expect_eq(fixture.world.started(), size_t {2}, "the queued exports have not started");
    test_support::expect_eq(fixture.world.max_active(), size_t {2}, "never more than two encodes at once");

    // First in, first out: finishing the first export starts the third, not the fourth.
    fixture.world.release("event.mp4");
    test_support::expect_true(fixture.wait_terminal(first), "the first export finishes");
    test_support::expect_true(fixture.wait_state(third, "running"), "so the third starts");
    test_support::expect_eq(
        fixture.status(fourth)["state"].get<std::string>(), std::string {"queued"}, "the fourth still waits");
    test_support::expect_eq(fixture.status(fourth)["queue_position"].get<int>(), 1, "and moved up");

    // Listing: newest first, filters and stable pages.
    const Json queued = structured(fixture.call("list_export_jobs", Json {{"state", "queued"}}))["data"];
    test_support::expect_eq(queued["runs"].size(), size_t {1}, "one run is queued");
    const Json page_one = structured(fixture.call("list_export_jobs", Json {{"limit", 2}}))["data"];
    test_support::expect_eq(page_one["runs"].size(), size_t {2}, "a page holds the requested count");
    test_support::expect_eq(page_one["runs"][0]["run_id"].get<std::string>(), fourth, "newest first");
    test_support::expect_eq(page_one["total_matching"].get<int>(), 4, "the total counts every run");
    test_support::expect_eq(page_one["capacity"]["concurrent_limit"].get<int>(), 2, "capacity is reported");
    test_support::expect_true(page_one.contains("next_cursor"), "more pages exist");
    const Json page_two = structured(fixture.call(
        "list_export_jobs", Json {{"limit", 2}, {"cursor", page_one["next_cursor"].get<std::string>()}}))["data"];
    test_support::expect_eq(page_two["runs"].size(), size_t {2}, "the next page holds the rest");
    test_support::expect_eq(page_two["runs"][1]["run_id"].get<std::string>(), first, "down to the oldest");
    test_support::expect_true(!page_two.contains("next_cursor"), "and then there are no more");

    fixture.world.release_all();
    for (const std::string& run_id : {second, third, fourth}) {
        test_support::expect_true(fixture.wait_terminal(run_id), "every export finishes");
        test_support::expect_eq(
            fixture.status(run_id)["state"].get<std::string>(), std::string {"succeeded"}, "and succeeds");
    }
    test_support::expect_eq(fixture.world.max_active(), size_t {2}, "the limit held for the whole session");
    test_support::expect_eq(fixture.harness->runs->occupancy().running, size_t {0}, "nothing is left running");
}

auto test_queue_slot_is_reusable_after_overflow() -> void {
    Fixture fixture {RunLimits {.active = 1, .waiting = 1}};
    fixture.world.hold("event.mp4");
    const std::string first = run_id_of(fixture.start("event.mp4"));
    const std::string second = run_id_of(fixture.start("plain.mp4"));
    test_support::expect_eq(error_code_of(fixture.start("third.mp4")), std::string {"QUEUE_FULL"}, "the queue is full");
    fixture.world.release_all();
    test_support::expect_true(fixture.wait_terminal(first) && fixture.wait_terminal(second), "the others finish");
    test_support::expect_true(!fixture.start("third.mp4")["isError"].get<bool>(), "and the freed place can be used");
}

auto test_cancel_a_queued_run() -> void {
    Fixture fixture {RunLimits {.active = 1, .waiting = 4}};
    fixture.world.hold("event.mp4");
    const std::string running = run_id_of(fixture.start("event.mp4"));
    const std::string queued = run_id_of(fixture.start("plain.mp4"));
    test_support::expect_true(fixture.world.wait_for_active(1), "the first export encodes");
    test_support::expect_eq(
        fixture.status(queued)["state"].get<std::string>(), std::string {"queued"}, "the second waits");

    const Json cancelled = fixture.call("cancel_export", Json {{"run_id", queued}});
    const Json& data = structured(cancelled)["data"];
    test_support::expect_true(data["cancel_accepted"].get<bool>(), "a waiting run is cancelled at once");
    test_support::expect_eq(
        data["run"]["state"].get<std::string>(), std::string {"cancelled"}, "straight to cancelled");
    test_support::expect_true(data["run"]["terminal"].get<bool>(), "and final");
    test_support::expect_true(!std::filesystem::exists(fixture.videos / "plain_chapters"),
        "nothing was written for it, and the folder made for its reservation is gone");

    // The reservation was released: the same paths can be started again.
    const std::string again = run_id_of(fixture.start("plain.mp4"));
    test_support::expect_eq(
        fixture.status(again)["state"].get<std::string>(), std::string {"queued"}, "and wait in line again");

    // Cancelling twice changes nothing.
    const Json twice = fixture.call("cancel_export", Json {{"run_id", queued}});
    test_support::expect_true(!structured(twice)["data"]["cancel_accepted"].get<bool>(), "a second cancel is a no-op");
    test_support::expect_eq(
        structured(twice)["data"]["run"]["state"].get<std::string>(), std::string {"cancelled"}, "still cancelled");

    fixture.world.release_all();
    test_support::expect_true(fixture.wait_terminal(running) && fixture.wait_terminal(again), "the rest finish");
    test_support::expect_eq(
        fixture.status(again)["state"].get<std::string>(), std::string {"succeeded"}, "the restarted export succeeds");
}

auto test_cancel_a_running_run_keeps_finished_clips() -> void {
    Fixture fixture;
    fixture.world.hold("event.mp4", 2);
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.world.wait_for_calls("event.mp4", 2), "the second clip is being encoded");

    const Json cancelled = fixture.call("cancel_export", Json {{"run_id", run_id}});
    const std::string right_after = structured(cancelled)["data"]["run"]["state"].get<std::string>();
    test_support::expect_true(right_after == "cancelling" || right_after == "cancelled", "it stops: " + right_after);
    test_support::expect_true(structured(cancelled)["data"]["cancel_accepted"].get<bool>(), "the request took effect");
    test_support::expect_true(fixture.wait_terminal(run_id), "the run ends");

    const Json result = fixture.result(run_id);
    test_support::expect_eq(
        result["run"]["state"].get<std::string>(), std::string {"cancelled"}, "as cancelled, not failed");
    test_support::expect_eq(
        result["segments"][0]["state"].get<std::string>(), std::string {"published"}, "the finished clip is kept");
    test_support::expect_eq(result["segments"][1]["state"].get<std::string>(),
        std::string {"cancelled"},
        "the interrupted one is cancelled");
    test_support::expect_true(
        std::filesystem::is_regular_file(fixture.clip("event", "01 - Opening.mp4")), "and is on disk");
    test_support::expect_true(!std::filesystem::exists(fixture.clip("event", "02 - Closing.mp4")), "the other is not");
    test_support::expect_eq(result["verification"]["not_checked"].get<int>(),
        1,
        "a cancelled run does not spend time probing: the kept clip is reported as not checked");
    const Json later = structured(fixture.call("verify_outputs", Json {{"run_id", run_id}}))["data"];
    test_support::expect_eq(later["counts"]["passed"].get<int>(), 1, "and verify_outputs confirms it afterwards");
    test_support::expect_eq(
        later["counts"]["not_created"].get<int>(), 1, "while the cancelled clip is reported as never made");
    test_support::expect_true(result["errors"].empty(), "cancellation is not an error");
    auto written = size_t {0};
    for (const Json& manifest : result["manifests"]) {
        written += manifest["state"] == "created" ? 1 : 0;
    }
    test_support::expect_true(written >= 1, "the manifest evidence is written");
    expect_no_leftovers(fixture.videos / "event_chapters", "after a cancelled run");

    const Json repeated = fixture.call("cancel_export", Json {{"run_id", run_id}});
    test_support::expect_true(
        !structured(repeated)["data"]["cancel_accepted"].get<bool>(), "cancelling again is a no-op");
    test_support::expect_eq(structured(repeated)["data"]["run"]["state"].get<std::string>(),
        std::string {"cancelled"},
        "the state is unchanged");
}

auto test_cancel_after_the_run_finished_reports_the_real_state() -> void {
    Fixture fixture;
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.wait_terminal(run_id), "the run finishes");
    const Json cancelled = fixture.call("cancel_export", Json {{"run_id", run_id}});
    test_support::expect_true(!structured(cancelled)["data"]["cancel_accepted"].get<bool>(), "nothing to cancel");
    test_support::expect_eq(structured(cancelled)["data"]["run"]["state"].get<std::string>(),
        std::string {"succeeded"},
        "the completed run keeps its true outcome");
    test_support::expect_eq(
        error_code_of(call_run_tool(*fixture.harness, "cancel_export", Json {{"run_id", "run_missing"}})),
        std::string {"RUN_NOT_FOUND"},
        "an unknown run is not found");
}

auto test_progress_is_derived_from_work() -> void {
    Fixture fixture;
    fixture.world.hold("event.mp4");
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.world.wait_for_active(1), "the clip is being encoded");
    auto last = 0;
    auto seen_progress = false;
    for (auto attempt = 0; attempt < 400 && !seen_progress; ++attempt) {
        const Json status = fixture.status(run_id);
        test_support::expect_true(status["percent"].get<int>() >= last, "progress never goes back");
        last = status["percent"].get<int>();
        seen_progress = last > 0;
        std::this_thread::sleep_for(std::chrono::milliseconds {5});
    }
    test_support::expect_true(seen_progress && last < 100, "progress is partway through while the clip is held");
    const Json status = fixture.status(run_id);
    test_support::expect_eq(status["clips"]["running"].get<int>(), 1, "one clip is being encoded");
    test_support::expect_eq(
        status["current"][0]["name"].get<std::string>(), std::string {"Opening"}, "and it is named");
    test_support::expect_eq(status["clips"]["not_started"].get<int>(), 1, "the other has not started");
    test_support::expect_eq(status["clips"]["published"].get<int>(), 0, "and none is claimed finished");
    const Json partial = fixture.result(run_id);
    test_support::expect_true(!partial["terminal"].get<bool>(), "a result before the end is a partial snapshot");
    test_support::expect_eq(
        partial["segments"][0]["state"].get<std::string>(), std::string {"running"}, "showing the live state");
    fixture.world.release_all();
    test_support::expect_true(fixture.wait_terminal(run_id), "the run finishes");
    test_support::expect_eq(fixture.status(run_id)["percent"].get<int>(), 100, "and reaches the end");
}

auto test_a_failed_encode_is_a_failed_run() -> void {
    Fixture fixture;
    fixture.world.fail_encodes("event.mp4");
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.wait_terminal(run_id), "the run ends");
    const Json result = fixture.result(run_id);
    test_support::expect_eq(
        result["run"]["state"].get<std::string>(), std::string {"failed"}, "a failed encode fails the run");
    test_support::expect_eq(result["run"]["clips"]["failed"].get<int>(), 2, "both clips failed");
    test_support::expect_eq(
        result["errors"][0]["code"].get<std::string>(), std::string {"EXPORT_FAILED"}, "with a stable code");
    test_support::expect_true(
        !std::filesystem::exists(fixture.clip("event", "01 - Opening.mp4")), "and no clip exists");
    test_support::expect_true(result["run"]["summary"].get<std::string>().find("First problem") != std::string::npos,
        "the summary names the first problem");

    // stop_on_first_error leaves the rest unstarted.
    Fixture strict;
    strict.world.fail_encodes("event.mp4");
    const std::string strict_run = run_id_of(strict.call(
        "start_export", Json {{"jobs", Json::array({strict.job("event.mp4")})}, {"stop_on_first_error", true}}));
    test_support::expect_true(strict.wait_terminal(strict_run), "the strict run ends");
    const Json strict_result = strict.result(strict_run);
    test_support::expect_eq(strict_result["run"]["clips"]["failed"].get<int>(), 1, "one clip failed");
    test_support::expect_eq(strict_result["run"]["clips"]["not_started"].get<int>(), 1, "and the other never started");
}

auto test_a_wrong_length_clip_fails_verification() -> void {
    Fixture fixture;
    fixture.world.skew_clips("event.mp4", 4000);
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.wait_terminal(run_id), "the run ends");
    const Json result = fixture.result(run_id);
    test_support::expect_eq(
        result["run"]["state"].get<std::string>(), std::string {"failed"}, "a clip of the wrong length fails the run");
    auto verification_failure = false;
    for (const Json& error : result["errors"]) {
        verification_failure = verification_failure || error["code"] == "VERIFICATION_FAILED";
    }
    test_support::expect_true(verification_failure, "as a verification failure, not a generic one");
}

auto test_a_late_collision_reports_partial_state() -> void {
    Fixture fixture;
    const Path intruder = fixture.clip("event", "02 - Closing.mp4");
    fixture.world.collide("event.mp4", 2, intruder);
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.wait_terminal(run_id), "the run ends");
    const Json result = fixture.result(run_id);
    test_support::expect_eq(result["run"]["state"].get<std::string>(), std::string {"failed"}, "the run fails");
    test_support::expect_eq(
        result["segments"][0]["state"].get<std::string>(), std::string {"published"}, "the first clip is kept");
    test_support::expect_eq(
        result["segments"][1]["state"].get<std::string>(), std::string {"collision"}, "the second collided");
    test_support::expect_eq(
        result["collisions"][0]["path"].get<std::string>(), path_to_utf8(intruder), "the path is named");
    test_support::expect_eq(
        result["collisions"][0]["reason"].get<std::string>(), std::string {"late-publication"}, "as a late collision");
    test_support::expect_eq(
        mcp_test::read_file(intruder), std::string {"someone else's file"}, "the other file is untouched");
    auto collision_error = false;
    for (const Json& error : result["errors"]) {
        collision_error = collision_error || error["code"] == "OUTPUT_COLLISION";
    }
    test_support::expect_true(collision_error, "and reported with its code");
    test_support::expect_eq(result["run"]["clips"]["published"].get<int>(), 1, "only the clip that exists is counted");
    expect_no_leftovers(fixture.videos / "event_chapters", "after a late collision");
}

auto test_start_from_a_plan_and_stale_plans() -> void {
    Fixture fixture;
    const Json planned = fixture.call("plan_export", Json {{"jobs", Json::array({fixture.job("event.mp4")})}});
    const std::string plan_id = structured(planned)["data"]["plan_id"].get<std::string>();

    // A plan whose source changed is refused, and nothing is created.
    write_file(fixture.videos / "event.mp4", "the video was edited and is now longer");
    const auto before = mcp_test::tree_snapshot(fixture.root.path());
    const Json changed = fixture.call("start_export", Json {{"plan_id", plan_id}});
    test_support::expect_eq(
        error_code_of(changed), std::string {"SOURCE_CHANGED"}, "an edited source makes the plan stale");
    test_support::expect_true(!structured(changed)["error"]["details"]["changes"].empty(), "and the change is named");
    test_support::expect_true(before == mcp_test::tree_snapshot(fixture.root.path()), "nothing was created");
    test_support::expect_eq(fixture.harness->runs->occupancy().retained, size_t {0}, "and no run exists");
    write_file(fixture.videos / "event.mp4", "fake bytes of event.mp4");

    // A changed settings file is stale too.
    const Json replanned = fixture.call("plan_export", Json {{"jobs", Json::array({fixture.job("event.mp4")})}});
    const std::string second_plan = structured(replanned)["data"]["plan_id"].get<std::string>();
    write_file(fixture.harness->settings_path, "[encoding]\nx264Crf=25\n");
    test_support::expect_eq(error_code_of(fixture.call("start_export", Json {{"plan_id", second_plan}})),
        std::string {"PLAN_STALE"},
        "changed settings make a plan stale");
    std::filesystem::remove(fixture.harness->settings_path);

    // A clip that appeared since planning is a collision, and is left alone.
    const Json third = fixture.call("plan_export", Json {{"jobs", Json::array({fixture.job("event.mp4")})}});
    const std::string third_plan = structured(third)["data"]["plan_id"].get<std::string>();
    const Path taken = fixture.clip("event", "01 - Opening.mp4");
    write_file(taken, "precious earlier export");
    const Json collided = fixture.call("start_export", Json {{"plan_id", third_plan}});
    test_support::expect_eq(error_code_of(collided), std::string {"OUTPUT_COLLISION"}, "a taken path is a collision");
    test_support::expect_eq(structured(collided)["error"]["details"]["collisions"][0]["path"].get<std::string>(),
        path_to_utf8(taken),
        "naming the path");
    test_support::expect_eq(
        mcp_test::read_file(taken), std::string {"precious earlier export"}, "the file is untouched");
    std::filesystem::remove_all(taken.parent_path());

    // An unknown or evicted plan is not found, and a plan cannot be combined with overrides.
    test_support::expect_eq(
        error_code_of(fixture.call("start_export", Json {{"plan_id", "plan_00000000000000000000000000000000"}})),
        std::string {"PLAN_NOT_FOUND"},
        "an unknown plan id is not found");
    for (auto index = 0; index < 17; ++index) {
        static_cast<void>(fixture.call("plan_export", Json {{"jobs", Json::array({fixture.job("plain.mp4")})}}));
    }
    test_support::expect_eq(error_code_of(fixture.call("start_export", Json {{"plan_id", third_plan}})),
        std::string {"PLAN_NOT_FOUND"},
        "an evicted plan is never rebuilt");
    const Json fresh = fixture.call("plan_export", Json {{"jobs", Json::array({fixture.job("event.mp4")})}});
    const std::string fresh_plan = structured(fresh)["data"]["plan_id"].get<std::string>();
    test_support::expect_eq(
        error_code_of(fixture.call("start_export", Json {{"plan_id", fresh_plan}, {"stop_on_first_error", true}})),
        std::string {"INVALID_ARGUMENT"},
        "a plan cannot be changed while starting");

    // A current plan starts and is recorded on the run.
    const Json started = fixture.call("start_export", Json {{"plan_id", fresh_plan}});
    const std::string run_id = run_id_of(started);
    test_support::expect_eq(
        structured(started)["data"]["run"]["plan_id"].get<std::string>(), fresh_plan, "the run remembers its plan");
    test_support::expect_true(fixture.wait_terminal(run_id), "the run ends");
    test_support::expect_eq(
        fixture.status(run_id)["state"].get<std::string>(), std::string {"succeeded"}, "and succeeds");
}

auto test_start_argument_rules() -> void {
    Fixture fixture;
    test_support::expect_eq(error_code_of(fixture.call("start_export", Json::object())),
        std::string {"INVALID_ARGUMENT"},
        "nothing to start");
    test_support::expect_eq(error_code_of(fixture.call("start_export",
                                Json {{"plan_id", "plan_x"}, {"jobs", Json::array({fixture.job("event.mp4")})}})),
        std::string {"INVALID_ARGUMENT"},
        "a plan and jobs together are refused");
    test_support::expect_eq(error_code_of(fixture.call("get_export_status", Json {{"run_id", "run_nope"}})),
        std::string {"RUN_NOT_FOUND"},
        "an unknown run");
    test_support::expect_eq(error_code_of(fixture.call("get_export_result", Json {{"run_id", "run_nope"}})),
        std::string {"RUN_NOT_FOUND"},
        "has no result");
    test_support::expect_eq(error_code_of(fixture.call("list_export_jobs", Json {{"cursor", "garbage"}})),
        std::string {"INVALID_ARGUMENT"},
        "a bad cursor");
    test_support::expect_eq(
        error_code_of(call_run_tool(*fixture.harness, "get_export_status", Json {{"run_id", std::string(200, 'x')}})),
        std::string {"INVALID_ARGUMENT"},
        "an oversized id is refused by the schema");
    const Json empty = structured(fixture.call("list_export_jobs", Json::object()))["data"];
    test_support::expect_true(empty["runs"].empty() && empty["total_matching"] == 0, "no runs yet");
}

auto test_the_registry_keeps_a_bounded_history() -> void {
    Fixture fixture {RunLimits {.retained = 2}};
    const std::string first = run_id_of(fixture.start("event.mp4"));
    const std::string second = run_id_of(fixture.start("plain.mp4"));
    test_support::expect_true(fixture.wait_terminal(first) && fixture.wait_terminal(second), "both finish");
    const Json refused = fixture.start("third.mp4");
    test_support::expect_eq(
        error_code_of(refused), std::string {"RUN_LIMIT_REACHED"}, "a full history refuses a new run");
    test_support::expect_true(!structured(refused)["error"]["retryable"].get<bool>(), "retrying will not help");
    test_support::expect_eq(
        fixture.status(first)["state"].get<std::string>(), std::string {"succeeded"}, "history is never evicted");
}

auto test_separate_servers_cannot_clobber_each_other() -> void {
    Fixture fixture;
    const auto other = mcp_test::make_run_harness(fixture.world, fixture.root.path());
    fixture.world.hold("event.mp4");
    const std::string first = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.world.wait_for_active(1), "the first server encodes");

    // The second server finds the destinations reserved by the first.
    const Json refused =
        call_run_tool(*other, "start_export", Json {{"jobs", Json::array({fixture.job("event.mp4")})}});
    test_support::expect_eq(error_code_of(refused), std::string {"OUTPUT_COLLISION"}, "the second server is refused");
    test_support::expect_eq(structured(refused)["error"]["details"]["collisions"][0]["reason"].get<std::string>(),
        std::string {"reserved-by-other-run"},
        "because another run holds the paths");
    fixture.world.release_all();
    test_support::expect_true(fixture.wait_terminal(first), "the first finishes");
    const std::string clip_bytes = mcp_test::read_file(fixture.clip("event", "01 - Opening.mp4"));

    // Afterwards the clips exist and are protected.
    const Json again = call_run_tool(*other, "start_export", Json {{"jobs", Json::array({fixture.job("event.mp4")})}});
    test_support::expect_eq(error_code_of(again), std::string {"OUTPUT_COLLISION"}, "the clips now exist");
    test_support::expect_eq(structured(again)["error"]["details"]["collisions"][0]["reason"].get<std::string>(),
        std::string {"target-exists"},
        "and are named as existing");
    test_support::expect_eq(mcp_test::read_file(fixture.clip("event", "01 - Opening.mp4")), clip_bytes, "unchanged");
}

auto test_shutdown_cancels_everything_and_keeps_clips() -> void {
    Fixture fixture {RunLimits {.active = 2, .waiting = 4}};
    for (const char* const name : {"event.mp4", "plain.mp4", "third.mp4"}) {
        fixture.world.hold(name);
    }
    const std::string first = run_id_of(fixture.start("event.mp4"));
    const std::string second = run_id_of(fixture.start("plain.mp4"));
    const std::string waiting = run_id_of(fixture.start("third.mp4"));
    test_support::expect_true(fixture.world.wait_for_active(2), "two exports encode");

    fixture.harness->runs->shutdown();
    test_support::expect_eq(fixture.world.active(), size_t {0}, "no encode is left running");
    for (const std::string& run_id : {first, second, waiting}) {
        test_support::expect_eq(
            fixture.status(run_id)["state"].get<std::string>(), std::string {"cancelled"}, "every run is cancelled");
    }
    test_support::expect_true(
        !std::filesystem::exists(fixture.videos / "third_chapters"), "the waiting run wrote nothing");
    test_support::expect_eq(
        error_code_of(fixture.start("fourth.mp4")), std::string {"SHUTTING_DOWN"}, "no export is accepted afterwards");
    fixture.harness->runs->shutdown();

    // The waiting run's paths were released.
    fixture.world.release_all();
    const auto successor = mcp_test::make_run_harness(fixture.world, fixture.root.path());
    const Json restarted =
        call_run_tool(*successor, "start_export", Json {{"jobs", Json::array({fixture.job("third.mp4")})}});
    test_support::expect_true(!restarted["isError"].get<bool>(), "a new server can use them");
    test_support::expect_true(
        successor->runs->wait_until_terminal(structured(restarted)["data"]["run_id"].get<std::string>(), wait_limit),
        "and finish");
}

auto test_verify_outputs() -> void {
    Fixture fixture;
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.wait_terminal(run_id), "the run ends");
    const Json verified = fixture.call("verify_outputs", Json {{"run_id", run_id}});
    test_support::expect_true(structured(verified)["data"]["all_passed"].get<bool>(), "a finished run verifies");
    test_support::expect_eq(structured(verified)["data"]["counts"]["passed"].get<int>(), 2, "both clips");

    // A manifest from the run verifies the same clips, and a tampered claim is caught.
    Path manifest;
    const Json finished = fixture.result(run_id);
    for (const Json& entry : finished["manifests"]) {
        if (entry["kind"] == "job_manifest_json") {
            manifest = path_from_utf8(entry["path"].get<std::string>());
        }
    }
    test_support::expect_true(!manifest.empty(), "the run wrote a JSON manifest");
    const Json from_manifest = fixture.call("verify_outputs", Json {{"manifest_path", path_to_utf8(manifest)}});
    test_support::expect_true(
        structured(from_manifest)["data"]["all_passed"].get<bool>(), "the manifest's clips verify");
    test_support::expect_eq(
        structured(from_manifest)["data"]["source"].get<std::string>(), std::string {"manifest"}, "from the manifest");

    // Damage the first clip: it no longer matches, and the report says which.
    write_file(fixture.clip("event", "01 - Opening.mp4"), "FAKECLIP 99000");
    const Json damaged = fixture.call("verify_outputs", Json {{"run_id", run_id}});
    test_support::expect_true(!structured(damaged)["data"]["all_passed"].get<bool>(), "a wrong clip is caught");
    test_support::expect_eq(structured(damaged)["data"]["counts"]["failed"].get<int>(), 1, "exactly one");
    test_support::expect_true(!structured(damaged)["data"]["discrepancies"].empty(), "with a discrepancy to read");
    std::filesystem::remove(fixture.clip("event", "02 - Closing.mp4"));
    const Json missing = fixture.call("verify_outputs", Json {{"run_id", run_id}});
    test_support::expect_eq(structured(missing)["data"]["counts"]["failed"].get<int>(), 2, "a missing clip fails too");

    // The manifest is only a list of claims: a path outside what it lists is never followed, bad paths are not read.
    const Path hostile = fixture.root.path() / "hostile.json";
    write_file(hostile,
        R"({"schemaVersion":1,"segments":[{"index":1,"name":"x","durationMs":1000,"outputPath":"relative/clip.mp4","processState":"success",)"
        R"("plannedCommand":["rm","-rf","/"]},{"index":2,"name":"y","durationMs":1000,"outputPath":"https://example.com/a.mp4","processState":"success"}]})");
    const Json hostile_result = fixture.call("verify_outputs", Json {{"manifest_path", path_to_utf8(hostile)}});
    test_support::expect_eq(
        structured(hostile_result)["data"]["counts"]["not_checked"].get<int>(), 2, "unusable paths are not probed");
    test_support::expect_true(!structured(hostile_result)["data"]["all_passed"].get<bool>(), "and do not pass");

    write_file(fixture.root.path() / "plain.json", "[1,2,3]");
    test_support::expect_eq(error_code_of(fixture.call("verify_outputs",
                                Json {{"manifest_path", path_to_utf8(fixture.root.path() / "plain.json")}})),
        std::string {"INVALID_ARGUMENT"},
        "a file that is not a manifest is refused");
    test_support::expect_eq(error_code_of(fixture.call("verify_outputs", Json::object())),
        std::string {"INVALID_ARGUMENT"},
        "one of the two is required");
    test_support::expect_eq(error_code_of(fixture.call("verify_outputs", Json {{"run_id", "run_missing"}})),
        std::string {"RUN_NOT_FOUND"},
        "an unknown run");
}

auto test_a_hardware_encoder_that_cannot_run_fails_the_start() -> void {
    Fixture fixture;
    fixture.world.fail_hardware_tests();
    const EncoderPlatform platform = current_encoder_platform();
    auto eligible = std::string {};
    auto ineligible = std::string {};
    for (const EncoderKind kind : {EncoderKind::HevcNvenc, EncoderKind::HevcVideoToolbox}) {
        const bool allowed = encoder_platform_eligible(encoder_descriptor(kind), platform);
        (allowed ? eligible : ineligible) = std::string {encoder_kind_name(kind)};
    }
    const auto start_with = [&](const std::string& encoder) -> Json {
        auto job = fixture.job("event.mp4");
        job["settings"] = Json {{"encoder", encoder}};
        return fixture.call("start_export", Json {{"jobs", Json::array({job})}});
    };
    for (const std::string& encoder : {eligible, ineligible}) {
        if (encoder.empty()) {
            continue;
        }
        const auto before = mcp_test::tree_snapshot(fixture.root.path());
        const Json refused = start_with(encoder);
        test_support::expect_eq(
            error_code_of(refused), std::string {"ENCODER_UNAVAILABLE"}, encoder + " fails visibly");
        test_support::expect_true(before == mcp_test::tree_snapshot(fixture.root.path()), "and creates nothing");
    }
    test_support::expect_eq(fixture.harness->runs->occupancy().retained, size_t {0}, "no run was made");
}

auto test_capabilities_report_the_runs() -> void {
    Fixture fixture {RunLimits {.active = 3, .waiting = 5}};
    const Json result = fixture.call("get_capabilities", Json::object());
    const Json& data = structured(result)["data"];
    test_support::expect_true(data["features"]["export_execution"].get<bool>(), "exports can run");
    test_support::expect_eq(data["runs"]["concurrent_limit"].get<int>(), 3, "the active limit is reported");
    test_support::expect_eq(data["runs"]["waiting_limit"].get<int>(), 5, "and the queue bound");
    test_support::expect_eq(data["server"]["tools"].size(), size_t {13}, "all thirteen tools are listed");
    test_support::expect_true(data["runs"]["child_containment"].contains("method"), "and how children are contained");
}

auto test_each_tool_describes_polling() -> void {
    Fixture fixture;
    for (const std::string_view name : {"start_export", "get_export_status"}) {
        const std::string description = fixture.harness->registry.find(name)->description;
        test_support::expect_true(description.find("wait_seconds") != std::string::npos,
            std::string {name} + " tells a model to call the status tool with wait_seconds");
    }
    test_support::expect_true(
        fixture.harness->registry.find("get_export_result")->description.find("terminal true") != std::string::npos,
        "the result tool says when to call it");
}

[[nodiscard]] auto timed_status(
    const Fixture& fixture, const std::string& run_id, const int wait_seconds, double& seconds) -> Json {
    const auto began = std::chrono::steady_clock::now();
    const Json result = fixture.call("get_export_status", Json {{"run_id", run_id}, {"wait_seconds", wait_seconds}});
    seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    test_support::expect_true(!result["isError"].get<bool>(), "the status call succeeds");
    return structured(result)["data"];
}

auto test_status_waits_for_progress() -> void {
    Fixture fixture;
    fixture.world.hold("event.mp4");
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.world.wait_for_active(1), "the clip is being encoded");
    for (auto attempt = 0; attempt < 400 && fixture.status(run_id)["percent"].get<int>() == 0; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds {5});
    }
    const Json plain = fixture.status(run_id);
    test_support::expect_true(plain.contains("retry_after_seconds"), "every unfinished status says how long to wait");
    test_support::expect_true(
        plain["retry_after_seconds"].get<int>() >= 1 && plain["retry_after_seconds"].get<int>() <= 30,
        "within what wait_seconds allows");
    test_support::expect_true(plain["summary"].get<std::string>().find("wait_seconds") != std::string::npos,
        "and the summary says to call again with wait_seconds");

    // Nothing changes: the call waits for the time it was given, then answers.
    auto seconds = 0.0;
    const Json quiet = timed_status(fixture, run_id, 1, seconds);
    test_support::expect_true(seconds >= 0.9 && seconds < 8.0, "it waited about a second");
    test_support::expect_eq(quiet["state"].get<std::string>(), std::string {"running"}, "and the run is still running");
    test_support::expect_eq(quiet["clips"]["published"].get<int>(), 0, "with nothing finished");

    // Without wait_seconds it answers at once.
    static_cast<void>(timed_status(fixture, run_id, 0, seconds));
    test_support::expect_true(seconds < 0.5, "wait_seconds 0 answers at once");

    // A change ends the wait early.
    auto releaser = std::jthread {[&fixture]() -> void {
        std::this_thread::sleep_for(std::chrono::milliseconds {300});
        fixture.world.release_all();
    }};
    const Json changed = timed_status(fixture, run_id, 25, seconds);
    test_support::expect_true(seconds < 15.0, "a clip finishing ends a long wait early");
    test_support::expect_true(changed["clips"]["published"].get<int>() >= 1 || changed["terminal"].get<bool>()
            || changed["percent"].get<int>() >= quiet["percent"].get<int>() + 10,
        "and the answer shows the change");

    // A finished run answers at once, whatever the wait.
    test_support::expect_true(fixture.wait_terminal(run_id), "the run ends");
    const Json done = timed_status(fixture, run_id, 25, seconds);
    test_support::expect_true(seconds < 1.0 && done["terminal"].get<bool>(), "a terminal run does not wait");
    test_support::expect_eq(
        error_code_of(
            call_run_tool(*fixture.harness, "get_export_status", Json {{"run_id", run_id}, {"wait_seconds", 31}})),
        std::string {"INVALID_ARGUMENT"},
        "the wait is bounded at thirty seconds");
}

auto test_a_waiting_status_call_ends_on_cancellation_and_shutdown() -> void {
    Fixture fixture;
    fixture.world.hold("event.mp4");
    const std::string run_id = run_id_of(fixture.start("event.mp4"));
    test_support::expect_true(fixture.world.wait_for_active(1), "the clip is being encoded");
    for (auto attempt = 0; attempt < 400 && fixture.status(run_id)["percent"].get<int>() == 0; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds {5});
    }

    // The client cancels the request.
    auto stop = std::stop_source {};
    auto canceller = std::jthread {[&stop]() -> void {
        std::this_thread::sleep_for(std::chrono::milliseconds {200});
        stop.request_stop();
    }};
    const auto began = std::chrono::steady_clock::now();
    const Json cancelled = fixture.harness->registry.call(*fixture.harness->registry.find("get_export_status"),
        Json {{"run_id", run_id}, {"wait_seconds", 30}},
        stop.get_token());
    test_support::expect_true(
        std::chrono::steady_clock::now() - began < std::chrono::seconds {10}, "a cancelled request stops waiting");
    test_support::expect_true(!cancelled["isError"].get<bool>(), "and still answers");

    // The server shuts down while a call waits.
    auto closer = std::jthread {[&fixture]() -> void {
        std::this_thread::sleep_for(std::chrono::milliseconds {200});
        fixture.harness->runs->shutdown();
    }};
    double seconds = 0.0;
    const Json last = timed_status(fixture, run_id, 30, seconds);
    test_support::expect_true(seconds < 15.0, "shutdown ends a long wait");
    test_support::expect_true(last["state"] == "cancelled" || last["state"] == "cancelling", "and the run is stopping");
}

auto test_null_means_absent() -> void {
    Fixture fixture;
    auto job = fixture.job("event.mp4");
    job["output_directory"] = nullptr;
    job["settings"] = Json {{"crf", nullptr}, {"preset", nullptr}};
    const Json started = fixture.call("start_export",
        Json {{"plan_id", nullptr},
            {"jobs", Json::array({job})},
            {"batch", nullptr},
            {"aggregate_json_path", nullptr},
            {"aggregate_csv_path", nullptr},
            {"stop_on_first_error", nullptr}});
    const std::string run_id = run_id_of(started);
    test_support::expect_true(fixture.wait_terminal(run_id), "the run ends");
    test_support::expect_eq(
        fixture.status(run_id)["state"].get<std::string>(), std::string {"succeeded"}, "and succeeds");

    test_support::expect_true(
        !fixture.call("list_export_jobs", Json {{"state", nullptr}, {"cursor", nullptr}, {"limit", nullptr}})["isError"]
             .get<bool>(),
        "null filters list everything");
    test_support::expect_true(
        !fixture
             .call("get_export_result",
                 Json {{"run_id", run_id}, {"segment_offset", nullptr}, {"segment_limit", nullptr}})["isError"]
             .get<bool>(),
        "null paging is ignored");
    test_support::expect_true(
        !fixture.call("get_export_status", Json {{"run_id", run_id}, {"wait_seconds", nullptr}})["isError"].get<bool>(),
        "a null wait is no wait");
    const Json planned = fixture.call("plan_export",
        Json {{"jobs", Json::array({fixture.job("plain.mp4")})},
            {"batch", nullptr},
            {"include_commands", nullptr},
            {"aggregate_json_path", nullptr}});
    test_support::expect_true(!planned["isError"].get<bool>(), "plan_export treats null as absent too");

    // A required argument that is null is reported as missing.
    const Json missing = call_run_tool(*fixture.harness, "get_export_status", Json {{"run_id", nullptr}});
    test_support::expect_eq(error_code_of(missing), std::string {"INVALID_ARGUMENT"}, "a null run_id is refused");
    test_support::expect_true(
        structured(missing)["error"]["message"].get<std::string>().find("run_id") != std::string::npos,
        "naming the field");

    // The text "null" is a relative path, refused like any other, with a hint that optional fields can be left out.
    const Json text = fixture.call(
        "plan_export", Json {{"jobs", Json::array({fixture.job("plain.mp4")})}, {"aggregate_json_path", "null"}});
    test_support::expect_eq(error_code_of(text), std::string {"INVALID_ARGUMENT"}, "a relative path is refused");
    test_support::expect_true(
        structured(text)["error"]["hint"].get<std::string>().find("left out") != std::string::npos,
        "and the hint says optional fields can be left out");

    // A file really named null is a valid source, and a missing one is the ordinary not-found error with the hint.
    write_file(fixture.videos / "null", "bytes of a file named null");
    const Json named_null = fixture.call("plan_export",
        Json {{"jobs",
            Json::array({Json {{"source", path_to_utf8(fixture.videos / "null")},
                {"chapter_source", fixture.job("plain.mp4")["chapter_source"]}}})}});
    test_support::expect_true(!named_null["isError"].get<bool>() || error_code_of(named_null) != "SOURCE_NOT_FOUND",
        "a file named null is found like any other");
    const Json missing_null = fixture.call("plan_export",
        Json {{"jobs",
            Json::array({Json {{"source", path_to_utf8(fixture.videos / "no folder" / "null")},
                {"chapter_source", fixture.job("plain.mp4")["chapter_source"]}}})}});
    test_support::expect_eq(
        error_code_of(missing_null), std::string {"SOURCE_NOT_FOUND"}, "a missing file is not found");
    test_support::expect_true(
        structured(missing_null)["error"]["hint"].get<std::string>().find("left out") != std::string::npos,
        "with a hint that optional fields can be left out");
}

[[nodiscard]] auto one_chapter(const std::string& name, const std::string& output_name = {}) -> Json {
    auto chapter = Json {{"name", name}, {"start", "00:00:00.000"}, {"end", "00:00:02.500"}};
    if (!output_name.empty()) {
        chapter["outputName"] = output_name;
    }
    return Json {{"kind", "inline"}, {"chapters", Json::array({chapter})}};
}

auto test_names_are_checked_against_the_platform_limit() -> void {
    Fixture fixture;
    const auto plan_with = [&](const Json& chapters) -> Json {
        return fixture.call("plan_export",
            Json {
                {"jobs", Json::array({Json {{"source", fixture.video("event.mp4")}, {"chapter_source", chapters}}})}});
    };

    // Long titles are fine until the file name they make is too long for the platform (255 bytes or UTF-16 units).
    const Json long_title = plan_with(one_chapter(std::string(200, 'a')));
    test_support::expect_true(
        !long_title["isError"].get<bool>(), "a 200 character title makes a valid file name: " + long_title.dump());
    const Json long_override = plan_with(one_chapter("Short", std::string(240, 'b')));
    test_support::expect_true(!long_override["isError"].get<bool>(), "so does a 240 character outputName");

    const Json too_long = plan_with(one_chapter(std::string(300, 'a')));
    test_support::expect_eq(error_code_of(too_long),
        std::string {"OUTPUT_PATH_TOO_LONG"},
        "a title that makes a 306 character name is refused");
    const Json& problem = structured(too_long)["error"]["details"]["problems"][0];
    test_support::expect_eq(problem["chapter_index"].get<int>(), 0, "naming the clip");
    test_support::expect_true(
        problem["problem"].get<std::string>().find("255") != std::string::npos, "and the real limit");
    test_support::expect_true(
        structured(too_long)["error"]["message"].get<std::string>().find("Chapter 1") != std::string::npos,
        "the message names the chapter");
    test_support::expect_true(structured(too_long)["error"]["retryable"].get<bool>(), "and it can be fixed");

    // A multi-byte title is measured in the platform's own unit.
    auto cjk = std::string {};
    for (auto index = 0; index < 100; ++index) {
        cjk += "æº";
    }
    const Json bytes = plan_with(one_chapter(cjk));
#ifdef _WIN32
    test_support::expect_true(!bytes["isError"].get<bool>(), "100 CJK characters are 100 UTF-16 units on Windows");
#else
    test_support::expect_eq(
        error_code_of(bytes), std::string {"OUTPUT_PATH_TOO_LONG"}, "100 CJK characters are 300 bytes, over NAME_MAX");
#endif

    // Starting directly applies the same check and creates nothing.
    const auto before = mcp_test::tree_snapshot(fixture.root.path());
    const Json refused = fixture.call("start_export",
        Json {{"jobs",
            Json::array({Json {
                {"source", fixture.video("event.mp4")}, {"chapter_source", one_chapter(std::string(300, 'a'))}}})}});
    test_support::expect_eq(
        error_code_of(refused), std::string {"OUTPUT_PATH_TOO_LONG"}, "start_export refuses it too");
    test_support::expect_true(before == mcp_test::tree_snapshot(fixture.root.path()), "without touching the disk");
}

auto test_there_is_no_limit_on_jobs_or_clips() -> void {
    Fixture fixture;
    auto chapters = Json::array();
    for (auto index = 0; index < 255; ++index) {
        chapters.push_back(
            Json {{"name", std::format("c{}", index)}, {"start", index * 1000}, {"end", (index + 1) * 1000}});
    }
    auto jobs = Json::array();
    for (auto index = 0; index < 8; ++index) {
        jobs.push_back(Json {{"source", fixture.video("long.mp4")},
            {"chapter_source", Json {{"kind", "inline"}, {"chapters", chapters}}},
            {"output_directory", path_to_utf8(fixture.root.path() / std::format("out {}", index))}});
    }
    const Json planned = fixture.call("plan_export", Json {{"jobs", jobs}});
    test_support::expect_true(
        !planned["isError"].get<bool>(), "eight videos of 255 chapters plan: " + planned.dump().substr(0, 300));
    test_support::expect_eq(structured(planned)["data"]["totals"]["clips"].get<int>(), 2040, "all 2040 clips");
    const std::string run_id = run_id_of(fixture.call("start_export", Json {{"jobs", jobs}}));
    test_support::expect_true(
        fixture.harness->runs->wait_until_terminal(run_id, std::chrono::seconds {120}), "the run ends");
    const Json result =
        structured(fixture.call("get_export_result", Json {{"run_id", run_id}, {"segment_limit", 600}}))["data"];
    test_support::expect_eq(result["run"]["state"].get<std::string>(), std::string {"succeeded"}, "it succeeds");
    test_support::expect_eq(result["run"]["clips"]["published"].get<int>(), 2040, "every clip is published");
    test_support::expect_eq(result["segments_total"].get<int>(), 2040, "and every one is kept");
    test_support::expect_eq(result["jobs_total"].get<int>(), 8, "for all eight videos");
    test_support::expect_true(result.contains("next_segment_offset"), "the long result is paged");
}

auto test_the_request_line_bound_is_a_memory_bound() -> void {
    test_support::expect_eq(
        ServerLimits {}.maximum_line_bytes, size_t {16 * 1024 * 1024}, "a request line may be 16 MiB");
}

} // namespace

auto main() -> int {
    // The server does this at startup: a batch of thousands of clips holds a lock file open for each.
    static_cast<void>(raise_descriptor_limit());
    test_state_names();
    test_export_succeeds_end_to_end();
    test_two_runs_a_queue_and_overflow();
    test_queue_slot_is_reusable_after_overflow();
    test_cancel_a_queued_run();
    test_cancel_a_running_run_keeps_finished_clips();
    test_cancel_after_the_run_finished_reports_the_real_state();
    test_progress_is_derived_from_work();
    test_a_failed_encode_is_a_failed_run();
    test_a_wrong_length_clip_fails_verification();
    test_a_late_collision_reports_partial_state();
    test_start_from_a_plan_and_stale_plans();
    test_start_argument_rules();
    test_the_registry_keeps_a_bounded_history();
    test_separate_servers_cannot_clobber_each_other();
    test_shutdown_cancels_everything_and_keeps_clips();
    test_verify_outputs();
    test_a_hardware_encoder_that_cannot_run_fails_the_start();
    test_capabilities_report_the_runs();
    test_each_tool_describes_polling();
    test_status_waits_for_progress();
    test_a_waiting_status_call_ends_on_cancellation_and_shutdown();
    test_null_means_absent();
    test_names_are_checked_against_the_platform_limit();
    test_there_is_no_limit_on_jobs_or_clips();
    test_the_request_line_bound_is_a_memory_bound();
    return 0;
}
