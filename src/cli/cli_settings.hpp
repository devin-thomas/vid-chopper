#pragma once

#include "cli/cli_arguments.hpp"
#include "core/models.hpp"
#include "core/types.hpp"
#include "request/settings_resolution.hpp"

namespace vidchopper {

[[nodiscard]] auto ensure_cli_settings_file(const Path& settings_path) -> bool;
[[nodiscard]] auto cli_settings_overrides(const CliArguments& arguments) -> SettingsOverrides;
[[nodiscard]] auto apply_cli_flag_overrides(ExportSettings settings, const CliArguments& arguments) -> ExportSettings;

} // namespace vidchopper
