#include "core/frame_time.hpp"
#include "core/timecode.hpp"
#include "qt/services/still_loader.hpp"
#include "test_support.hpp"

#include <QBuffer>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

using namespace vidchopper;

namespace {

constexpr auto rate = FrameRate {.numerator = 30, .denominator = 1};

[[nodiscard]] auto wait_until(const std::function<bool()>& predicate) -> bool {
    auto timer = QElapsedTimer {};
    timer.start();
    while (!predicate() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    return predicate();
}

// A picture whose colour is its frame number.
[[nodiscard]] auto picture_of(const u64 frame) -> std::string {
    auto image = QImage {8, 4, QImage::Format_RGB32};
    image.fill(static_cast<uint>(0xff000000U | static_cast<uint>(frame)));
    auto bytes = QByteArray {};
    auto buffer = QBuffer {&bytes};
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "BMP");
    return bytes.toStdString();
}

[[nodiscard]] auto frame_of(const QImage& image) -> u64 {
    return image.isNull() ? ~u64 {0} : image.pixel(0, 0) & 0x00ffffffU;
}

// Stands in for FFmpeg: answers with the frames that were asked for, and remembers each run.
struct FakeFfmpeg {
    std::mutex mutex;
    std::vector<u64> large_runs;
    std::atomic_int running_large {0};
    std::atomic_int most_at_once {0};
    std::atomic_bool hold {false};
    std::atomic_bool fail {false};

    [[nodiscard]] auto run(const ProcessRequest& request) -> ProcessResult {
        const auto value = [&request](const std::string& name) -> std::string {
            return *(std::ranges::find(request.arguments, name) + 1);
        };
        const u64 first = frame_at_or_after(parse_millisecond_timecode(value("-ss")).value(), rate);
        const auto count = static_cast<u64>(std::stoul(value("-frames:v")));
        if (count > 1) {
            const auto lock = std::scoped_lock {mutex};
            large_runs.push_back(first);
        }
        running_large += count > 1 ? 1 : 0;
        most_at_once = (std::max)(most_at_once.load(), running_large.load());
        while (hold && !request.stop_token.stop_requested()) {
            QThread::msleep(1);
        }
        running_large -= count > 1 ? 1 : 0;
        if (request.stop_token.stop_requested()) {
            return ProcessResult {.state = ProcessExitState::Cancelled};
        }
        if (fail) {
            return ProcessResult {.state = ProcessExitState::NonzeroExit, .exit_code = 1};
        }
        auto result = ProcessResult {.state = ProcessExitState::Success};
        for (auto frame = first; frame < first + count; ++frame) {
            result.standard_output += picture_of(frame);
        }
        return result;
    }

    [[nodiscard]] auto large_run_count() -> size_t {
        const auto lock = std::scoped_lock {mutex};
        return large_runs.size();
    }
};

[[nodiscard]] auto metadata() -> VideoMetadata {
    return VideoMetadata {.source_path = "video.mp4", .duration_ms = 600000, .frame_rate = rate};
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    auto application = QGuiApplication {argc, argv};
    FakeFfmpeg ffmpeg;
    auto loader = StillLoader {[&ffmpeg](const ProcessRequest& request) { return ffmpeg.run(request); }};
    loader.request_around(100);
    test_support::expect_eq(ffmpeg.large_run_count(), size_t {0}, "nothing is read before a video is open");

    loader.open(metadata(), Path {"ffmpeg"});
    loader.request_around(1000);
    test_support::expect_true(wait_until([&]() { return !loader.picture(1000).isNull(); }), "the cut's frame arrives");
    test_support::expect_eq(frame_of(loader.picture(1000)), u64 {1000}, "and it is that frame");
    test_support::expect_eq(frame_of(loader.picture(999)), u64 {999}, "with the one before it");
    test_support::expect_eq(loader.picture_shape(), 2.0, "the shape is the picture's own");

    // Redrawing asks again for what is there or on its way. That must not start or restart anything.
    ffmpeg.hold = true;
    loader.request_around(3000);
    test_support::expect_true(wait_until([&]() { return ffmpeg.running_large == 1; }), "a far cut starts a run");
    for (auto repeat = 0; repeat < 20; ++repeat) {
        loader.request_around(3000);
        loader.request_around(3001);
        QCoreApplication::processEvents();
    }
    ffmpeg.hold = false;
    test_support::expect_true(
        wait_until([&]() { return !loader.picture(3001).isNull(); }), "the run is left to finish");
    test_support::expect_eq(ffmpeg.large_run_count(), size_t {2}, "and one run was enough");

    // Dragging across the video reads where it began, then only the place where it stops.
    ffmpeg.hold = true;
    for (auto frame = u64 {5000}; frame <= 9000; frame += 500) {
        loader.request_around(frame);
        QCoreApplication::processEvents();
    }
    test_support::expect_eq(loader.last_read_cut().value(), u64 {3000}, "the pictures from before stand in meanwhile");
    ffmpeg.hold = false;
    test_support::expect_true(wait_until([&]() { return !loader.picture(9000).isNull(); }), "the last place arrives");
    test_support::expect_true(loader.picture(7000).isNull(), "places passed on the way are not read");
    test_support::expect_eq(ffmpeg.most_at_once.load(), 1, "and only one large run is ever going");

    test_support::expect_eq(loader.last_read_cut().value(), u64 {9000}, "and its pictures are the newest");
    test_support::expect_true(!loader.picture(5000).isNull(), "a short run may finish after the cut has moved on");

    // A run that takes too long gives way.
    ffmpeg.hold = true;
    const size_t runs_before = ffmpeg.large_run_count();
    loader.request_around(14000);
    loader.request_around(16000);
    test_support::expect_true(wait_until([&]() { return ffmpeg.large_run_count() == runs_before + 2; }),
        "a slow run is stopped for the newest place");
    ffmpeg.hold = false;
    test_support::expect_true(wait_until([&]() { return !loader.picture(16000).isNull(); }), "which then arrives");
    test_support::expect_true(loader.picture(14000).isNull(), "without the place that was given up");

    loader.request_thumbnails({10, 20, 10, 30});
    test_support::expect_true(wait_until([&]() {
        return !loader.thumbnail(10).isNull() && !loader.thumbnail(20).isNull() && !loader.thumbnail(30).isNull();
    }),
        "thumbnails arrive");
    test_support::expect_eq(frame_of(loader.thumbnail(20)), u64 {20}, "each is its own frame");

    ffmpeg.fail = true;
    loader.request_around(12000);
    test_support::expect_true(wait_until([&]() { return !loader.failure().isEmpty(); }), "a failure is reported");
    ffmpeg.fail = false;
    loader.open(metadata(), Path {"ffmpeg"});
    test_support::expect_true(
        loader.failure().isEmpty() && loader.picture(1000).isNull(), "another video starts from nothing");

    ffmpeg.hold = true;
    loader.request_around(2000);
    loader.close();
    ffmpeg.hold = false;
    QThread::msleep(50);
    QCoreApplication::processEvents();
    test_support::expect_true(loader.picture(2000).isNull(), "a closed video delivers nothing");
    static_cast<void>(application);
    return 0;
}
