#include "mcp_test_support.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <thread>

using namespace vidchopper;
using namespace vidchopper::mcp;
using mcp_test::call_tool;
using mcp_test::FakeFfprobe;
using mcp_test::FakeMedia;
using mcp_test::structured;
using mcp_test::TempDir;
using mcp_test::write_file;

namespace {

auto test_ids_and_eviction() -> void {
    auto store = PlanStore {2};
    const std::string first = store.add(StoredPlan {});
    const std::string second = store.add(StoredPlan {});
    test_support::expect_true(
        first.starts_with("plan_") && first.size() == 5 + 32, "an id is 'plan_' and 32 hex digits");
    test_support::expect_true(first != second, "ids differ");
    test_support::expect_true(store.find(first) != nullptr && store.find(second) != nullptr, "both plans are found");
    test_support::expect_eq(store.find(first)->id, first, "the stored plan carries its id");

    const std::string third = store.add(StoredPlan {});
    test_support::expect_eq(store.size(), size_t {2}, "the store is bounded");
    test_support::expect_true(store.find(first) == nullptr, "the oldest plan is evicted");
    test_support::expect_true(store.find(second) != nullptr && store.find(third) != nullptr, "newer plans stay");
    test_support::expect_true(
        store.find("plan_00000000000000000000000000000000") == nullptr, "an unknown id finds nothing");
    test_support::expect_true(store.find("") == nullptr, "an empty id finds nothing");

    auto unique = std::set<std::string> {};
    auto many = PlanStore {4};
    for (auto index = 0; index < 200; ++index) {
        unique.insert(many.add(StoredPlan {}));
    }
    test_support::expect_eq(unique.size(), size_t {200}, "ids do not repeat");
    test_support::expect_eq(many.size(), size_t {4}, "the store stays at its capacity");

    auto tiny = PlanStore {0};
    static_cast<void>(tiny.add(StoredPlan {}));
    test_support::expect_eq(tiny.size(), size_t {1}, "a zero capacity still keeps the newest plan");
}

[[nodiscard]] auto plan_with(const mcp_test::ToolHarness& harness,
    const std::string& source,
    const Json& chapter_source) -> std::shared_ptr<const StoredPlan> {
    const Json result = call_tool(harness,
        "plan_export",
        Json {{"jobs", Json::array({Json {{"source", source}, {"chapter_source", chapter_source}}})}});
    test_support::expect_true(!result["isError"].get<bool>(), "the plan should succeed: " + result.dump());
    return harness.context->plans->find(structured(result)["data"]["plan_id"].get<std::string>());
}

auto expect_change(const StoredPlan& plan, const std::string& fragment, const std::string& message) -> void {
    const std::vector<std::string> changes = describe_plan_changes(plan);
    bool found = false;
    for (const std::string& change : changes) {
        found = found || change.find(fragment) != std::string::npos;
    }
    test_support::expect_true(found, message + " (changes: " + std::to_string(changes.size()) + ")");
}

auto test_staleness() -> void {
    const TempDir root {"plans"};
    FakeFfprobe ffprobe;
    ffprobe.add("event.mp4", FakeMedia {});
    const Path source = root.path() / "videos" / "event.mp4";
    const Path chapter_file = root.path() / "videos" / "event.json";
    write_file(source, "first bytes");
    write_file(chapter_file, R"({"version":1,"chapters":[{"name":"One","start":0,"end":2000}]})");
    const auto harness = mcp_test::make_harness(ffprobe, root.path());

    const auto plan =
        plan_with(*harness, path_to_utf8(source), Json {{"kind", "file"}, {"path", path_to_utf8(chapter_file)}});
    test_support::expect_true(plan != nullptr, "the plan is stored");
    test_support::expect_true(describe_plan_changes(*plan).empty(), "a fresh plan has no changes");
    test_support::expect_eq(
        plan->resolution.identities.size(), size_t {1}, "the plan binds the source and chapter file identity");
    test_support::expect_true(
        plan->resolution.identities[0].chapter_source.path.has_value(), "including the ChapterFile path");

    // A changed ChapterFile makes the plan stale.
    std::this_thread::sleep_for(std::chrono::milliseconds {20});
    write_file(chapter_file, R"({"version":1,"chapters":[{"name":"One","start":0,"end":3000}]})");
    expect_change(*plan, "changed on disk", "an edited ChapterFile is reported");
    std::filesystem::remove(chapter_file);
    expect_change(*plan, "no longer exists", "a deleted ChapterFile is reported");
    write_file(chapter_file, R"({"version":1,"chapters":[{"name":"One","start":0,"end":2000}]})");

    // A changed source makes it stale.
    write_file(source, "second, longer bytes");
    expect_change(*plan, "event.mp4", "an edited source is reported");
    std::filesystem::remove(source);
    expect_change(*plan, "no longer exists", "a deleted source is reported");
    write_file(source, "first bytes");

    // A planned clip that appears later is a collision.
    const Path clip = root.path() / "videos" / "event_chapters" / "01 - One.mp4";
    write_file(clip, "someone else's file");
    expect_change(*plan, "is now taken", "an output created after planning is reported");
    test_support::expect_eq(mcp_test::read_file(clip), std::string {"someone else's file"}, "and left alone");
    std::filesystem::remove_all(clip.parent_path());

    // A changed CLI settings file makes it stale.
    write_file(harness->settings_path, "[encoding]\nx264Crf=25\n");
    expect_change(*plan, "settings", "a new settings file is reported");
}

[[nodiscard]] auto create_only_segment(
    const Path& source, const u16 index, const Path& output) -> PlannedExportSegment {
    return PlannedExportSegment {
        .chapter_index = index,
        .output_path = output,
        .command = {"ffmpeg", "-n", "-protocol_whitelist", "file", "-i", path_to_utf8(source), path_to_utf8(output)},
    };
}

auto test_collision_finder() -> void {
    const TempDir root {"collisions"};
    auto job = ResolvedExportJob {};
    job.create_only = true;
    job.metadata.source_path = root.path() / "source.mp4";
    job.output_directory = root.path() / "out";
    job.segments.push_back(create_only_segment(job.metadata.source_path, 0, job.output_directory / "a.mp4"));
    job.segments.push_back(create_only_segment(job.metadata.source_path, 1, root.path() / "source.mp4"));
    write_file(root.path() / "source.mp4", "x");

    std::vector<ResolvedExportJob> jobs {job};
    const std::vector<ResolvedJobIdentity> identities {ResolvedJobIdentity {.job_index = 0}};
    auto report = find_plan_collisions(jobs, identities, std::nullopt, std::nullopt);
    test_support::expect_true(report.errors.empty(), "a create-only plan has no policy errors");
    test_support::expect_eq(report.collisions.size(), size_t {1}, "only the clip that replaces the source collides");
    test_support::expect_eq(report.collisions[0].reason, std::string {"input-alias"}, "named as the input it aliases");
    test_support::expect_eq(report.collisions[0].segment_index.value_or(99), size_t {1}, "at its chapter");
    test_support::expect_eq(report.collisions[0].job_index.value_or(99), size_t {0}, "and its job");

    // An output folder that is a file is a collision at the folder.
    write_file(root.path() / "out", "I am a file");
    report = find_plan_collisions(jobs, identities, std::nullopt, std::nullopt);
    bool parent_blocked = false;
    for (const PlanCollision& collision : report.collisions) {
        parent_blocked = parent_blocked || collision.reason == "parent-not-directory";
    }
    test_support::expect_true(parent_blocked, "a file where the folder should be");

    // Both aggregate manifests may not share one path.
    std::filesystem::remove(root.path() / "out");
    const Path same = root.path() / "all.json";
    report = find_plan_collisions(jobs, identities, same, same);
    bool duplicate = false;
    for (const PlanCollision& collision : report.collisions) {
        duplicate = duplicate || collision.reason == "duplicate-planned-path";
    }
    test_support::expect_true(duplicate, "the same aggregate path twice is a collision");

    // An aggregate that exists is a collision, and a job that was not planned create-only is a policy error.
    write_file(root.path() / "taken.json", "mine");
    report = find_plan_collisions(jobs, identities, root.path() / "taken.json", std::nullopt);
    bool aggregate_taken = false;
    for (const PlanCollision& collision : report.collisions) {
        aggregate_taken = aggregate_taken || (collision.reason == "target-exists" && !collision.job_index.has_value());
    }
    test_support::expect_true(aggregate_taken, "an existing aggregate path is a collision without a job");
    jobs[0].create_only = false;
    report = find_plan_collisions(jobs, identities, std::nullopt, std::nullopt);
    test_support::expect_true(!report.errors.empty(), "a job not planned create-only is refused");
    test_support::expect_eq(
        mcp_test::read_file(root.path() / "taken.json"), std::string {"mine"}, "nothing was touched");
}

} // namespace

auto main() -> int {
    test_ids_and_eviction();
    test_staleness();
    test_collision_finder();
    return 0;
}
