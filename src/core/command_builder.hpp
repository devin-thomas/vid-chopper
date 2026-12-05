#pragma once

#include "core/models.hpp"

#include <optional>
#include <vector>

namespace vidchopper {

[[nodiscard]] auto resolve_encoder(const ExportSettings& settings,
    const EncoderEnvironment& environment,
    const std::optional<EncoderSelection>& selection = std::nullopt) -> ResolvedEncoder;
[[nodiscard]] auto output_extension_for(const VideoMetadata& metadata, const ExportSettings& settings) -> std::string;
[[nodiscard]] auto output_path_for(const VideoMetadata& metadata,
    const ChapterSegment& chapter,
    u16 chapter_index,
    const Path& output_directory,
    const ExportSettings& settings) -> Path;
[[nodiscard]] auto build_ffmpeg_command(const VideoMetadata& metadata,
    const ChapterSegment& chapter,
    const Path& output_path,
    const ExportSettings& settings,
    const EncoderEnvironment& environment,
    const std::optional<EncoderSelection>& selection = std::nullopt,
    bool local_files_only = false) -> std::vector<std::string>;

} // namespace vidchopper
