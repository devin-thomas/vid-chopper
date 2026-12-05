#pragma once

#include "core/config_paths.hpp"
#include "core/models.hpp"
#include "core/types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace vidchopper {

struct CliSettingsPaths {
    Path application_directory;
    Path config_root;
    Path cli_settings_path;
    Path gui_settings_path;
    ConfigMode mode {ConfigMode::Native};
    bool use_gui_config {false};
    bool valid {true};
    std::string error_message;

    [[nodiscard]] auto operator==(const CliSettingsPaths&) const -> bool = default;
};

struct CliResolvedSettings {
    ExportSettings export_settings;
    bool loaded_cli_settings {false};
    bool loaded_gui_settings {false};

    [[nodiscard]] auto operator==(const CliResolvedSettings&) const -> bool = default;
};

// Per-request values that sit above stored settings and ChapterFile encoder values in the precedence order.
struct SettingsOverrides {
    std::optional<u8> crf;
    std::optional<u8> cq;
    std::optional<u8> threads;
    std::string preset;
    bool stop_on_first_error {false};
    std::optional<bool> verify_output_durations;
    std::optional<EncoderKind> encoder_kind;

    [[nodiscard]] auto operator==(const SettingsOverrides&) const -> bool = default;
};

struct SettingsResolutionRequest {
    Path executable_path;
    bool use_gui_config {false};
    ConfigPathOptions config_options;
};

struct SettingsResolution {
    CliSettingsPaths paths;
    CliResolvedSettings loaded;

    [[nodiscard]] auto ok() const noexcept -> bool {
        return paths.valid;
    }
};

[[nodiscard]] auto resolve_cli_settings_paths(
    const Path& executable_path, bool use_gui_config, const ConfigPathOptions& options = {}) -> CliSettingsPaths;
[[nodiscard]] auto load_cli_settings(const CliSettingsPaths& paths) -> CliResolvedSettings;

// Resolves the settings paths and reads the stored settings. Never creates, writes or truncates a file.
[[nodiscard]] auto resolve_settings(const SettingsResolutionRequest& request) -> SettingsResolution;

// One problem sentence per unsupported override value; empty when every set value is supported.
[[nodiscard]] auto validate_settings_overrides(const SettingsOverrides& overrides) -> std::vector<std::string>;
[[nodiscard]] auto apply_settings_overrides(
    ExportSettings settings, const SettingsOverrides& overrides) -> ExportSettings;

} // namespace vidchopper
