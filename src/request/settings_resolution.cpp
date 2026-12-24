#include "request/settings_resolution.hpp"

#include "core/path_utils.hpp"
#include "core/string_utils.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto maximum_quality_value = u8 {51};

[[nodiscard]] auto parse_u8_setting(const std::string_view value) -> std::optional<u8> {
    const std::string trimmed = trim_copy(value);
    if (trimmed.empty()) {
        return std::nullopt;
    }

    auto parsed = u32 {0};
    const char* const first = trimmed.data();
    const char* const last = trimmed.data() + trimmed.size();
    const std::from_chars_result result = std::from_chars(first, last, parsed);
    if (result.ec != std::errc {} || result.ptr != last || parsed > 255) {
        return std::nullopt;
    }

    return static_cast<u8>(parsed);
}

[[nodiscard]] auto parse_bool_setting(const std::string_view value) -> std::optional<bool> {
    const std::string lowered = to_lower_copy(trim_copy(value));
    if (lowered == "true" || lowered == "1" || lowered == "yes" || lowered == "on") {
        return true;
    }

    if (lowered == "false" || lowered == "0" || lowered == "no" || lowered == "off") {
        return false;
    }

    return std::nullopt;
}

auto apply_setting(ExportSettings& settings, std::string key, const std::string_view value) -> void {
    if (key == "x264_crf" || key == "encoding.x264Crf") {
        const std::optional<u8> parsed = parse_u8_setting(value);
        if (parsed.has_value() && *parsed <= 51) {
            settings.x264_crf = *parsed;
        }
        return;
    }

    if (key == "nvenc_cq" || key == "encoding.nvencCq") {
        const std::optional<u8> parsed = parse_u8_setting(value);
        if (parsed.has_value() && *parsed <= 51) {
            settings.nvenc_cq = *parsed;
        }
        return;
    }

    if (key == "x264_preset" || key == "encoding.x264Preset") {
        settings.x264_preset = trim_copy(value);
        return;
    }

    if (key == "nvenc_preset" || key == "encoding.nvencPreset") {
        settings.nvenc_preset = trim_copy(value);
        return;
    }

    if (key == "preset" || key == "encoding.preset") {
        const std::string preset = trim_copy(value);
        settings.x264_preset = preset;
        settings.nvenc_preset = preset;
        return;
    }

    if (key == "ffmpeg_threads" || key == "encoding.ffmpegThreads") {
        const std::optional<u8> parsed = parse_u8_setting(value);
        if (parsed.has_value()) {
            settings.ffmpeg_threads = *parsed;
        }
        return;
    }

    if (key == "stop_on_first_error" || key == "execution.stopOnFirstError") {
        const std::optional<bool> parsed = parse_bool_setting(value);
        if (parsed.has_value()) {
            settings.stop_on_first_error = *parsed;
        }
        return;
    }

    if (key == "tools.ffmpegPath") {
        settings.ffmpeg_path = trim_copy(value);
        return;
    }

    if (key == "tools.ffprobePath") {
        settings.ffprobe_path = trim_copy(value);
        return;
    }

    if (key == "output.folderPattern") {
        settings.output_folder_pattern = trim_copy(value);
        return;
    }

    if (key == "output.namingPattern") {
        settings.naming_pattern = trim_copy(value);
        return;
    }

    if (key == "output.overwriteMode") {
        const std::optional<u8> parsed = parse_u8_setting(value);
        if (parsed.has_value() && *parsed <= static_cast<u8>(OverwriteMode::Skip)) {
            settings.overwrite_mode = static_cast<OverwriteMode>(*parsed);
        }
        return;
    }

    if (key == "execution.writeJsonManifest") {
        const std::optional<bool> parsed = parse_bool_setting(value);
        if (parsed.has_value()) {
            settings.write_json_manifest = *parsed;
        }
        return;
    }

    if (key == "execution.writeCsvManifest") {
        const std::optional<bool> parsed = parse_bool_setting(value);
        if (parsed.has_value()) {
            settings.write_csv_manifest = *parsed;
        }
        return;
    }

    if (key == "execution.verifyOutputDurations") {
        const std::optional<bool> parsed = parse_bool_setting(value);
        if (parsed.has_value()) {
            settings.verify_output_durations = *parsed;
        }
        return;
    }

    if (key == "output.copySourceMetadata") {
        const std::optional<bool> parsed = parse_bool_setting(value);
        if (parsed.has_value()) {
            settings.copy_source_metadata = *parsed;
        }
        return;
    }

    if (key == "agents.seeFrames") {
        const std::optional<bool> parsed = parse_bool_setting(value);
        if (parsed.has_value()) {
            settings.agents_see_frames = *parsed;
        }
    }
}

enum class SettingsFileWriter : u8 {
    // The command line's own file, edited by hand: a value is exactly what follows the equals sign.
    Person = 0,
    // The window's file. QSettings puts quotes around a value with a comma, semicolon or equals sign in it, and a
    // backslash before every backslash and quote.
    QSettings = 1,
};

[[nodiscard]] auto qsettings_value(std::string_view text) -> std::string {
    if (text.size() >= 2 && text.starts_with('"') && text.ends_with('"')) {
        text = text.substr(1, text.size() - 2);
    }
    auto value = std::string {};
    value.reserve(text.size());
    for (auto index = size_t {0}; index < text.size(); ++index) {
        const bool escape =
            text[index] == '\\' && index + 1 < text.size() && (text[index + 1] == '\\' || text[index + 1] == '"');
        value.push_back(text[escape ? ++index : index]);
    }
    return value;
}

[[nodiscard]] auto apply_settings_file(
    ExportSettings& settings, const Path& path, const SettingsFileWriter writer) -> bool {
    auto stream = std::ifstream {path};
    if (!stream.good()) {
        return false;
    }

    auto line = std::string {};
    auto section = std::string {};
    while (std::getline(stream, line)) {
        const std::string trimmed = trim_copy(line);
        if (trimmed.starts_with('[') && trimmed.ends_with(']')) {
            section = trimmed.substr(1, trimmed.size() - 2);
            continue;
        }
        const bool is_comment = trimmed.starts_with('#') || trimmed.starts_with(';');
        if (trimmed.empty() || is_comment) {
            continue;
        }

        const size_t separator = trimmed.find('=');
        if (separator == std::string::npos) {
            continue;
        }

        std::string key = trim_copy(std::string_view {trimmed}.substr(0, separator));
        if (!section.empty()) {
            key = section + "." + key;
        }
        const std::string value = trim_copy(std::string_view {trimmed}.substr(separator + 1));
        apply_setting(
            settings, std::move(key), writer == SettingsFileWriter::QSettings ? qsettings_value(value) : value);
    }

    return true;
}

[[nodiscard]] auto has_control_character(const std::string_view value) -> bool {
    return std::ranges::any_of(value, [](const char character) -> bool {
        const auto code = static_cast<unsigned char>(character);
        return code < ' ' || code == 0x7F;
    });
}

} // namespace

auto resolve_cli_settings_paths(
    const Path& executable_path, const bool use_gui_config, const ConfigPathOptions& options) -> CliSettingsPaths {
    const ConfigResolutionResult resolved = resolve_config_paths(executable_path, ConfigStore::Cli, options);
    if (!resolved.ok()) {
        return CliSettingsPaths {
            .use_gui_config = use_gui_config,
            .valid = false,
            .error_message = resolved.error_message,
        };
    }

    return CliSettingsPaths {
        .application_directory = resolved.paths.application_directory,
        .config_root = resolved.paths.config_root,
        .cli_settings_path = resolved.paths.settings_path,
        .gui_settings_path = resolved.paths.gui_settings_path,
        .mode = resolved.paths.mode,
        .use_gui_config = use_gui_config,
    };
}

auto load_cli_settings(const CliSettingsPaths& paths) -> CliResolvedSettings {
    auto result = CliResolvedSettings {};
    result.export_settings.overwrite_mode = OverwriteMode::Overwrite;
    result.export_settings.stop_on_first_error = false;

    if (paths.use_gui_config && paths.mode != ConfigMode::Explicit) {
        result.loaded_gui_settings =
            apply_settings_file(result.export_settings, paths.gui_settings_path, SettingsFileWriter::QSettings);
    }

    result.loaded_cli_settings =
        apply_settings_file(result.export_settings, paths.cli_settings_path, SettingsFileWriter::Person);
    return result;
}

auto validate_settings_overrides(const SettingsOverrides& overrides) -> std::vector<std::string> {
    auto problems = std::vector<std::string> {};
    if (overrides.crf.has_value() && *overrides.crf > maximum_quality_value) {
        problems.emplace_back("crf must be an integer from 0 to 51.");
    }
    if (overrides.cq.has_value() && *overrides.cq > maximum_quality_value) {
        problems.emplace_back("cq must be an integer from 0 to 51.");
    }
    if (has_control_character(overrides.preset)) {
        problems.emplace_back("preset must not contain control characters.");
    }
    if (overrides.encoder_kind.has_value() && *overrides.encoder_kind > EncoderKind::HevcVideoToolbox) {
        problems.emplace_back("encoder is not a supported encoder kind.");
    }
    return problems;
}

auto apply_settings_overrides(ExportSettings settings, const SettingsOverrides& overrides) -> ExportSettings {
    if (overrides.crf.has_value()) {
        settings.x264_crf = *overrides.crf;
    }

    if (overrides.cq.has_value()) {
        settings.nvenc_cq = *overrides.cq;
    }

    if (overrides.threads.has_value()) {
        settings.ffmpeg_threads = *overrides.threads;
    }

    if (!overrides.preset.empty()) {
        settings.x264_preset = overrides.preset;
        settings.nvenc_preset = overrides.preset;
    }

    if (overrides.stop_on_first_error) {
        settings.stop_on_first_error = true;
    }

    if (overrides.verify_output_durations.has_value()) {
        settings.verify_output_durations = *overrides.verify_output_durations;
    }

    if (overrides.encoder_kind.has_value()) {
        settings.encoder_kind = *overrides.encoder_kind;
    }

    return settings;
}

auto resolve_settings(const SettingsResolutionRequest& request) -> SettingsResolution {
    auto resolution = SettingsResolution {};
    resolution.paths =
        resolve_cli_settings_paths(request.executable_path, request.use_gui_config, request.config_options);
    if (resolution.paths.valid) {
        resolution.loaded = load_cli_settings(resolution.paths);
    }
    return resolution;
}

} // namespace vidchopper
