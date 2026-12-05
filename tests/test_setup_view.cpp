#include "acquisition/setup_view.hpp"
#include "acquisition_test_support.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace vidchopper;
using acq_test::contains;
using acq_test::World;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

[[nodiscard]] auto status_for(const World &world) -> AgentSetupStatus {
  return inspect_agent_setup(world.discovery_environment(),
                             world.client_environment(), {});
}

[[nodiscard]] auto row_for(const SetupView &view,
                           const ClientKind kind) -> const ClientView & {
  const auto found =
      std::ranges::find_if(view.clients, [kind](const ClientView &row) -> bool {
        return row.kind == kind;
      });
  test_support::expect_true(found != view.clients.end(),
                            "every client has a row");
  return *found;
}

// "Connected" needs evidence from the client, which VidChopper never has.
auto never_says_connected(const SetupView &view) -> void {
  auto everything =
      view.server.status + view.server.detail + view.server.media_detail;
  for (const ClientView &row : view.clients) {
    everything += row.status + row.detail + row.restart_guidance +
                  row.action_label + row.action_blocked_reason;
  }
  std::ranges::transform(everything, everything.begin(),
                         [](const char character) -> char {
                           return character >= 'A' && character <= 'Z'
                                      ? static_cast<char>(character - 'A' + 'a')
                                      : character;
                         });
  test_support::expect_true(!contains(everything, "connected"),
                            "no state claims a connection: " + everything);
}

auto nothing_is_installed() -> void {
  const World world;
  const SetupView view = describe_setup(status_for(world), {});
  test_support::expect_true(view.server.state == ServerState::NotFound &&
                                view.server.status == "Not found",
                            "the server is missing");
  test_support::expect_true(
      contains(view.server.detail,
               "Install VidChopper from "
               "https://github.com/devin-thomas/vid-chopper/releases") &&
          contains(view.server.detail, "choose Refresh") &&
          !contains(view.server.detail, "--search"),
      "and the screen says what to install and what to press: " +
          view.server.detail);
  test_support::expect_eq(view.clients.size(), size_t{3},
                          "all three clients get a row");
  for (const ClientView &row : view.clients) {
    test_support::expect_true(row.state == SetupClientState::ClientMissing &&
                                  row.status == "Not installed",
                              "no client is installed");
    test_support::expect_true(row.action == SetupAction::None &&
                                  !row.action_enabled,
                              "so nothing can be applied");
    test_support::expect_true(contains(row.detail, "Install ") &&
                                  contains(row.detail, "from https://"),
                              "and the row says where to get the client: " +
                                  row.detail);
  }
  never_says_connected(view);
}

auto the_server_is_missing_but_a_client_is_there() -> void {
  World world;
  world.add_claude_desktop();
  write_file(world.desktop_json(), "{}");
  const SetupView view = describe_setup(status_for(world), {});
  const ClientView &desktop = row_for(view, ClientKind::ClaudeDesktop);
  test_support::expect_true(desktop.state == SetupClientState::NotRegistered,
                            "the client is ready for an entry");
  test_support::expect_true(desktop.action == SetupAction::Register &&
                                !desktop.action_enabled &&
                                contains(desktop.action_blocked_reason,
                                         "MCP server, which was not found"),
                            "but registering is blocked, with the reason");
  test_support::expect_true(desktop.manual_configuration.empty(),
                            "and there is nothing to copy yet");
}

auto ready_to_register() -> void {
  World world;
  const Path mcp = world.install_bundle();
  world.add_claude_desktop();
  world.add_fake_client("claude");
  const SetupView view = describe_setup(status_for(world), {});
  test_support::expect_true(view.server.state == ServerState::Found &&
                                view.server.path == path_to_utf8(mcp),
                            "the server is found at its path");
  test_support::expect_true(view.server.status.empty() &&
                                view.server.detail.empty() &&
                                view.server.integrity.empty(),
                            "a usable install with no record says nothing more "
                            "than its path and version");
  test_support::expect_eq(view.server.media_status, std::string{"Found"},
                          "FFmpeg is reported separately");

  const ClientView &desktop = row_for(view, ClientKind::ClaudeDesktop);
  test_support::expect_true(desktop.state == SetupClientState::NotRegistered &&
                                desktop.status == "Not registered",
                            "Claude Desktop is ready");
  test_support::expect_true(desktop.action == SetupAction::Register &&
                                desktop.action_enabled &&
                                desktop.action_label == "Register",
                            "and can be registered");
  test_support::expect_true(
      contains(desktop.manual_configuration, "\"mcpServers\"") &&
          contains(desktop.manual_configuration, path_to_utf8(mcp)),
      "the copyable text is the entry registration writes");
  const ClientView &code = row_for(view, ClientKind::ClaudeCode);
  test_support::expect_true(code.state == SetupClientState::NotRegistered &&
                                code.client_version == "2.1.323",
                            "Claude Code is ready");
  test_support::expect_true(
      contains(code.manual_configuration,
               "claude mcp add --scope user vidchopper -- "),
      "its copyable text is the client's command");
  test_support::expect_true(row_for(view, ClientKind::Codex).state ==
                                SetupClientState::ClientMissing,
                            "Codex is not installed here");
  never_says_connected(view);
}

auto registered_and_restart_needed() -> void {
  World world;
  static_cast<void>(world.install_bundle());
  world.add_claude_desktop();
  const AgentSetupStatus before = status_for(world);
  const RegistrationResult done = register_client(
      world.client_environment(),
      make_registration_request(before, ClientKind::ClaudeDesktop, false));
  test_support::expect_true(done.ok, "registered: " + done.message);

  const AgentSetupStatus after = status_for(world);
  const SetupView plain_view = describe_setup(after, {});
  const ClientView &plain = row_for(plain_view, ClientKind::ClaudeDesktop);
  test_support::expect_true(plain.state == SetupClientState::Registered &&
                                plain.status == "Registered",
                            "an entry that was already there is Registered");
  test_support::expect_true(!contains(plain.detail, "Preview change"),
                            "the row does not explain the buttons");
  test_support::expect_true(
      contains(plain.detail, "up to Claude Desktop"),
      "and the row says that the client decides whether it loaded it");
  test_support::expect_true(plain.action == SetupAction::Remove &&
                                plain.action_label == "Remove entry",
                            "it can be removed");

  auto notes = SetupNotes{};
  notes.clients[ClientKind::ClaudeDesktop].restart_needed = true;
  const SetupView noted = describe_setup(after, notes);
  const ClientView &restart = row_for(noted, ClientKind::ClaudeDesktop);
  test_support::expect_true(restart.state == SetupClientState::RestartNeeded &&
                                restart.status ==
                                    "Registered, restart needed" &&
                                contains(restart.detail, "Quit Claude Desktop"),
                            "registering in this session means a restart is "
                            "needed, with the client's own instruction");
  never_says_connected(noted);

  // After a removal the entry is gone, and the client still has to be restarted
  // to notice.
  World bare;
  static_cast<void>(bare.install_bundle());
  bare.add_claude_desktop();
  write_file(bare.desktop_json(), "{}\n");
  const SetupView removed = describe_setup(status_for(bare), notes);
  const ClientView &gone = row_for(removed, ClientKind::ClaudeDesktop);
  test_support::expect_true(gone.state == SetupClientState::RestartNeeded &&
                                contains(gone.detail, "Quit Claude Desktop"),
                            "a removed entry also needs a restart: " +
                                gone.status);
}

auto conflicts() -> void {
  World world;
  static_cast<void>(world.install_bundle());
  world.add_claude_desktop();
  write_file(world.desktop_json(), "{\"mcpServers\": {\"vidchopper\": "
                                   "{\"command\": \"/old/VidChopperMCP\"}}}");
  write_file(world.codex_toml(),
             "[mcp_servers.vidchopper]\ncommand = \"/usr/bin/other-tool\"\n");
  const SetupView view = describe_setup(status_for(world), {});

  const ClientView &other_install = row_for(view, ClientKind::ClaudeDesktop);
  test_support::expect_true(other_install.state ==
                                    SetupClientState::ConflictOtherInstall &&
                                other_install.action == SetupAction::Remove,
                            "another VidChopper install can be removed");
  test_support::expect_true(
      contains(other_install.detail, "/old/VidChopperMCP") &&
          contains(other_install.detail, "Remove the entry"),
      "and the row names it and says what to do");

  const ClientView &other_server = row_for(view, ClientKind::Codex);
  test_support::expect_true(other_server.state ==
                                    SetupClientState::ConflictOtherServer &&
                                other_server.action == SetupAction::None,
                            "a different server is never touched");
  test_support::expect_true(
      contains(other_server.detail, "/usr/bin/other-tool") &&
          contains(other_server.detail,
                   "never replaces an entry it did not add"),
      "and the row says so");
  never_says_connected(view);
}

auto a_configuration_that_cannot_be_edited() -> void {
  World world;
  static_cast<void>(world.install_bundle());
  world.add_claude_desktop();
  write_file(world.desktop_json(), "{ not json");
  const SetupView view = describe_setup(status_for(world), {});
  const ClientView &desktop = row_for(view, ClientKind::ClaudeDesktop);
  test_support::expect_true(desktop.state == SetupClientState::ConfigProblem &&
                                desktop.status == "Needs attention" &&
                                contains(desktop.detail, "not valid JSON") &&
                                desktop.action == SetupAction::None,
                            "an unreadable file is reported and left alone: " +
                                desktop.detail);
}

auto server_check_results() -> void {
  World world;
  static_cast<void>(world.install_bundle());
  world.add_claude_desktop();
  const AgentSetupStatus status = status_for(world);

  auto passed = SetupNotes{};
  passed.server_check =
      check_installed_server(status, world.client_environment());
  const ServerView good = describe_setup(status, passed).server;
  test_support::expect_true(
      good.state == ServerState::CheckPassed &&
          good.status == "Server check passed" &&
          contains(good.detail, "identified itself as vidchopper-mcp"),
      "a server that answered passes: " + good.detail);

  world.handshake_works = false;
  auto failed = SetupNotes{};
  failed.server_check =
      check_installed_server(status, world.client_environment());
  failed.clients[ClientKind::ClaudeDesktop] =
      ClientNote{.server_check_failed = true, .failure_message = "boom"};
  const SetupView view = describe_setup(status, failed);
  test_support::expect_true(
      view.server.state == ServerState::CheckFailed &&
          view.server.status == "Server check failed" &&
          !contains(view.server.detail, "did not pass the check"),
      "a server that did not answer is reported as failed");
  const ClientView &desktop = row_for(view, ClientKind::ClaudeDesktop);
  test_support::expect_true(
      desktop.state == SetupClientState::ServerCheckFailed &&
          desktop.detail == "Nothing was registered." && desktop.action_enabled,
      "a failed registration attempt says nothing was registered and can be "
      "retried");
}

auto results_in_words() -> void {
  World world;
  static_cast<void>(world.install_bundle());
  world.add_claude_desktop();
  write_file(world.desktop_json(), "{}\n");
  const AgentSetupStatus status = status_for(world);

  const RegistrationResult preview = register_client(
      world.client_environment(),
      make_registration_request(status, ClientKind::ClaudeDesktop, true));
  const ResultView previewed =
      describe_registration(preview, ClientKind::ClaudeDesktop);
  test_support::expect_true(
      previewed.ok && !previewed.changed &&
          contains(previewed.headline, "Nothing has been changed") &&
          contains(previewed.preview, "+++ "),
      "a preview says nothing changed and shows the diff");

  const RegistrationResult done = register_client(
      world.client_environment(),
      make_registration_request(status, ClientKind::ClaudeDesktop, false));
  const ResultView registered =
      describe_registration(done, ClientKind::ClaudeDesktop);
  test_support::expect_true(
      registered.ok && registered.changed && registered.restart_needed &&
          registered.headline == "Registered with Claude Desktop." &&
          registered.detail.empty(),
      "registering says what happened; the restart steps belong to the "
      "client's status");
  test_support::expect_true(!registered.backup_path.empty(),
                            "and where the copy is");

  const RegistrationResult again =
      register_client(world.client_environment(),
                      make_registration_request(
                          status_for(world), ClientKind::ClaudeDesktop, false));
  const ResultView unchanged =
      describe_registration(again, ClientKind::ClaudeDesktop);
  test_support::expect_true(
      unchanged.ok && !unchanged.changed && !unchanged.restart_needed &&
          contains(unchanged.headline, "Nothing was changed"),
      "registering twice changes nothing");

  const RegistrationResult removed = unregister_client(
      world.client_environment(),
      make_registration_request(status_for(world), ClientKind::ClaudeDesktop,
                                true));
  test_support::expect_true(
      describe_registration(removed, ClientKind::ClaudeDesktop).headline ==
          "Preview: remove the vidchopper entry from Claude Desktop. Nothing "
          "has been changed.",
      "a removal preview names the entry");

  world.handshake_works = false;
  write_file(world.desktop_json(), "{}\n");
  const RegistrationResult broken =
      register_client(world.client_environment(),
                      make_registration_request(
                          status_for(world), ClientKind::ClaudeDesktop, false));
  const ResultView failed =
      describe_registration(broken, ClientKind::ClaudeDesktop);
  test_support::expect_true(
      !failed.ok && failed.server_check_failed && !failed.changed,
      "a server that fails its check is not registered and is distinguishable");
  test_support::expect_true(
      !contains(failed.detail, "--describe") && !contains(failed.detail, "`") &&
          contains(failed.detail, "Reinstall VidChopper"),
      "the failure says what to do without command lines: " + failed.detail);
}

auto manual_text_for_each_client() -> void {
  const auto entry =
      ServerEntry{.command = "/opt/Vid Chopper/VidChopperMCP", .args = {}};
  test_support::expect_eq(manual_configuration(ClientKind::ClaudeCode, entry,
                                               ConfigPlatform::MacOS),
                          std::string{"claude mcp add --scope user vidchopper "
                                      "-- '/opt/Vid Chopper/VidChopperMCP'"},
                          "Claude Code: the command, quoted for the shell");
  test_support::expect_eq(
      manual_configuration(ClientKind::Codex, entry, ConfigPlatform::MacOS),
      std::string{"[mcp_servers.vidchopper]\ncommand = '/opt/Vid "
                  "Chopper/VidChopperMCP'\nargs = []\n"},
      "Codex: the table registration appends");
  test_support::expect_eq(
      manual_configuration(ClientKind::ClaudeDesktop, entry,
                           ConfigPlatform::MacOS),
      std::string{"{\n  \"mcpServers\": {\n    \"vidchopper\": {\n      "
                  "\"command\": \"/opt/Vid Chopper/"
                  "VidChopperMCP\",\n      \"args\": []\n    }\n  }\n}\n"},
      "Claude Desktop: the member registration inserts");
}

} // namespace

auto main() -> int {
  nothing_is_installed();
  the_server_is_missing_but_a_client_is_there();
  ready_to_register();
  registered_and_restart_needed();
  conflicts();
  a_configuration_that_cannot_be_edited();
  server_check_results();
  results_in_words();
  manual_text_for_each_client();
  return 0;
}
