#include "request/chapter_source_selection.hpp"

namespace vidchopper {

auto no_embedded_chapters_message() noexcept -> std::string_view {
    return "No embedded chapters were found. A JSON or YAML chapter config is required.";
}

auto select_embedded_sources(const VideoMetadataList& metadata) -> EmbeddedChapterSelection {
    auto selection = EmbeddedChapterSelection {};
    selection.selected.reserve(metadata.size());
    selection.skipped.reserve(metadata.size());
    for (const VideoMetadata& video : metadata) {
        if (video.embedded_chapters.empty()) {
            selection.skipped.push_back(video.source_path);
        } else {
            selection.selected.push_back(video);
        }
    }
    return selection;
}

} // namespace vidchopper
