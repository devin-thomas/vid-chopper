#pragma once

#include "cli/cli_app.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

// `VidChopperCLI live ...`: work in an open VidChopper window, where the person sees each change as it is made. Every
// command prints one JSON document in the envelope of the agent commands and the MCP tools.
[[nodiscard]] auto is_live_command(const std::vector<std::string>& arguments) -> bool;
[[nodiscard]] auto run_live_cli(const CliRunRequest& request) -> CliExitCode;
[[nodiscard]] auto live_usage() -> std::string_view;

} // namespace vidchopper
