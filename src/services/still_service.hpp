#pragma once

#include "core/models.hpp"
#include "services/process_runner.hpp"
#include "services/tool_discovery.hpp"

#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

namespace vidchopper {

enum class StillFormat : bool {
    // For drawing: one file per frame, several in one read.
    Bmp = false,
    // For sending: small, one frame per read.
    Jpeg = true,
};

struct StillRequest {
    Path source_path;
    // The first picture is the first frame at or after this time.
    u64 start_ms {0};
    u32 count {1};
    // Pictures are never enlarged. The height follows from the picture's own shape.
    u32 maximum_width {720};
    StillFormat format {StillFormat::Bmp};
};

struct StillResult {
    // One complete file per frame, in order. Fewer than asked for at the end of the video.
    std::vector<std::string> pictures;
    ProcessResult process;
    std::string error_message;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

[[nodiscard]] auto still_arguments(const StillRequest& request) -> std::vector<std::string>;
// Cuts a stream of BMP files at the size each one states. A file that is cut short is dropped.
[[nodiscard]] auto split_bmp_stream(const std::string& stream) -> std::vector<std::string>;

// Reads still pictures out of a video with the FFmpeg the user installed. The frame at a chapter's start time is the
// first frame of the clip that an export of that chapter writes. Several threads may read at once. Once FFmpeg
// has been found it is not checked again, because starting a program can take longer than reading a picture.
class StillService final {
public:
    explicit StillService(Path configured_ffmpeg, ProcessExecutor executor = run_process);

    [[nodiscard]] auto read(const StillRequest& request, std::stop_token stop_token = {}) -> StillResult;

private:
    [[nodiscard]] auto find_ffmpeg() -> ToolResolution;

    Path configured_ffmpeg_;
    ProcessExecutor executor_;
    std::mutex check_mutex_;
    ToolResolution ffmpeg_;
};

} // namespace vidchopper
