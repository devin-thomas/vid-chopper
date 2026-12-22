#include "cli/chapter_source_policy.hpp"

#include "cli/cli_arguments.hpp"
#include "cli/command_display.hpp"
#include "core/path_utils.hpp"

namespace vidchopper {

auto embedded_rerun_command(const Path& source_path) -> std::string {
    return std::string {cli_program_name()} + " " + quote_command_argument(path_to_utf8(source_path)) + " --embedded";
}

auto chapter_source_guidance(const VideoMetadata& metadata) -> std::string {
    if (metadata.embedded_chapters.empty()) {
        return std::string {no_embedded_chapters_message()};
    }

    return "Embedded chapters were found. Rerun exactly:\n" + embedded_rerun_command(metadata.source_path);
}

} // namespace vidchopper
