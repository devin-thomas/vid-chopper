#pragma once

#include "core/models.hpp"
#include "core/types.hpp"

#include <string_view>
#include <vector>

namespace vidchopper {

using VideoMetadataList = std::vector<VideoMetadata>;

struct EmbeddedChapterSelection {
    VideoMetadataList selected;
    std::vector<Path> skipped;

    [[nodiscard]] auto operator==(const EmbeddedChapterSelection&) const -> bool = default;
};

[[nodiscard]] auto no_embedded_chapters_message() noexcept -> std::string_view;
[[nodiscard]] auto select_embedded_sources(const VideoMetadataList& metadata) -> EmbeddedChapterSelection;

} // namespace vidchopper
