// The app shows two stills at a cut and says "this is the last frame of one clip, this is the first frame of the next".
// This test exports the clips with the real FFmpeg and checks that they do start and end on those frames.
#include "core/frame_time.hpp"
#include "core/path_utils.hpp"
#include "services/export_engine.hpp"
#include "services/export_planner.hpp"
#include "services/probe_service.hpp"
#include "services/still_service.hpp"
#include "test_support.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

using namespace vidchopper;

namespace {

constexpr auto bmp_pixel_offset = size_t {54};

// Every frame of the fixture is one flat gray, far from the gray of its neighbours, so the average of a picture
// tells the frame apart from the ones beside it even after a lossy encode.
[[nodiscard]] auto gray_of(const std::string& picture) -> int {
    test_support::expect_true(picture.size() > bmp_pixel_offset, "a still has pixels");
    auto total = u64 {0};
    for (auto index = bmp_pixel_offset; index < picture.size(); ++index) {
        total += static_cast<unsigned char>(picture[index]);
    }
    return static_cast<int>(total / (picture.size() - bmp_pixel_offset));
}

[[nodiscard]] auto stills(const Path& source, const u64 start_ms, const u32 count) -> std::vector<std::string> {
    const StillResult result =
        StillService {Path {"ffmpeg"}}.read(StillRequest {.source_path = source, .start_ms = start_ms, .count = count});
    test_support::expect_true(result.ok(), "stills can be read: " + result.error_message);
    return result.pictures;
}

auto expect_same_frame(const std::string& left, const std::string& right, const std::string& message) -> void {
    constexpr auto tolerance = 6;
    const int left_gray = gray_of(left);
    const int right_gray = gray_of(right);
    test_support::expect_true(
        std::abs(left_gray - right_gray) <= tolerance, std::format("{} ({} and {})", message, left_gray, right_gray));
}

auto make_video(const Path& path, const std::string& rate) -> void {
    const ProcessResult made = run_process(ProcessRequest {
        .executable = Path {"ffmpeg"},
        .arguments = {"-v",
            "error",
            "-y",
            "-f",
            "lavfi",
            "-i",
            std::format("color=size=64x48:rate={}:duration=6,geq=lum='40+mod(N*61,170)':cb=128:cr=128", rate),
            "-c:v",
            "libx264",
            "-qp",
            "8",
            "-g",
            "48",
            "-pix_fmt",
            "yuv420p",
            path_to_utf8(path)},
        .timeout = std::chrono::minutes {1},
    });
    test_support::expect_true(made.ok(), "the fixture video can be made: " + made.standard_error);
}

auto check_rate(const Path& folder, const std::string& rate, const SeekMode seek_mode) -> void {
    const Path source = folder / "source.mp4";
    make_video(source, rate);
    // A busy computer can need more than the usual time to start ffprobe.
    const auto patient = [](ProcessRequest request) -> ProcessResult {
        request.timeout = std::chrono::minutes {1};
        return run_process(request);
    };
    const ProbeResult probe = ProbeService {patient}.probe(Path {"ffprobe"}, source);
    test_support::expect_true(probe.ok(), "the fixture can be probed: " + probe.error_message);
    const VideoMetadata& metadata = probe.metadata;

    const u64 first_cut = frame_start_ms(frame_at_or_after(1777, metadata.frame_rate), metadata.frame_rate);
    const u64 second_cut = frame_start_ms(frame_at_or_after(3901, metadata.frame_rate), metadata.frame_rate);
    auto settings = ExportSettings {};
    settings.encoder_kind = EncoderKind::X264;
    settings.x264_preset = "ultrafast";
    settings.x264_crf = 8;
    settings.seek_mode = seek_mode;
    const OutputPlanResult plan = plan_outputs({OutputPlanInput {
        .metadata = metadata,
        .output_directory = folder / "clips",
        .chapters = {ChapterSegment {.name = "a", .start_ms = 0, .end_ms = first_cut},
            ChapterSegment {.name = "b", .start_ms = first_cut, .end_ms = second_cut},
            ChapterSegment {.name = "c", .start_ms = second_cut, .end_ms = metadata.duration_ms}},
        .settings = settings,
    }});
    test_support::expect_true(plan.ok(), "the export can be planned");
    test_support::expect_true(ExportEngine {}.run(plan.jobs).ok(), "the export succeeds");

    const std::string label = rate + (seek_mode == SeekMode::Fast ? ", fast seek" : ", accurate seek");
    const std::vector<PlannedExportSegment>& segments = plan.jobs.front().segments;
    for (auto cut = size_t {1}; cut < segments.size(); ++cut) {
        const u64 frame = frame_at_or_after(segments[cut].chapter.start_ms, metadata.frame_rate);
        const auto pair = stills(source, frame_start_ms(frame - 1, metadata.frame_rate), 2);
        test_support::expect_eq(pair.size(), size_t {2}, "both sides of the cut can be shown");
        const auto before = stills(segments[cut - 1].output_path, 0, 400);
        const auto after = stills(segments[cut].output_path, 0, 1);
        expect_same_frame(pair[0], before.back(), std::format("{}: the clip before cut {} ends there", label, cut));
        expect_same_frame(pair[1], after.front(), std::format("{}: the clip after cut {} starts there", label, cut));
    }
    std::filesystem::remove_all(folder / "clips");
}

} // namespace

auto main() -> int {
    const Path folder = std::filesystem::temp_directory_path() / "vidchopper-still-export-match";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    for (const auto* const rate : {"24000/1001", "25", "30", "60000/1001"}) {
        for (const SeekMode seek_mode : {SeekMode::Accurate, SeekMode::Fast}) {
            check_rate(folder, rate, seek_mode);
        }
    }
    std::filesystem::remove_all(folder);
    return 0;
}
