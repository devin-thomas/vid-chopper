#pragma once

#include "acquisition/client_registration.hpp"
#include "acquisition/install_discovery.hpp"

#include <iosfwd>
#include <string>
#include <vector>

namespace vidchopper {

// The `agent` command group that both VidChopperCLI and VidChopperMCP expose, so a local agent that finds either
// executable can discover the installation and connect itself. The desktop app's setup screen calls the same
// functions underneath (discover_installation, register_client).
//
//   agent status                              install, FFmpeg and client state as JSON; changes nothing
//   agent register --client <name> [--dry-run]    adds one "vidchopper" entry to that client
//   agent unregister --client <name> [--dry-run]  removes the entry VidChopper added
//   agent manifest --root <dir> ...           prints vidchopper-install.json for a package folder
//
// Every subcommand accepts --search <folder> (repeatable) to look in a folder that is not a standard location,
// and writes one JSON document to standard output.

enum class AgentExitCode : u8 {
    Success = 0,
    // Not done, and the JSON says what to do: bad arguments, nothing installed, a client missing, a conflict.
    NotDone = 1,
    // Something broke while doing it: a write, the client's command, the handshake.
    Failed = 3,
};

struct AgentCommandContext {
    DiscoveryEnvironment discovery;
    ClientEnvironment clients;
    std::ostream& output;
    std::ostream& error_output;
};

// True when the first argument selects the agent command group.
[[nodiscard]] auto is_agent_command(const std::vector<std::string>& arguments) -> bool;

// `arguments` starts with "agent".
[[nodiscard]] auto run_agent_command(
    const std::vector<std::string>& arguments, const AgentCommandContext& context) -> AgentExitCode;

[[nodiscard]] auto agent_usage() -> std::string;

} // namespace vidchopper
