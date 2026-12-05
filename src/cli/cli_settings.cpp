#include "cli/cli_settings.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto default_cli_settings_contents =
    "# VidChopper CLI settings\n"
    "# GUI settings remain in VidChopper.ini and are never read unless --use-gui-config is passed.\n"
    "x264_crf=18\n"
    "nvenc_cq=22\n"
    "x264_preset=slow\n"
    "nvenc_preset=p5\n"
    "ffmpeg_threads=0\n"
    "stop_on_first_error=false\n";

[[nodiscard]] auto path_exists(const Path& path) -> bool {
    auto error = std::error_code {};
    const bool exists = std::filesystem::exists(path, error);
    return !error && exists;
}

} // namespace

auto ensure_cli_settings_file(const Path& settings_path) -> bool {
    auto error = std::error_code {};
    const Path parent = settings_path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, error);
        if (error) {
            return false;
        }
    }

    if (path_exists(settings_path)) {
        return true;
    }

    auto stream = std::ofstream {settings_path};
    if (!stream.good()) {
        return false;
    }

    stream << default_cli_settings_contents;
    return stream.good();
}

auto cli_settings_overrides(const CliArguments& arguments) -> SettingsOverrides {
    return SettingsOverrides {
        .crf = arguments.crf,
        .cq = arguments.cq,
        .threads = arguments.threads,
        .preset = arguments.preset,
        .stop_on_first_error = arguments.stop_on_first_error,
    };
}

auto apply_cli_flag_overrides(ExportSettings settings, const CliArguments& arguments) -> ExportSettings {
    return apply_settings_overrides(std::move(settings), cli_settings_overrides(arguments));
}

} // namespace vidchopper
