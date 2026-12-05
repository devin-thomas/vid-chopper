#include "acquisition/agent_setup.hpp"

#include "core/path_utils.hpp"

#include <filesystem>
#include <system_error>

namespace vidchopper {

namespace {

// Commands that client configurations already use for a vidchopper entry, so an install a user registered by hand
// is found even outside the standard places.
[[nodiscard]] auto registered_commands(const ClientEnvironment& clients) -> std::vector<Path> {
    auto commands = std::vector<Path> {};
    for (const ClientKind kind : all_client_kinds()) {
        const ClientStatus status = inspect_client(kind, clients, std::nullopt);
        if (status.existing.has_value() && status.problem.empty()) {
            commands.push_back(path_from_utf8(status.existing->command));
        }
    }
    return commands;
}

// A symbolic link to the executable (an alias in a user-local bin folder) registers as its target, so the entry
// keeps working when the link is replaced.
[[nodiscard]] auto stable_path(const ComponentReport& component) -> Path {
    auto error = std::error_code {};
    return std::filesystem::is_symlink(component.path, error) ? component.resolved_path : component.path;
}

} // namespace

auto selected_install(const AgentSetupStatus& status) -> const InstallCandidate* {
    if (!status.discovery.selected.has_value()) {
        return nullptr;
    }
    return &status.discovery.candidates[*status.discovery.selected];
}

auto discover_agent_install(const DiscoveryEnvironment& discovery,
    const ClientEnvironment& clients,
    const std::vector<Path>& search_roots) -> AgentSetupStatus {
    auto environment = discovery;
    environment.search_roots.insert(environment.search_roots.end(), search_roots.begin(), search_roots.end());
    environment.registered_commands = registered_commands(clients);

    auto status = AgentSetupStatus {.platform = clients.platform, .discovery = discover_installation(environment)};
    if (const InstallCandidate* chosen = selected_install(status); chosen != nullptr) {
        status.wanted = ServerEntry {.command = path_to_utf8(stable_path(chosen->mcp)), .args = {}};
    }
    return status;
}

auto inspect_agent_clients(AgentSetupStatus& status, const ClientEnvironment& clients) -> void {
    status.clients.clear();
    for (const ClientKind kind : all_client_kinds()) {
        status.clients.push_back(inspect_client(kind, clients, status.wanted));
    }
}

auto inspect_agent_setup(const DiscoveryEnvironment& discovery,
    const ClientEnvironment& clients,
    const std::vector<Path>& search_roots) -> AgentSetupStatus {
    auto status = discover_agent_install(discovery, clients, search_roots);
    inspect_agent_clients(status, clients);
    return status;
}

auto make_registration_request(
    const AgentSetupStatus& status, const ClientKind client, const bool dry_run) -> RegistrationRequest {
    auto request = RegistrationRequest {.client = client, .dry_run = dry_run};
    if (const InstallCandidate* chosen = selected_install(status); chosen != nullptr) {
        request.executable = stable_path(chosen->mcp);
        request.descriptor = chosen->descriptor;
    }
    return request;
}

auto check_installed_server(
    const AgentSetupStatus& status, const ClientEnvironment& clients) -> std::optional<HandshakeResult> {
    const InstallCandidate* chosen = selected_install(status);
    if (chosen == nullptr || !chosen->descriptor.has_value()) {
        return std::nullopt;
    }
    return verify_mcp_handshake(stable_path(chosen->mcp),
        *chosen->descriptor,
        HandshakeOptions {.executor = clients.executor, .client_version = clients.client_version});
}

} // namespace vidchopper
