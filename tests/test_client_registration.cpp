#include "acquisition/client_registration.hpp"
#include "acquisition_test_support.hpp"

#include <filesystem>
#include <string>
#include <vector>

using namespace vidchopper;
using acq_test::contains;
using acq_test::Json;
using acq_test::World;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

[[nodiscard]] auto request_for(
    const World& world, const ClientKind kind, const bool dry_run = false) -> RegistrationRequest {
    return RegistrationRequest {
        .client = kind, .executable = world.mcp_path(), .descriptor = world.descriptor(), .dry_run = dry_run};
}

[[nodiscard]] auto register_with(
    const World& world, const ClientKind kind, const bool dry_run = false) -> RegistrationResult {
    return register_client(world.client_environment(), request_for(world, kind, dry_run));
}

[[nodiscard]] auto unregister_from(
    const World& world, const ClientKind kind, const bool dry_run = false) -> RegistrationResult {
    return unregister_client(world.client_environment(), request_for(world, kind, dry_run));
}

// ---- Claude Desktop: a configuration file edited in place -------------------------------------------------------

constexpr auto desktop_original =
    "{\n"
    "  // my own notes stay\n"
    "  \"globalShortcut\": \"Ctrl+Space\",\n"
    "  \"mcpServers\": {\n"
    "    \"filesystem\": {\n"
    "      \"command\": \"npx\",\n"
    "      \"args\": [\"-y\", \"@modelcontextprotocol/server-filesystem\", \"/Users/me\"]\n"
    "    }\n"
    "  }\n"
    "}\n";

auto desktop_creates_and_merges() -> void {
    World world;
    world.install_mcp();
    write_file(world.desktop_json(), desktop_original);

    const RegistrationResult preview = register_with(world, ClientKind::ClaudeDesktop, true);
    test_support::expect_true(
        preview.ok && preview.outcome == RegistrationOutcome::WouldRegister, "dry run: " + preview.message);
    test_support::expect_eq(
        read_file(world.desktop_json()), std::string {desktop_original}, "a dry run changes nothing");
    test_support::expect_true(
        acq_test::names_in(world.desktop_json().parent_path()).size() == 1, "and leaves no file behind");
    test_support::expect_true(contains(preview.diff, "+    \"vidchopper\": {")
            && contains(preview.diff, "+      \"command\": " + Json(path_to_utf8(world.mcp_path())).dump()),
        "the diff shows the exact addition");
    test_support::expect_true(contains(preview.diff, "+    },\n+    \"vidchopper\": {\n"),
        "and the comma that the previous entry needs: " + preview.diff);

    const RegistrationResult done = register_with(world, ClientKind::ClaudeDesktop);
    test_support::expect_true(
        done.ok && done.outcome == RegistrationOutcome::Registered, "registered: " + done.message + done.error_code);
    test_support::expect_true(
        done.restart_required && contains(done.next_step, "Quit Claude Desktop"), "the restart is stated");
    test_support::expect_true(done.handshake.has_value() && done.handshake->ok, "the handshake was verified first");
    const std::string after = read_file(world.desktop_json());
    test_support::expect_true(
        after.starts_with(
            "{\n  // my own notes stay\n  \"globalShortcut\": \"Ctrl+Space\",\n  \"mcpServers\": {\n    \"filesystem\": {"),
        "the start of the file is untouched");
    test_support::expect_true(
        contains(after, "\"args\": [\"-y\", \"@modelcontextprotocol/server-filesystem\", \"/Users/me\"]"),
        "the other server is untouched");
    test_support::expect_eq(
        read_file(done.backup_path), std::string {desktop_original}, "a backup of the original exists");
    const Json parsed = Json::parse(after, nullptr, true, true);
    test_support::expect_eq(parsed["mcpServers"]["vidchopper"]["command"].get<std::string>(),
        path_to_utf8(world.mcp_path()),
        "the entry points at the server");
    test_support::expect_eq(parsed["mcpServers"]["filesystem"]["command"].get<std::string>(),
        std::string {"npx"},
        "other entries are intact");

    // Registering again changes nothing, not even a backup.
    const auto before_names = acq_test::names_in(world.desktop_json().parent_path());
    const RegistrationResult again = register_with(world, ClientKind::ClaudeDesktop);
    test_support::expect_true(again.ok && again.outcome == RegistrationOutcome::Unchanged, "idempotent");
    test_support::expect_eq(read_file(world.desktop_json()), after, "same bytes");
    test_support::expect_eq(acq_test::names_in(world.desktop_json().parent_path()), before_names, "no new files");

    // Removing takes out only ours and gives back the original text.
    const RegistrationResult removed = unregister_from(world, ClientKind::ClaudeDesktop);
    test_support::expect_true(
        removed.ok && removed.outcome == RegistrationOutcome::Removed, "removed: " + removed.message);
    test_support::expect_eq(
        read_file(world.desktop_json()), std::string {desktop_original}, "the original text is back, byte for byte");
    test_support::expect_true(
        unregister_from(world, ClientKind::ClaudeDesktop).outcome == RegistrationOutcome::NotRegistered,
        "removing again is harmless");
}

auto desktop_starts_from_nothing() -> void {
    World world;
    world.install_mcp();
    // The configuration folder exists (the app was opened) but the file does not.
    std::filesystem::create_directories(world.desktop_json().parent_path());
    const RegistrationResult done = register_with(world, ClientKind::ClaudeDesktop);
    test_support::expect_true(done.ok, "registered: " + done.message);
    test_support::expect_true(done.backup_path.empty(), "nothing existed to back up");
    const Json parsed = Json::parse(read_file(world.desktop_json()));
    test_support::expect_eq(
        parsed["mcpServers"]["vidchopper"]["args"].size(), size_t {0}, "a fresh file holds the entry");
}

auto desktop_protects_other_entries() -> void {
    {
        World world;
        world.install_mcp();
        const std::string foreign =
            "{\n  \"mcpServers\": {\n    \"vidchopper\": {\n      \"command\": \"/usr/bin/other-tool\"\n    }\n  }\n}\n";
        write_file(world.desktop_json(), foreign);
        const RegistrationResult result = register_with(world, ClientKind::ClaudeDesktop);
        test_support::expect_true(
            !result.ok && result.outcome == RegistrationOutcome::Conflict && result.error_code == "ENTRY_CONFLICT",
            "a foreign entry is a conflict");
        test_support::expect_true(
            contains(result.message, "/usr/bin/other-tool") && contains(result.next_step, "never replaces"),
            "the message names it");
        test_support::expect_eq(read_file(world.desktop_json()), foreign, "and it is left as it was");
        const RegistrationResult removal = unregister_from(world, ClientKind::ClaudeDesktop);
        test_support::expect_true(!removal.ok && removal.error_code == "ENTRY_NOT_VIDCHOPPER",
            "unregister refuses an entry that is not VidChopper's");
        test_support::expect_eq(read_file(world.desktop_json()), foreign, "unchanged");
    }
    {
        World world;
        world.install_mcp();
        const std::string moved = "{\"mcpServers\": {\"vidchopper\": {\"command\": \"/old/place/VidChopperMCP\"}}}";
        write_file(world.desktop_json(), moved);
        const RegistrationResult result = register_with(world, ClientKind::ClaudeDesktop);
        test_support::expect_true(!result.ok && result.outcome == RegistrationOutcome::Conflict,
            "another VidChopper path is a conflict, not a silent replacement");
        test_support::expect_true(contains(result.next_step, "agent unregister --client claude-desktop"),
            "the next step names the exact command");
        test_support::expect_eq(read_file(world.desktop_json()), moved, "unchanged");
        const RegistrationResult removal = unregister_from(world, ClientKind::ClaudeDesktop);
        test_support::expect_true(removal.ok, "a stale VidChopper entry can be removed on request");
        test_support::expect_eq(
            read_file(world.desktop_json()), std::string {"{\"mcpServers\": {}}"}, "only that entry went");
        test_support::expect_true(register_with(world, ClientKind::ClaudeDesktop).ok, "and registering now works");
    }
    {
        World world;
        world.install_mcp();
        const std::string broken = "{\"mcpServers\": {\"a\": ";
        write_file(world.desktop_json(), broken);
        const RegistrationResult result = register_with(world, ClientKind::ClaudeDesktop);
        test_support::expect_true(!result.ok && result.error_code == "CONFIG_UNREADABLE", "invalid JSON is not edited");
        test_support::expect_eq(read_file(world.desktop_json()), broken, "unchanged");
        test_support::expect_eq(
            acq_test::names_in(world.desktop_json().parent_path()).size(), size_t {1}, "no files added");
    }
}

auto desktop_not_installed() -> void {
    World world;
    world.install_mcp();
    const RegistrationResult result = register_with(world, ClientKind::ClaudeDesktop);
    test_support::expect_true(!result.ok && result.outcome == RegistrationOutcome::NotInstalled, "no Claude Desktop");
    test_support::expect_true(
        contains(result.next_step, "https://claude.ai/download"), "the next step says where to get it");
    test_support::expect_true(
        !std::filesystem::exists(world.home / "Library"), "and nothing was created for a client that is not there");
}

auto windows_and_linux_paths() -> void {
    {
        World world;
        world.platform = ConfigPlatform::Windows;
        auto environment = world.client_environment();
        environment.roaming_app_data = world.home / "AppData" / "Roaming";
        std::filesystem::create_directories(*environment.roaming_app_data / "Claude");
        const ClientStatus status = inspect_client(ClientKind::ClaudeDesktop, environment, std::nullopt);
        test_support::expect_true(status.installed, "found by its configuration folder");
        test_support::expect_eq(status.config_path,
            *environment.roaming_app_data / "Claude" / "claude_desktop_config.json",
            "%APPDATA%\\Claude");
    }
    {
        World world;
        world.platform = ConfigPlatform::Linux;
        const ClientStatus status = inspect_client(ClientKind::ClaudeDesktop, world.client_environment(), std::nullopt);
        test_support::expect_eq(
            status.config_path, world.home / ".config" / "Claude" / "claude_desktop_config.json", "~/.config/Claude");
        test_support::expect_true(!status.installed, "not installed");

        auto moved = world.client_environment();
        moved.xdg_config_home = world.home / "settings";
        std::filesystem::create_directories(*moved.xdg_config_home / "Claude");
        const ClientStatus elsewhere = inspect_client(ClientKind::ClaudeDesktop, moved, std::nullopt);
        test_support::expect_true(elsewhere.installed, "found by its folder under XDG_CONFIG_HOME");
        test_support::expect_eq(elsewhere.config_path,
            *moved.xdg_config_home / "Claude" / "claude_desktop_config.json",
            "$XDG_CONFIG_HOME/Claude");
    }
}

// ---- Codex: the TOML file, edited as text, whether or not the `codex` command exists ---------------------------

constexpr auto codex_original = "# codex settings\n"
                                "model = \"gpt\"  # keep this\n"
                                "\n"
                                "[mcp_servers.docs]\n"
                                "command = \"npx\"  # and this\n"
                                "args = [\"-y\", \"docs-mcp\"]\n";

// `codex mcp add` rewrites the whole file and drops inline comments, so VidChopper never runs it, even when the
// command is installed: the file is spliced instead.
auto codex_with_its_command_installed_is_still_spliced() -> void {
    World world;
    world.install_mcp();
    world.add_fake_client("codex");
    write_file(world.codex_toml(), codex_original);

    const RegistrationResult preview = register_with(world, ClientKind::Codex, true);
    test_support::expect_true(preview.ok && preview.client.route == ClientRoute::ConfigFile,
        "the file is edited even though the client has a command");
    test_support::expect_true(preview.command_line.empty(), "no client command is planned");
    test_support::expect_true(contains(preview.diff, "+[mcp_servers.vidchopper]")
            && contains(preview.diff, "+command = '" + path_to_utf8(world.mcp_path()) + "'"),
        "the dry run shows the exact change as a diff");
    test_support::expect_true(world.commands().empty(), "and a dry run runs nothing");
    test_support::expect_eq(read_file(world.codex_toml()), std::string {codex_original}, "unchanged");

    const RegistrationResult done = register_with(world, ClientKind::Codex);
    test_support::expect_true(
        done.ok && done.outcome == RegistrationOutcome::Registered, "registered: " + done.message);
    test_support::expect_true(world.commands().empty(), "`codex mcp add` was not run");
    const std::string after = read_file(world.codex_toml());
    test_support::expect_true(after.starts_with(codex_original),
        "every original byte, inline comments and the docs table included, is still there");
    test_support::expect_eq(read_file(done.backup_path), std::string {codex_original}, "a create-only backup");
    test_support::expect_eq(done.client.version, std::string {"0.171.0"}, "the version is still read from the client");

    const auto names_before = acq_test::names_in(world.codex_toml().parent_path());
    const RegistrationResult again = register_with(world, ClientKind::Codex);
    test_support::expect_true(again.ok && again.outcome == RegistrationOutcome::Unchanged, "idempotent");
    test_support::expect_eq(read_file(world.codex_toml()), after, "same bytes");
    test_support::expect_eq(acq_test::names_in(world.codex_toml().parent_path()), names_before, "no new files");

    const RegistrationResult removed = unregister_from(world, ClientKind::Codex);
    test_support::expect_true(removed.ok && removed.outcome == RegistrationOutcome::Removed, "removed");
    test_support::expect_eq(read_file(world.codex_toml()), std::string {codex_original}, "exactly the original again");
    test_support::expect_true(world.commands().empty(), "`codex mcp remove` was not run");
}

constexpr auto codex_with_neighbours = "# top\r\n"
                                       "model = \"gpt\"  # keep this\r\n"
                                       "\r\n"
                                       "[mcp_servers.before]\r\n"
                                       "command = \"a\"  # one\r\n"
                                       "\r\n"
                                       "[mcp_servers.vidchopper]\r\n"
                                       "command = \"/old/VidChopperMCP\"\r\n"
                                       "args = []\r\n"
                                       "\r\n"
                                       "[mcp_servers.after]  # two\r\n"
                                       "command = \"b\"\r\n"
                                       "\r\n"
                                       "[profiles.fast]\r\n"
                                       "model = \"mini\"\r\n";

auto codex_removal_touches_only_our_table() -> void {
    World world;
    world.install_mcp();
    write_file(world.codex_toml(), codex_with_neighbours);
    // A VidChopper entry at another path is removable, and nothing around it changes.
    const RegistrationResult removed = unregister_from(world, ClientKind::Codex);
    test_support::expect_true(removed.ok && removed.outcome == RegistrationOutcome::Removed, "removed");
    const std::string expected = "# top\r\n"
                                 "model = \"gpt\"  # keep this\r\n"
                                 "\r\n"
                                 "[mcp_servers.before]\r\n"
                                 "command = \"a\"  # one\r\n"
                                 "\r\n"
                                 "[mcp_servers.after]  # two\r\n"
                                 "command = \"b\"\r\n"
                                 "\r\n"
                                 "[profiles.fast]\r\n"
                                 "model = \"mini\"\r\n";
    test_support::expect_eq(read_file(world.codex_toml()), expected, "unrelated tables and comments are byte for byte");
    test_support::expect_eq(read_file(removed.backup_path), std::string {codex_with_neighbours}, "backup");
}

auto codex_appends_in_the_files_own_line_endings() -> void {
    World world;
    world.install_mcp();
    const std::string original = "# crlf file\r\nmodel = \"gpt\"  # keep\r\n[tui]\r\nnotifications = true";
    write_file(world.codex_toml(), original);
    const RegistrationResult done = register_with(world, ClientKind::Codex);
    test_support::expect_true(done.ok, "registered: " + done.message);
    const std::string after = read_file(world.codex_toml());
    test_support::expect_true(after.starts_with(original), "the original bytes are a prefix, comments included");
    test_support::expect_eq(after.substr(original.size()),
        "\r\n\r\n[mcp_servers.vidchopper]\r\ncommand = '" + path_to_utf8(world.mcp_path()) + "'\r\nargs = []\r\n",
        "the new table uses the file's own CRLF line endings");
}

auto codex_through_its_file() -> void {
    World world;
    world.install_mcp();
    write_file(world.codex_toml(), codex_original);

    const RegistrationResult preview = register_with(world, ClientKind::Codex, true);
    test_support::expect_true(preview.ok && preview.client.route == ClientRoute::ConfigFile,
        "no codex command is installed, so the file is edited");
    test_support::expect_true(contains(preview.diff, "+[mcp_servers.vidchopper]")
            && contains(preview.diff, "+command = '" + path_to_utf8(world.mcp_path()) + "'"),
        "the diff");
    test_support::expect_eq(read_file(world.codex_toml()), std::string {codex_original}, "unchanged");

    const RegistrationResult done = register_with(world, ClientKind::Codex);
    test_support::expect_true(done.ok, "registered: " + done.message);
    const std::string after = read_file(world.codex_toml());
    test_support::expect_true(
        after.starts_with(codex_original), "every original byte, comments included, is still there");
    test_support::expect_eq(read_file(done.backup_path), std::string {codex_original}, "backup");
    test_support::expect_true(
        register_with(world, ClientKind::Codex).outcome == RegistrationOutcome::Unchanged, "idempotent");
    test_support::expect_true(world.commands().empty(), "no command ran");

    const RegistrationResult removed = unregister_from(world, ClientKind::Codex);
    test_support::expect_true(removed.ok, "removed");
    test_support::expect_eq(read_file(world.codex_toml()), std::string {codex_original}, "exactly the original again");
}

auto codex_conflicts_and_odd_shapes() -> void {
    {
        World world;
        world.install_mcp();
        const std::string foreign = "[mcp_servers.vidchopper]\ncommand = \"/usr/bin/other\"\n";
        write_file(world.codex_toml(), foreign);
        const RegistrationResult result = register_with(world, ClientKind::Codex);
        test_support::expect_true(result.outcome == RegistrationOutcome::Conflict, "conflict");
        test_support::expect_eq(read_file(world.codex_toml()), foreign, "unchanged");
    }
    {
        World world;
        world.install_mcp();
        const std::string inline_form = "[mcp_servers]\nvidchopper = { command = \"/x\" }\n";
        write_file(world.codex_toml(), inline_form);
        const RegistrationResult result = register_with(world, ClientKind::Codex);
        test_support::expect_true(!result.ok && result.error_code == "CONFIG_UNREADABLE",
            "an inline-table entry is reported, never rewritten");
        test_support::expect_eq(read_file(world.codex_toml()), inline_form, "unchanged");
    }
    {
        World world;
        world.install_mcp();
        const RegistrationResult result = register_with(world, ClientKind::Codex);
        test_support::expect_true(result.outcome == RegistrationOutcome::NotInstalled
                && contains(result.next_step, "codex mcp add vidchopper"),
            "not installed names the manual command");
    }
    {
        // A file that is not valid TOML is left alone. Codex's own command is named as the last resort, with what
        // it does to the file, and it is not run for the user.
        World world;
        world.install_mcp();
        world.add_fake_client("codex");
        const std::string broken = "# notes\nmodel = \"gpt\"\nnotes = \"\"\"never closed\n";
        write_file(world.codex_toml(), broken);
        const RegistrationResult result = register_with(world, ClientKind::Codex);
        test_support::expect_true(
            !result.ok && result.error_code == "CONFIG_UNREADABLE" && contains(result.message, "not valid TOML"),
            "an unparseable file is reported: " + result.message);
        test_support::expect_true(contains(result.next_step, "codex mcp add vidchopper -- ")
                && contains(result.next_step, "drops inline comments"),
            "the documented fallback is named with its cost: " + result.next_step);
        test_support::expect_eq(read_file(world.codex_toml()), broken, "and the file is as it was");
        test_support::expect_true(world.commands().empty(), "the fallback is not run on the user's behalf");
        test_support::expect_eq(
            acq_test::names_in(world.codex_toml().parent_path()).size(), size_t {1}, "no backup either");
    }
}

// ---- Claude Code: the client's command, and its file only read --------------------------------------------------

auto claude_code_through_its_command() -> void {
    World world;
    world.install_mcp();
    world.add_fake_client("claude");
    write_file(world.claude_json(),
        Json {{"numStartups", 3},
            {"mcpServers",
                {{"other", {{"type", "stdio"}, {"command", "x"}, {"args", Json::array()}, {"env", Json::object()}}}}}}
            .dump(2));
    const std::string original = read_file(world.claude_json());

    const RegistrationResult preview = register_with(world, ClientKind::ClaudeCode, true);
    test_support::expect_true(preview.ok, "dry run");
    test_support::expect_eq(preview.command_line,
        (std::vector<std::string> {path_to_utf8(world.bin() / "claude"),
            "mcp",
            "add",
            "--scope",
            "user",
            "vidchopper",
            "--",
            path_to_utf8(world.mcp_path())}),
        "the exact command");
    test_support::expect_eq(read_file(world.claude_json()), original, "unchanged by a dry run");
    test_support::expect_true(world.commands().empty(), "nothing ran");

    const RegistrationResult done = register_with(world, ClientKind::ClaudeCode);
    test_support::expect_true(done.ok && done.outcome == RegistrationOutcome::Registered,
        "registered: " + done.message + " " + done.error_code);
    test_support::expect_eq(world.commands().size(), size_t {1}, "exactly one command");
    test_support::expect_true(
        done.backup_path.empty(), "no copy is made of the file that holds the client's credentials");
    test_support::expect_eq(done.client.version, std::string {"2.1.323"}, "version");
    const Json parsed = Json::parse(read_file(world.claude_json()));
    test_support::expect_true(parsed["mcpServers"].contains("other") && parsed["mcpServers"].contains("vidchopper")
            && parsed["numStartups"] == 3,
        "other settings stay");

    const RegistrationResult again = register_with(world, ClientKind::ClaudeCode);
    test_support::expect_true(again.outcome == RegistrationOutcome::Unchanged, "idempotent");
    test_support::expect_eq(world.commands().size(), size_t {1}, "no second command");

    const RegistrationResult removed = unregister_from(world, ClientKind::ClaudeCode);
    test_support::expect_true(removed.ok, "removed: " + removed.message);
    test_support::expect_eq(
        world.commands().back(), std::string {"claude mcp remove --scope user vidchopper"}, "remove command");
    const Json final_state = Json::parse(read_file(world.claude_json()));
    test_support::expect_true(
        final_state["mcpServers"].contains("other") && !final_state["mcpServers"].contains("vidchopper"),
        "only ours went");
}

auto claude_code_protects_others() -> void {
    {
        World world;
        world.install_mcp();
        world.add_fake_client("claude");
        write_file(world.claude_json(),
            Json {{"mcpServers", {{"vidchopper", {{"type", "http"}, {"url", "https://example.com/mcp"}}}}}}.dump());
        const std::string original = read_file(world.claude_json());
        const RegistrationResult result = register_with(world, ClientKind::ClaudeCode);
        test_support::expect_true(
            result.outcome == RegistrationOutcome::Conflict && contains(result.message, "https://example.com/mcp"),
            "a remote server under the name is a conflict");
        test_support::expect_true(world.commands().empty(), "no command ran");
        test_support::expect_eq(read_file(world.claude_json()), original, "unchanged");
    }
    {
        World world;
        world.install_mcp();
        world.add_fake_client("claude");
        write_file(
            world.claude_json(), Json {{"mcpServers", {{"other", {{"type", "stdio"}, {"command", "x"}}}}}}.dump());
        world.client_command_clobbers = true;
        const RegistrationResult result = register_with(world, ClientKind::ClaudeCode);
        test_support::expect_true(!result.ok && result.error_code == "OTHER_ENTRIES_CHANGED",
            "a client command that touched another server is caught and reported");
    }
    {
        World world;
        world.install_mcp();
        world.add_fake_client("claude");
        world.client_command_fails = true;
        const RegistrationResult result = register_with(world, ClientKind::ClaudeCode);
        test_support::expect_true(
            !result.ok && result.error_code == "CLIENT_COMMAND_FAILED" && contains(result.message, "simulated failure"),
            "the client's own message is passed on");
    }
    {
        World world;
        world.install_mcp();
        world.add_fake_client("claude");
        write_file(world.claude_json(), "{ not json");
        const RegistrationResult result = register_with(world, ClientKind::ClaudeCode);
        test_support::expect_true(!result.ok && result.error_code == "CONFIG_UNREADABLE" && world.commands().empty(),
            "an unreadable file stops everything before a command runs");
    }
    {
        World world;
        world.install_mcp();
        const RegistrationResult result = register_with(world, ClientKind::ClaudeCode);
        test_support::expect_true(result.outcome == RegistrationOutcome::NotInstalled
                && contains(result.next_step, "claude mcp add --scope user vidchopper"),
            "no claude on the machine: the exact command to run later");
    }
}

// ---- Shared -----------------------------------------------------------------------------------------------------

auto never_registers_a_server_that_does_not_start() -> void {
    World world;
    world.install_mcp();
    world.add_fake_client("claude");
    world.handshake_works = false;
    const RegistrationResult result = register_with(world, ClientKind::ClaudeCode);
    test_support::expect_true(
        !result.ok && result.error_code == "SERVER_UNVERIFIED", "a server that fails the handshake is not registered");
    test_support::expect_true(world.commands().empty(), "no client command ran");

    World wrong;
    wrong.install_mcp();
    wrong.add_fake_client("claude");
    wrong.server_name = "someone-else";
    test_support::expect_true(register_with(wrong, ClientKind::ClaudeCode).error_code == "SERVER_UNVERIFIED",
        "a server that introduces itself as something else is not registered");

    World missing;
    const RegistrationResult none = register_with(missing, ClientKind::ClaudeCode);
    test_support::expect_true(none.error_code == "EXECUTABLE_INVALID", "an executable that does not exist");
}

auto the_entry_has_no_hidden_extras() -> void {
    World world;
    world.install_mcp();
    write_file(world.desktop_json(), "{}");
    const RegistrationResult done = register_with(world, ClientKind::ClaudeDesktop);
    test_support::expect_true(done.ok, "registered");
    const Json parsed = Json::parse(read_file(world.desktop_json()));
    test_support::expect_eq(parsed["mcpServers"]["vidchopper"].size(),
        size_t {2},
        "only a command and its (empty) arguments are written: no environment, no settings");
}

} // namespace

auto main() -> int {
    desktop_creates_and_merges();
    desktop_starts_from_nothing();
    desktop_protects_other_entries();
    desktop_not_installed();
    windows_and_linux_paths();
    codex_with_its_command_installed_is_still_spliced();
    codex_through_its_file();
    codex_removal_touches_only_our_table();
    codex_appends_in_the_files_own_line_endings();
    codex_conflicts_and_odd_shapes();
    claude_code_through_its_command();
    claude_code_protects_others();
    never_registers_a_server_that_does_not_start();
    the_entry_has_no_hidden_extras();
    return 0;
}
