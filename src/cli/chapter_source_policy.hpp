#pragma once

#include "core/models.hpp"
#include "core/types.hpp"
#include "request/chapter_source_selection.hpp"

#include <string>

namespace vidchopper {

[[nodiscard]] auto embedded_rerun_command(const Path& source_path) -> std::string;
[[nodiscard]] auto chapter_source_guidance(const VideoMetadata& metadata) -> std::string;

} // namespace vidchopper
