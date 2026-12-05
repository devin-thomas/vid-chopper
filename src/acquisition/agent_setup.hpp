#pragma once

#include "acquisition/client_registration.hpp"
#include "acquisition/install_discovery.hpp"
#include "acquisition/mcp_handshake.hpp"

#include <optional>
#include <vector>

namespace vidchopper {

// What `VidChopperCLI agent status|register|unregister` and the desktop app's MCP setup screen both do first:
// find the installed MCP server, work out the entry that registration would write, and look at each client. Both
// call these functions, so the screen and the headless command report and register the same way. Nothing here
// changes the machine; registration itself is register_client and unregister_client.

struct AgentSetupStatus {
    ConfigPlatform platform {current_config_environment().platform};
    DiscoveryReport discovery;
    // The entry that registration writes: the selected install's MCP server, by its stable path.
    std::optional<ServerEntry> wanted;
    // One entry per client, in all_client_kinds() order. Empty until inspect_agent_clients runs.
    std::vector<ClientStatus> clients;
};

// The installed server that registration would use, or nothing.
[[nodiscard]] auto selected_install(const AgentSetupStatus& status) -> const InstallCandidate*;

// Finds the installation. `search_roots` are folders the user named, looked at in addition to the standard places.
// An install that a client already points at is found even outside them.
[[nodiscard]] auto discover_agent_install(const DiscoveryEnvironment& discovery,
    const ClientEnvironment& clients,
    const std::vector<Path>& search_roots) -> AgentSetupStatus;

// Looks at every client against the entry that would be written.
auto inspect_agent_clients(AgentSetupStatus& status, const ClientEnvironment& clients) -> void;

[[nodiscard]] auto inspect_agent_setup(const DiscoveryEnvironment& discovery,
    const ClientEnvironment& clients,
    const std::vector<Path>& search_roots) -> AgentSetupStatus;

// The request that registers the selected install with `client`. The executable is empty when no usable install
// was found, which register_client then refuses.
[[nodiscard]] auto make_registration_request(
    const AgentSetupStatus& status, ClientKind client, bool dry_run) -> RegistrationRequest;

// Starts the selected install's MCP server the way a client would and completes the handshake. Nothing when no
// usable install was found.
[[nodiscard]] auto check_installed_server(
    const AgentSetupStatus& status, const ClientEnvironment& clients) -> std::optional<HandshakeResult>;

} // namespace vidchopper
