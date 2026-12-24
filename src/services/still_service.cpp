#include "services/still_service.hpp"

#include "core/path_utils.hpp"
#include "core/timecode.hpp"

#include <chrono>
#include <format>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto bmp_header_bytes = size_t {14};
// A 720-pixel-wide picture is at most about 4 MB, even a tall phone video.
constexpr auto stream_limit_bytes_per_picture = size_t {8 * 1024 * 1024};

// Bytes 2 to 5 of a BMP file hold its whole size, lowest byte first.
[[nodiscard]] auto stated_bmp_size(const std::string& stream, const size_t offset) -> size_t {
    auto size = size_t {0};
    for (auto index = size_t {0}; index < 4; ++index) {
        size |= static_cast<size_t>(static_cast<unsigned char>(stream[offset + 2 + index])) << (8 * index);
    }
    return size;
}

} // namespace

auto StillResult::ok() const noexcept -> bool {
    return error_message.empty() && !pictures.empty();
}

auto still_arguments(const StillRequest& request) -> std::vector<std::string> {
    // The first scale gives anamorphic video its real shape. Passing every frame through unchanged keeps the pictures
    // one per frame: a constant output rate would repeat or drop some.
    const std::string filter =
        std::format("scale=w='trunc(iw*sar/2)*2':h=ih,scale=w='min({},iw)':h=-2,setsar=1", request.maximum_width);
    auto arguments = std::vector<std::string> {
        "-v",
        "error",
        "-nostdin",
        "-protocol_whitelist",
        "file",
        "-ss",
        format_millisecond_timecode(request.start_ms),
        "-i",
        path_to_utf8(request.source_path),
        "-map",
        "0:V:0",
        "-frames:v",
        std::to_string(request.count),
        "-vf",
        filter,
        "-fps_mode",
        "passthrough",
    };
    if (request.format == StillFormat::Jpeg) {
        arguments.insert(arguments.end(), {"-pix_fmt", "yuvj420p", "-c:v", "mjpeg", "-q:v", "4"});
    } else {
        arguments.insert(arguments.end(), {"-c:v", "bmp"});
    }
    arguments.insert(arguments.end(), {"-f", "image2pipe", "pipe:1"});
    return arguments;
}

auto split_bmp_stream(const std::string& stream) -> std::vector<std::string> {
    auto pictures = std::vector<std::string> {};
    auto offset = size_t {0};
    while (offset + bmp_header_bytes <= stream.size() && stream[offset] == 'B' && stream[offset + 1] == 'M') {
        const size_t size = stated_bmp_size(stream, offset);
        if (size <= bmp_header_bytes || size > stream.size() - offset) {
            break;
        }
        pictures.push_back(stream.substr(offset, size));
        offset += size;
    }
    return pictures;
}

StillService::StillService(Path configured_ffmpeg, ProcessExecutor executor)
    : configured_ffmpeg_ {std::move(configured_ffmpeg)}
    , executor_ {std::move(executor)} {
}

auto StillService::find_ffmpeg() -> ToolResolution {
    if (!is_default_process_executor(executor_)) {
        return ToolResolution {.success = true, .selected_path = configured_ffmpeg_};
    }
    const auto lock = std::scoped_lock {check_mutex_};
    if (!ffmpeg_.ok()) {
        ffmpeg_ = MediaToolResolver {}.resolve(ToolKind::Ffmpeg, configured_ffmpeg_);
    }
    return ffmpeg_;
}

auto StillService::read(const StillRequest& request, const std::stop_token stop_token) -> StillResult {
    auto result = StillResult {};
    const ToolResolution ffmpeg = find_ffmpeg();
    if (!ffmpeg.ok()) {
        result.error_message = ffmpeg.failure_reason;
        return result;
    }

    result.process = executor_(ProcessRequest {
        .executable = ffmpeg.selected_path,
        .arguments = still_arguments(request),
        .timeout = std::chrono::seconds {60},
        .stdout_limit_bytes = stream_limit_bytes_per_picture * request.count,
        .stop_token = stop_token,
    });
    if (request.format == StillFormat::Bmp) {
        result.pictures = split_bmp_stream(result.process.standard_output);
    } else if (!result.process.standard_output.empty()) {
        result.pictures.push_back(std::move(result.process.standard_output));
    }
    result.process.standard_output.clear();
    if (!result.process.ok()) {
        result.error_message = process_failure_reason(result.process);
    } else if (result.pictures.empty()) {
        result.error_message = "FFmpeg found no picture at this time.";
    }
    return result;
}

} // namespace vidchopper
