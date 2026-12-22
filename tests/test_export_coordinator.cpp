#include "qt/services/export_coordinator.hpp"
#include "services/export_planner.hpp"
#include "test_support.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QSignalSpy>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace vidchopper;

namespace {

[[nodiscard]] auto wait_until(const std::function<bool()>& predicate, const int timeout_ms) -> bool {
    auto timer = QElapsedTimer {};
    timer.start();
    while (!predicate() && timer.elapsed() < timeout_ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    return predicate();
}

[[nodiscard]] auto metadata(const Path& source) -> VideoMetadata {
    return VideoMetadata {
        .source_path = source,
        .duration_ms = 2000,
        .frame_rate = FrameRate {.numerator = 30, .denominator = 1},
        .source_extension = ".mp4",
    };
}

[[nodiscard]] auto chapters() -> std::vector<ChapterSegment> {
    return {{.name = "Match", .start_ms = 0, .end_ms = 2000}};
}

// Three chapters, where FFmpeg fails halfway through the second one, the way it does when the disk is full.
auto continuing_a_failed_export(const Path& root) -> void {
    const Path folder = root / "continued";
    const auto three = std::vector<ChapterSegment> {
        {.name = "One", .start_ms = 0, .end_ms = 1000},
        {.name = "Two", .start_ms = 1000, .end_ms = 2000},
        {.name = "Three", .start_ms = 2000, .end_ms = 3000},
    };
    auto video = metadata(root / "source.mp4");
    video.duration_ms = 3000;
    auto settings = ExportSettings {};
    settings.verify_output_durations = false;

    auto written = std::vector<std::string> {};
    auto disk_full = std::atomic_bool {true};
    const auto ffmpeg = [&written, &disk_full](const ProcessRequest& request) -> ProcessResult {
        const auto output = Path {request.arguments.back()};
        written.push_back(output.filename().string());
        std::ofstream {output} << "clip";
        if (disk_full && output.filename() == "02 - Two.mp4") {
            return ProcessResult {
                .state = ProcessExitState::NonzeroExit, .exit_code = 1, .standard_error = "No space left on device"};
        }
        return ProcessResult {.state = ProcessExitState::Success};
    };
    auto coordinator = ExportCoordinator {ffmpeg};
    auto finished = QSignalSpy {&coordinator, &ExportCoordinator::finished};
    test_support::expect_true(!coordinator.continue_export(), "there is nothing to continue before an export");
    coordinator.start_export(video, three, folder, settings, EncoderEnvironment {});
    test_support::expect_true(finished.wait(2000), "the failed export ends");

    const auto after_failure = std::vector {ClipState::Saved, ClipState::Failed, ClipState::NotSaved};
    test_support::expect_true(coordinator.clip_states() == after_failure, "each clip says how it ended");
    test_support::expect_eq(
        coordinator.failure_summary(), QString {"The disk is full."}, "the reason is in plain words");
    test_support::expect_true(std::filesystem::exists(folder / "01 - One.mp4"), "the finished clip stays");
    test_support::expect_true(!std::filesystem::exists(folder / "02 - Two.mp4"), "the half-written clip is removed");

    disk_full = false;
    written.clear();
    test_support::expect_true(coordinator.continue_export(), "the rest can be exported");
    test_support::expect_true(finished.wait(2000), "the second run ends");
    const auto rest = std::vector<std::string> {"02 - Two.mp4", "03 - Three.mp4"};
    test_support::expect_true(written == rest, "only the missing clips are written, under their own numbers");
    const auto all_saved = std::vector {ClipState::Saved, ClipState::Saved, ClipState::Saved};
    test_support::expect_true(coordinator.clip_states() == all_saved, "every clip is saved");
    auto manifest = std::ifstream {folder / "vidchopper-manifest.json"};
    const auto text = std::string {std::istreambuf_iterator<char> {manifest}, {}};
    test_support::expect_true(
        text.find("\"processState\": \"planned\"") == std::string::npos, "the manifest covers both runs");
    test_support::expect_true(!coordinator.continue_export(), "nothing is left to continue");

    // A file nobody was asked about is never replaced or removed.
    written.clear();
    coordinator.start_export(video, three, folder, settings, EncoderEnvironment {});
    test_support::expect_true(finished.wait(2000), "the refused export ends");
    test_support::expect_true(written.empty(), "nothing is written over existing clips");
    test_support::expect_true(std::filesystem::exists(folder / "01 - One.mp4"), "and they are still there");
    coordinator.forget_run();
    test_support::expect_true(coordinator.clip_states().empty(), "an edit clears the last run");
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    auto application = QCoreApplication {argc, argv};
    const Path root = std::filesystem::temp_directory_path() / "vidchopper-export-coordinator";
    auto cleanup_error = std::error_code {};
    std::filesystem::remove_all(root, cleanup_error);

    auto settings = ExportSettings {};
    settings.overwrite_mode = OverwriteMode::Overwrite;
    settings.verify_output_durations = false;
    const Path output_directory = root / "explicit output";
    const VideoMetadata source_metadata = metadata(root / "source.mp4");
    const std::vector<ChapterSegment> source_chapters = chapters();
    const OutputPlanResult expected_plan = plan_outputs({OutputPlanInput {
        .metadata = source_metadata,
        .output_directory = output_directory,
        .chapters = source_chapters,
        .settings = settings,
    }});
    test_support::expect_true(expected_plan.ok(), "coordinator parity fixture should plan");

    auto observed_requests = std::vector<ProcessRequest> {};
    auto worker_started = std::atomic_bool {false};
    const auto successful = [&observed_requests, &worker_started](const ProcessRequest& request) -> ProcessResult {
        worker_started = true;
        observed_requests.push_back(request);
        if (request.standard_output_chunk) {
            request.standard_output_chunk("out_time_us=1000000\nprogress=continue\n");
        }
        if (request.standard_error_chunk) {
            request.standard_error_chunk("bounded ffmpeg diagnostic");
        }
        return ProcessResult {.state = ProcessExitState::Success};
    };

    auto coordinator = ExportCoordinator {successful};
    auto finished = QSignalSpy {&coordinator, &ExportCoordinator::finished};
    auto progress = QSignalSpy {&coordinator, &ExportCoordinator::progress_changed};
    auto heartbeat = false;
    auto delivered_on_owner_thread = false;
    QObject::connect(&coordinator, &ExportCoordinator::finished, &application, [&](const bool, const QStringList&) {
        delivered_on_owner_thread = QThread::currentThread() == application.thread();
    });

    coordinator.start_export(source_metadata, source_chapters, output_directory, settings, EncoderEnvironment {});
    test_support::expect_true(coordinator.busy(), "a started export should report busy");
    QTimer::singleShot(0, &application, [&heartbeat]() { heartbeat = true; });
    test_support::expect_true(finished.wait(2000), "queued export should complete");
    test_support::expect_true(heartbeat, "the GUI event loop should remain responsive during export");
    test_support::expect_true(worker_started, "shared export should run on a worker thread");
    test_support::expect_true(delivered_on_owner_thread, "completion should be delivered on the GUI owner thread");
    test_support::expect_true(!coordinator.busy(), "completion should return the coordinator to idle");
    test_support::expect_eq(
        finished.takeFirst().front().toBool(), true, "successful shared export should stay successful");
    test_support::expect_eq(observed_requests.size(), size_t {1}, "one planned chapter should run one ffmpeg process");
    test_support::expect_eq(observed_requests.front().executable,
        Path {expected_plan.jobs.front().segments.front().command.front()},
        "GUI adapter should use the shared planned executable byte-for-byte");
    test_support::expect_eq(observed_requests.front().arguments,
        std::vector<std::string> {expected_plan.jobs.front().segments.front().command.begin() + 1,
            expected_plan.jobs.front().segments.front().command.end()},
        "GUI adapter should use the shared planned argument vector byte-for-byte");
    test_support::expect_true(progress.count() >= 3, "GUI adapter should receive start, streamed, and final progress");
    test_support::expect_true(std::filesystem::exists(output_directory / "vidchopper-manifest.json"),
        "GUI adapter should use the shared default JSON manifest writer");

    auto cancellation_observed = std::atomic_bool {false};
    auto cancellation_worker_started = std::atomic_bool {false};
    const auto cancellable = [&cancellation_observed, &cancellation_worker_started](
                                 const ProcessRequest& request) -> ProcessResult {
        cancellation_worker_started = true;
        while (!request.stop_token.stop_requested()) {
            QThread::msleep(1);
        }
        cancellation_observed = true;
        return ProcessResult {
            .state = ProcessExitState::Cancelled,
            .error_message = "cancelled by GUI request",
        };
    };
    auto cancelling_coordinator = ExportCoordinator {cancellable};
    auto cancelled_finished = QSignalSpy {&cancelling_coordinator, &ExportCoordinator::finished};
    cancelling_coordinator.start_export(
        source_metadata, source_chapters, root / "cancelled output", settings, EncoderEnvironment {});
    test_support::expect_true(
        wait_until([&cancellation_worker_started]() { return cancellation_worker_started.load(); }, 2000),
        "cancellation fixture should enter its process executor");
    cancelling_coordinator.cancel();
    test_support::expect_true(cancelled_finished.wait(2000), "cancellation should finish the GUI lifecycle");
    test_support::expect_true(cancellation_observed, "GUI cancellation should reach the shared process token");
    test_support::expect_eq(
        cancelled_finished.takeFirst().front().toBool(), false, "cancelled GUI export should fail explicitly");
    test_support::expect_true(!cancelling_coordinator.busy(), "cancelled export should return to idle");

    auto lifetime_worker_started = std::atomic_bool {false};
    auto lifetime_worker_finished = std::atomic_bool {false};
    const auto lifetime_executor = [&lifetime_worker_started, &lifetime_worker_finished](
                                       const ProcessRequest& request) -> ProcessResult {
        lifetime_worker_started = true;
        while (!request.stop_token.stop_requested()) {
            QThread::msleep(1);
        }
        lifetime_worker_finished = true;
        return ProcessResult {.state = ProcessExitState::Cancelled};
    };
    auto* destructible = new ExportCoordinator {lifetime_executor};
    auto late_deliveries = 0;
    QObject::connect(destructible, &ExportCoordinator::finished, &application, [&](const bool, const QStringList&) {
        ++late_deliveries;
    });
    destructible->start_export(
        source_metadata, source_chapters, root / "lifetime output", settings, EncoderEnvironment {});
    test_support::expect_true(wait_until([&lifetime_worker_started]() { return lifetime_worker_started.load(); }, 2000),
        "lifetime fixture should enter its worker");
    delete destructible;
    test_support::expect_true(
        wait_until([&lifetime_worker_finished]() { return lifetime_worker_finished.load(); }, 2000),
        "coordinator destruction should cancel shared execution");
    QCoreApplication::processEvents();
    test_support::expect_eq(late_deliveries, 0, "destroyed coordinator should not receive late completion");

    continuing_a_failed_export(root);

    std::filesystem::remove_all(root, cleanup_error);
    static_cast<void>(application);
    return 0;
}
