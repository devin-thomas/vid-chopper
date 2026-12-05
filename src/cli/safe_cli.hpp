#pragma once

#include "cli/cli_app.hpp"
#include "cli/cli_arguments.hpp"

#include <string>

namespace vidchopper {

// The `--non-destructive` mode of the CLI. It resolves the request with the shared request engine and runs it
// through the shared create-only facade (services/create_only_export.hpp), the same policy the MCP server uses:
//
//   - nothing that exists is overwritten, replaced, skipped or renamed, and nothing asks for confirmation;
//   - no settings file is created or written (the stored settings are only read);
//   - a path that is already taken is reported as a collision, as data, and the run changes nothing;
//   - output durations are always verified;
//   - the result is text, or one JSON object on stdout with --json (see docs/cli-safe-mode.md).
//
// Exit codes keep the CLI contract: 0 success, 1 validation or collision before any work, 2 execution or manifest
// failure (including a path that appeared mid-run), 3 tooling.
[[nodiscard]] auto run_safe_cli(const CliRunRequest& request, const CliArguments& arguments) -> CliExitCode;

// When the command line asked for safe mode with --json but could not be parsed, prints the problem as the JSON
// error document (stdout, exit 1) and returns true. Returns false for every other command line.
[[nodiscard]] auto report_safe_parse_failure(const CliRunRequest& request, const std::string& message) -> bool;

} // namespace vidchopper
