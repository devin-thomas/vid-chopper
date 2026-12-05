#include "acquisition/agent_command.hpp"
#include "acquisition/agent_setup.hpp"
#include "acquisition_test_support.hpp"

#include <sstream>
#include <string>
#include <vector>

using namespace vidchopper;
using acq_test::Json;
using acq_test::World;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

[[nodiscard]] auto setup_for(const World& world) -> AgentSetupStatus {
    return inspect_agent_setup(world.discovery_environment(), world.client_environment(), {});
}

auto nothing_installed() -> void {
    const World world;
    const AgentSetupStatus status = setup_for(world);
    test_support::expect_true(selected_install(status) == nullptr, "no install is selected");
    test_support::expect_true(!status.wanted.has_value(), "so there is no entry to write");
    test_support::expect_eq(status.clients.size(), all_client_kinds().size(), "every client is still inspected");

    const RegistrationRequest request = make_registration_request(status, ClientKind::ClaudeDesktop, true);
    test_support::expect_true(request.executable.empty() && request.dry_run, "the request has no executable");
    test_support::expect_true(
        !check_installed_server(status, world.client_environment()).has_value(), "and there is no server to check");
    const RegistrationResult refused = register_client(world.client_environment(), request);
    test_support::expect_true(!refused.ok && refused.error_code == "EXECUTABLE_INVALID", "register_client refuses it");
}

auto an_install_is_found_and_used() -> void {
    World world;
    const Path mcp = world.install_bundle();
    world.add_claude_desktop();
    const AgentSetupStatus status = setup_for(world);
    test_support::expect_true(selected_install(status) != nullptr, "the bundle is found");
    test_support::expect_true(
        status.wanted.has_value() && status.wanted->command == path_to_utf8(mcp), "the entry runs the bundle's server");

    const RegistrationRequest request = make_registration_request(status, ClientKind::ClaudeDesktop, false);
    test_support::expect_eq(request.executable, mcp, "the request registers that server");
    test_support::expect_true(request.descriptor.has_value() && !request.dry_run, "with what it reported about itself");
    const RegistrationRequest preview = make_registration_request(status, ClientKind::ClaudeDesktop, true);
    test_support::expect_true(preview.dry_run, "a dry run is a request option");

    const auto checked = check_installed_server(status, world.client_environment());
    test_support::expect_true(checked.has_value() && checked->ok, "the server passes its check");
    test_support::expect_eq(checked->tools, acq_test::fake_tools, "and lists its tools");
}

auto a_broken_server_fails_its_check() -> void {
    World world;
    static_cast<void>(world.install_bundle());
    const AgentSetupStatus status = setup_for(world);
    world.handshake_works = false;
    const auto checked = check_installed_server(status, world.client_environment());
    test_support::expect_true(checked.has_value() && !checked->ok && !checked->error.empty(),
        "a server that does not answer fails with a reason");
}

// The setup screen and `agent status` must say the same thing about the same machine.
auto the_command_and_the_screen_agree() -> void {
    World world;
    static_cast<void>(world.install_bundle());
    world.add_claude_desktop();
    world.add_fake_client("claude");
    write_file(world.codex_toml(), "[mcp_servers.vidchopper]\ncommand = \"/other/VidChopperMCP\"\n");

    const AgentSetupStatus status = setup_for(world);
    auto output = std::ostringstream {};
    auto errors = std::ostringstream {};
    const AgentExitCode code = run_agent_command({"agent", "status"},
        AgentCommandContext {.discovery = world.discovery_environment(),
            .clients = world.client_environment(),
            .output = output,
            .error_output = errors});
    test_support::expect_true(code == AgentExitCode::Success, "status runs");
    const Json json = Json::parse(output.str());
    test_support::expect_eq(json["data"]["clients"].size(), status.clients.size(), "the same clients");
    for (auto index = size_t {0}; index < status.clients.size(); ++index) {
        const ClientStatus& client = status.clients[index];
        const Json& reported = json["data"]["clients"][index];
        test_support::expect_eq(
            reported["name"].get<std::string>(), std::string {client_kind_name(client.kind)}, "name");
        test_support::expect_eq(reported["installed"].get<bool>(), client.installed, "installed");
        test_support::expect_eq(
            reported["entry"].get<std::string>(), std::string {entry_relation_name(client.relation)}, "entry");
    }
    test_support::expect_eq(json["data"]["installation"]["selected"]["mcp"]["path"].get<std::string>(),
        status.wanted->command,
        "the same server path");
}

} // namespace

auto main() -> int {
    nothing_installed();
    an_install_is_found_and_used();
    a_broken_server_fails_its_check();
    the_command_and_the_screen_agree();
    return 0;
}
