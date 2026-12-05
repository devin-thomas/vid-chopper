#include "core/path_utils.hpp"
#include "services/create_only_export.hpp"
#include "services/export_engine.hpp"
#include "services/export_planner.hpp"
#include "services/process_runner.hpp"
#include "test_links.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace vidchopper;
using test_process_support::list_names;
using test_process_support::read_file;
using test_process_support::wait_for_file;
using test_process_support::write_file;

namespace {

[[nodiscard]] auto contains(const std::string& text, const std::string& needle) -> bool {
    return text.find(needle) != std::string::npos;
}

[[nodiscard]] auto make_job(
    const Path& root, const bool create_only = true, const bool stop_on_first_error = false) -> ResolvedExportJob {
    auto settings = ExportSettings {};
    settings.ffmpeg_path = "/fake/ffmpeg";
    settings.container_mode = ContainerMode::Mp4;
    settings.stop_on_first_error = stop_on_first_error;
    settings.verify_output_durations = false;
    settings.write_json_manifest = true;
    settings.write_csv_manifest = true;
    const auto input = OutputPlanInput {
        .metadata =
            VideoMetadata {
                .source_path = root / "source clips" / "match.mkv",
                .duration_ms = 6000,
                .frame_rate = FrameRate {.numerator = 60, .denominator = 1},
                .source_extension = ".mkv",
            },
        .output_directory = root / "out",
        .chapters =
            {
                {.name = "Intro", .start_ms = 0, .end_ms = 2000},
                {.name = "Match", .start_ms = 2000, .end_ms = 4000},
                {.name = "Outro", .start_ms = 4000, .end_ms = 6000},
            },
        .settings = settings,
        .environment = EncoderEnvironment {},
        .create_only = create_only,
    };
    OutputPlanResult plan = plan_outputs({input});
    test_support::expect_true(plan.ok(), "the test job should plan");
    return std::move(plan.jobs.front());
}

// A fake ffmpeg: records every request, then writes the output named by the last argument. `on_call` runs first
// and may create files behind the engine's back or ask for a failure (return false).
struct FakeFfmpeg {
    std::vector<ProcessRequest> requests;
    std::function<bool(size_t call, const Path& output)> on_call;

    [[nodiscard]] auto executor() -> ProcessExecutor {
        return [this](const ProcessRequest& request) -> ProcessResult {
            requests.push_back(request);
            const Path output = path_from_utf8(request.arguments.back());
            if (on_call && !on_call(requests.size(), output)) {
                return ProcessResult {
                    .state = ProcessExitState::NonzeroExit, .exit_code = 1, .error_message = "fake failure"};
            }
            write_file(output, "rendered " + std::to_string(requests.size()));
            return ProcessResult {.state = ProcessExitState::Success};
        };
    }
};

[[nodiscard]] auto only_clips_and_manifests(const Path& directory) -> bool {
    for (const std::string& name : list_names(directory)) {
        if (name.starts_with(".")) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] auto find_artifact(const std::vector<OutputCollision>& collisions, const ArtifactKind kind) -> bool {
    return std::ranges::any_of(
        collisions, [kind](const OutputCollision& collision) { return collision.artifact.kind == kind; });
}

// Child: reserve a path, signal, hold until released.
auto hold_main(char** arguments) -> int {
    const Path ready = path_from_utf8(arguments[2]);
    const Path release = path_from_utf8(arguments[3]);
    ReservationOutcome outcome =
        reserve_outputs({PlannedArtifact {.path = path_from_utf8(arguments[4])}}, {}, "holder");
    write_file(ready, outcome.ok() ? "reserved" : "failed");
    if (!outcome.ok()) {
        return 1;
    }
    static_cast<void>(wait_for_file(release, std::chrono::seconds {30}));
    return 0;
}

} // namespace

auto main(const int argument_count, char** arguments) -> int {
    if (argument_count == 5 && std::string {arguments[1]} == "--hold") {
        return hold_main(arguments);
    }

    const Path root = std::filesystem::temp_directory_path() / "vidchopper-create-only-export";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "source clips");
    write_file(root / "source clips" / "match.mkv", "source video bytes");
    write_file(root / "chapters.json", "chapter file bytes");

    // ---- A clean run: staged, verified, published without replacement, manifests uniquely named.
    {
        const Path run_root = root / "success";
        const ResolvedExportJob job = make_job(run_root);
        auto fake = FakeFfmpeg {};
        fake.on_call = [&](const size_t, const Path& output) {
            const Path staging = output.parent_path();
            test_support::expect_true(
                staging.filename().string().starts_with(".vidchopper-stage-"), "private staging dir");
            test_support::expect_true(std::filesystem::is_directory(staging), "staging exists while rendering");
            test_support::expect_eq(
                staging.parent_path(), std::filesystem::weakly_canonical(run_root / "out"), "beside the destination");
            test_support::expect_true(!std::filesystem::exists(output), "ffmpeg creates the staged file itself");
            return true;
        };
        auto options = CreateOnlyOptions {};
        options.run.confirm_overwrite = [](const Path&) -> bool {
            test_support::fail("create-only must never ask to overwrite");
            return true;
        };
        options.aggregate_json_path = run_root / "agg" / "all.json";
        options.aggregate_csv_path = run_root / "agg" / "all.csv";
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, options);
        test_support::expect_true(result.ok(), "a clean create-only run should succeed");
        test_support::expect_true(is_valid_execution_id(result.execution_id), "an execution id is generated");
        test_support::expect_eq(result.published_media_paths.size(), size_t {3}, "three clips published");
        for (const ProcessRequest& request : fake.requests) {
            test_support::expect_eq(request.arguments.front(), std::string {"-n"}, "-n comes first");
            test_support::expect_true(
                std::ranges::find(request.arguments, "-y") == request.arguments.end(), "never -y");
            test_support::expect_true(
                std::ranges::find(request.arguments, "-protocol_whitelist") != request.arguments.end(),
                "local files only");
            test_support::expect_true(path_from_utf8(request.arguments.back()) != job.segments.front().output_path,
                "ffmpeg never opens a final path");
        }
        for (size_t index = 0; index < 3; ++index) {
            test_support::expect_eq(read_file(job.segments[index].output_path),
                "rendered " + std::to_string(index + 1),
                "published clip bytes");
        }
        const Path json_manifest = run_root / "out" / job_manifest_file_name(result.execution_id, 0, false);
        const Path csv_manifest = run_root / "out" / job_manifest_file_name(result.execution_id, 0, true);
        test_support::expect_true(std::filesystem::exists(json_manifest), "unique JSON manifest");
        test_support::expect_true(std::filesystem::exists(csv_manifest), "unique CSV manifest with the same stem");
        test_support::expect_true(
            !std::filesystem::exists(run_root / "out" / "vidchopper-manifest.json"), "no fixed name");
        const std::string manifest = read_file(json_manifest);
        test_support::expect_true(contains(manifest, "\"schemaVersion\": 1"), "schema version unchanged");
        test_support::expect_true(
            contains(manifest, "\"executionId\": \"" + result.execution_id + "\""), "execution id");
        test_support::expect_true(contains(manifest, "\"state\": \"published\""), "publication evidence");
        test_support::expect_true(contains(read_file(run_root / "agg" / "all.json"), result.execution_id), "aggregate");
        test_support::expect_eq(
            list_names(run_root / "out").size(), size_t {5}, "three clips and two manifests, nothing else");
        test_support::expect_true(
            only_clips_and_manifests(run_root / "out"), "no staging, lock or temporary file remains");
        test_support::expect_true(
            only_clips_and_manifests(run_root / "agg"), "no temporary file beside the aggregates");
        test_support::expect_eq(result.manifests.outcomes.size(), size_t {4}, "four manifest outcomes");
        for (const ArtifactOutcome& outcome : result.manifests.outcomes) {
            test_support::expect_eq(outcome.state, ArtifactState::Created, "each manifest created");
            test_support::expect_true(!outcome.method.empty(), "publication method recorded");
        }
    }

    // ---- A destination reached through a link (a symbolic link, and on Windows a junction) is resolved once; files
    // land in the real directory.
    {
        auto link_number = 0;
        for (const test_links::LinkKind& kind : test_links::directory_links()) {
            const std::string tag = std::to_string(++link_number);
            test_links::scenario("a destination behind a " + kind.name, [&]() -> void {
                const Path run_root = root / ("linked-destination" + tag);
                std::filesystem::create_directories(run_root / "real");
                kind.create(run_root / "real", run_root / "link");
                ResolvedExportJob job = make_job(run_root);
                for (PlannedExportSegment& segment : job.segments) {
                    segment.output_path = run_root / "link" / segment.output_path.filename();
                    segment.command.back() = path_to_utf8(segment.output_path);
                }
                job.output_directory = run_root / "link";
                auto fake = FakeFfmpeg {};
                const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, {});
                test_support::expect_true(result.ok(), "a linked destination works");
                test_support::expect_eq(
                    list_names(run_root / "real").size(), size_t {5}, "clips and manifests in the real directory");
                test_support::expect_true(only_clips_and_manifests(run_root / "real"), "nothing left behind");
            });
        }
    }

    // ---- Existing artifacts are refused before any process starts, and keep their bytes.
    {
        const Path run_root = root / "existing";
        const ResolvedExportJob job = make_job(run_root);
        write_file(job.segments[1].output_path, "user clip");
        auto fake = FakeFfmpeg {};
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, {});
        test_support::expect_true(!result.ok() && !result.admitted, "an existing clip refuses the whole run");
        test_support::expect_true(fake.requests.empty(), "no process starts");
        test_support::expect_eq(result.admission_collisions.size(), size_t {1}, "exactly the existing clip");
        test_support::expect_eq(result.admission_collisions.front().reason, CollisionReason::TargetExists, "reason");
        test_support::expect_eq(
            result.admission_collisions.front().artifact.path, job.segments[1].output_path, "exact path");
        test_support::expect_eq(read_file(job.segments[1].output_path), std::string {"user clip"}, "bytes unchanged");
        test_support::expect_eq(list_names(run_root / "out").size(), size_t {1}, "nothing else was created");
    }
    {
        const Path run_root = root / "existing-aggregate";
        const ResolvedExportJob job = make_job(run_root);
        write_file(run_root / "agg.json", "user aggregate");
        auto options = CreateOnlyOptions {};
        options.aggregate_json_path = run_root / "agg.json";
        auto fake = FakeFfmpeg {};
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, options);
        test_support::expect_true(
            find_artifact(result.admission_collisions, ArtifactKind::AggregateJson), "aggregate collides");
        test_support::expect_eq(
            read_file(run_root / "agg.json"), std::string {"user aggregate"}, "aggregate unchanged");
        test_support::expect_true(!std::filesystem::exists(run_root / "out"), "a refused run creates no destination");
    }
    {
        const Path run_root = root / "manifest-exists";
        const ResolvedExportJob job = make_job(run_root);
        auto options = CreateOnlyOptions {};
        options.execution_id = "fixed-run";
        write_file(run_root / "out" / job_manifest_file_name("fixed-run", 0, false), "user manifest");
        auto fake = FakeFfmpeg {};
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, options);
        test_support::expect_true(
            find_artifact(result.admission_collisions, ArtifactKind::JobManifestJson), "manifest collides");
        test_support::expect_true(fake.requests.empty(), "no process starts");
        test_support::expect_eq(read_file(run_root / "out" / job_manifest_file_name("fixed-run", 0, false)),
            std::string {"user manifest"},
            "manifest unchanged");
    }
    {
        // The output is also the input: another name for the Source is never written.
        const Path run_root = root / "alias";
        ResolvedExportJob job = make_job(run_root);
        write_file(job.segments[0].output_path, "the source");
        job.metadata.source_path = job.segments[0].output_path;
        auto fake = FakeFfmpeg {};
        auto options = CreateOnlyOptions {};
        options.extra_protected_inputs = {run_root / "chapters.json"};
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, options);
        test_support::expect_eq(result.admission_collisions.front().reason, CollisionReason::InputAlias, "input alias");
        test_support::expect_eq(read_file(job.segments[0].output_path), std::string {"the source"}, "source unchanged");
    }

    // ---- A second name for the Source (a hard link) is the Source: it is reported as one, never written.
    test_links::scenario("an output that is a hard link to the source", [&]() -> void {
        const Path run_root = root / "hard-alias";
        ResolvedExportJob job = make_job(run_root);
        const Path source = run_root / "source.mp4";
        write_file(source, "the source");
        std::filesystem::create_directories(job.segments[0].output_path.parent_path());
        test_links::create_hard_link(source, job.segments[0].output_path);
        job.metadata.source_path = source;
        auto fake = FakeFfmpeg {};
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, {});
        test_support::expect_true(
            !result.admitted && fake.requests.empty(), "the run is refused before any process starts");
        test_support::expect_eq(result.admission_collisions.front().reason,
            CollisionReason::InputAlias,
            "reported as an alias of the input");
        test_support::expect_eq(read_file(source), std::string {"the source"}, "the source is unchanged");
        test_support::expect_eq(
            read_file(job.segments[0].output_path), std::string {"the source"}, "and so is its other name");
    });

    // ---- Something appears at a final path mid-run: never replaced, reported, the rest preserved.
    for (const bool stop_on_first_error : {false, true}) {
        const Path run_root = root / (stop_on_first_error ? "late-stop" : "late");
        const ResolvedExportJob job = make_job(run_root, true, stop_on_first_error);
        auto fake = FakeFfmpeg {};
        fake.on_call = [&](const size_t call, const Path&) {
            if (call == 2) {
                write_file(job.segments[1].output_path, "appeared from elsewhere");
            }
            return true;
        };
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, {});
        test_support::expect_true(!result.ok(), "a late collision fails the run");
        test_support::expect_eq(read_file(job.segments[1].output_path),
            std::string {"appeared from elsewhere"},
            "the late file is untouched");
        test_support::expect_eq(result.late_collisions.size(), size_t {1}, "one late collision");
        test_support::expect_eq(result.late_collisions.front().reason, CollisionReason::LatePublication, "late reason");
        test_support::expect_eq(result.late_collisions.front().artifact.path, job.segments[1].output_path, "late path");
        test_support::expect_eq(
            result.run.jobs.front().segments.front().publication, PublicationState::Published, "kept");
        test_support::expect_eq(
            read_file(job.segments[0].output_path), std::string {"rendered 1"}, "completed clip kept");
        test_support::expect_true(only_clips_and_manifests(run_root / "out"), "staging was cleaned up");
        test_support::expect_true(!result.manifests.written_paths.empty(), "manifests still written");
        if (stop_on_first_error) {
            test_support::expect_eq(fake.requests.size(), size_t {2}, "remaining work not started");
            test_support::expect_true(!std::filesystem::exists(job.segments[2].output_path), "clip 3 not rendered");
            test_support::expect_true(result.run.stopped_early, "stopped early");
        } else {
            test_support::expect_eq(
                read_file(job.segments[2].output_path), std::string {"rendered 3"}, "later clip rendered");
        }
    }

    // ---- A failed render leaves nothing under a final name and no staging behind.
    {
        const Path run_root = root / "failed-render";
        const ResolvedExportJob job = make_job(run_root);
        auto fake = FakeFfmpeg {};
        fake.on_call = [&](const size_t call, const Path& output) {
            if (call == 1) {
                write_file(output, "partial");
                return false;
            }
            return true;
        };
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, {});
        test_support::expect_true(!result.ok(), "a failed render fails the run");
        test_support::expect_true(
            !std::filesystem::exists(job.segments[0].output_path), "no partial clip under its name");
        test_support::expect_eq(
            result.run.jobs.front().segments.front().publication, PublicationState::NotPublished, "state");
        test_support::expect_eq(result.published_media_paths.size(), size_t {2}, "other clips preserved");
        test_support::expect_true(only_clips_and_manifests(run_root / "out"), "partial staging removed");
    }

    // ---- A manifest that cannot be created never erases media.
    {
        const Path run_root = root / "manifest-late";
        const ResolvedExportJob job = make_job(run_root);
        auto options = CreateOnlyOptions {};
        options.execution_id = "late-manifest";
        const Path manifest = run_root / "out" / job_manifest_file_name("late-manifest", 0, false);
        auto fake = FakeFfmpeg {};
        fake.on_call = [&](const size_t call, const Path&) {
            if (call == 3) {
                write_file(manifest, "appeared from elsewhere");
            }
            return true;
        };
        const CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {job}, options);
        test_support::expect_true(!result.ok(), "a manifest failure fails the run");
        test_support::expect_eq(read_file(manifest), std::string {"appeared from elsewhere"}, "manifest not replaced");
        test_support::expect_eq(result.published_media_paths.size(), size_t {3}, "all media preserved");
        test_support::expect_true(!result.manifests.errors.empty(), "the failure is reported");
        test_support::expect_true(
            std::ranges::any_of(result.manifests.outcomes,
                [](const ArtifactOutcome& outcome) { return outcome.state == ArtifactState::Collision; }),
            "exact collision state");
        test_support::expect_true(
            std::filesystem::exists(run_root / "out" / job_manifest_file_name("late-manifest", 0, true)),
            "the CSV manifest was still written");
    }

    // ---- The policy is enforced on the planned commands themselves.
    {
        auto fake = FakeFfmpeg {};
        const Path run_root = root / "policy";
        const ResolvedExportJob legacy = make_job(run_root, false);
        CreateOnlyExportResult result = run_create_only_export(ExportEngine {fake.executor()}, {legacy}, {});
        test_support::expect_true(!result.admitted && !result.admission_errors.empty(), "unplanned job refused");
        ResolvedExportJob overwriting = make_job(run_root);
        overwriting.segments[0].command[1] = "-y";
        result = run_create_only_export(ExportEngine {fake.executor()}, {overwriting}, {});
        test_support::expect_true(contains(result.admission_errors.front(), "-n"), "-y refused");
        ResolvedExportJob extra = make_job(run_root);
        extra.settings.extra_ffmpeg_args = "-map 0 other.mp4";
        result = run_create_only_export(ExportEngine {fake.executor()}, {extra}, {});
        test_support::expect_true(contains(result.admission_errors.front(), "extra"), "extra arguments refused");
        auto options = CreateOnlyOptions {};
        options.execution_id = "../escape";
        result = run_create_only_export(ExportEngine {fake.executor()}, {make_job(run_root)}, options);
        test_support::expect_true(!result.admitted, "a path-like execution id is refused");
        test_support::expect_true(fake.requests.empty(), "no process started for refused jobs");
        test_support::expect_true(!std::filesystem::exists(run_root), "nothing created for refused jobs");

        // The engine alone refuses create-only without reservations.
        const ExportRunResult unguarded = ExportEngine {fake.executor()}.run(
            {make_job(run_root)}, ExportRunOptions {.publication = PublicationPolicy::CreateOnly});
        test_support::expect_true(!unguarded.ok() && fake.requests.empty(), "create-only needs reservations");

        // Planning rejects extra arguments for a create-only job.
        auto settings = ExportSettings {};
        settings.extra_ffmpeg_args = "-y";
        const OutputPlanResult rejected = plan_outputs({OutputPlanInput {
            .metadata =
                VideoMetadata {.source_path = run_root / "a.mkv", .duration_ms = 3000, .source_extension = ".mkv"},
            .chapters = {{.name = "A", .start_ms = 0, .end_ms = 2000}},
            .settings = settings,
            .create_only = true,
        }});
        test_support::expect_true(!rejected.ok(), "create-only planning rejects extra arguments");
    }

    // ---- Another process holds a destination: structured refusal, then success after it lets go.
    {
        const Path run_root = root / "cross-process";
        const ResolvedExportJob job = make_job(run_root);
        const Path ready = root / "hold-ready";
        const Path release = root / "hold-release";
        auto holder = std::thread {[&]() {
            static_cast<void>(run_process(ProcessRequest {
                .executable = test_process_support::executable_path(),
                .arguments =
                    {"--hold", path_to_utf8(ready), path_to_utf8(release), path_to_utf8(job.segments[0].output_path)},
                .timeout = std::chrono::seconds {60},
            }));
        }};
        test_support::expect_true(wait_for_file(ready, std::chrono::seconds {20}), "holder started");
        auto fake = FakeFfmpeg {};
        CreateOnlyExportResult blocked = run_create_only_export(ExportEngine {fake.executor()}, {job}, {});
        test_support::expect_true(!blocked.admitted && fake.requests.empty(), "no work while another run holds a path");
        test_support::expect_eq(
            blocked.admission_collisions.front().reason, CollisionReason::ReservedByOtherRun, "reason");
        test_support::expect_true(!std::filesystem::exists(job.segments[0].output_path), "nothing created");
        write_file(release, "go");
        holder.join();
        const CreateOnlyExportResult after = run_create_only_export(ExportEngine {fake.executor()}, {job}, {});
        test_support::expect_true(after.ok(), "the run proceeds once the other process is done");
    }

    // ---- Dry-run style preflight reports collisions without reserving or creating anything.
    {
        const Path run_root = root / "preflight";
        const ResolvedExportJob job = make_job(run_root);
        write_file(job.segments[2].output_path, "user clip");
        const AdmissionResult preflight = preflight_create_only_export({job}, {});
        test_support::expect_eq(preflight.collisions.size(), size_t {1}, "preflight finds the existing clip");
        test_support::expect_eq(list_names(run_root / "out").size(), size_t {1}, "preflight creates nothing");
    }

    // A ChapterFile is saved create-only too.
    {
        const Path chapter_file = root / "saved" / "chapters.json";
        const ArtifactOutcome saved = write_chapter_file_create_only(chapter_file, "{\"version\":1}");
        test_support::expect_eq(saved.state, ArtifactState::Created, "a new ChapterFile is written");
        test_support::expect_eq(read_file(chapter_file), std::string {"{\"version\":1}"}, "ChapterFile bytes");
        const ArtifactOutcome again = write_chapter_file_create_only(chapter_file, "different");
        test_support::expect_eq(again.state, ArtifactState::Collision, "an existing ChapterFile is a collision");
        test_support::expect_true(again.collision.has_value(), "structured collision");
        test_support::expect_eq(read_file(chapter_file), std::string {"{\"version\":1}"}, "ChapterFile unchanged");
        test_support::expect_true(only_clips_and_manifests(root / "saved"), "no temporary or lock file remains");
    }

    // Inputs were never touched.
    test_support::expect_eq(
        read_file(root / "source clips" / "match.mkv"), std::string {"source video bytes"}, "source");
    test_support::expect_eq(read_file(root / "chapters.json"), std::string {"chapter file bytes"}, "chapter file");

    std::filesystem::remove_all(root);
    return test_links::exit_code();
}
