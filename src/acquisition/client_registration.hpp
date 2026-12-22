#pragma once

#include "acquisition/install_manifest.hpp"
#include "acquisition/mcp_handshake.hpp"
#include "core/config_paths.hpp"
#include "core/types.hpp"
#include "services/process_runner.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

// Detecting the local agent clients and registering VidChopper's MCP server with them, on explicit user intent.
//
// The three clients the SPEC qualifies, and the documentation each route follows (checked 2026-12-05):
//   Claude Code     `claude mcp add|remove --scope user`; the user scope is stored in ~/.claude.json
//                   (or $CLAUDE_CONFIG_DIR/.claude.json). https://code.claude.com/docs/en/mcp
//   Codex           the file ~/.codex/config.toml (or $CODEX_HOME/config.toml), table [mcp_servers.<name>] with
//                   command and args, which its documentation lists as a supported way to configure a server. The
//                   file is edited as text, never through `codex mcp add`, which drops the user's inline comments.
//                   https://developers.openai.com/codex/mcp
//   Claude Desktop  claude_desktop_config.json, key "mcpServers"; no command line exists, so the file is edited.
//                   https://modelcontextprotocol.io/docs/develop/connect-local-servers
// Registration is a separate action from exporting: it changes one client's configuration, adds one entry named
// "vidchopper" and touches nothing else.

enum class ClientKind : u8 {
    ClaudeCode = 0,
    ClaudeDesktop = 1,
    Codex = 2,
};

inline constexpr auto server_entry_name = std::string_view {"vidchopper"};

[[nodiscard]] auto client_kind_name(ClientKind kind) -> std::string_view;
[[nodiscard]] auto parse_client_kind(std::string_view name) -> std::optional<ClientKind>;
[[nodiscard]] auto all_client_kinds() -> std::vector<ClientKind>;

struct ClientEnvironment {
    ConfigPlatform platform {current_config_environment().platform};
    std::optional<Path> home;
    // Windows %APPDATA% and %LOCALAPPDATA%.
    std::optional<Path> roaming_app_data;
    std::optional<Path> local_app_data;
    // Linux $XDG_CONFIG_HOME, when it is an absolute path as its specification requires.
    std::optional<Path> xdg_config_home;
    // CLAUDE_CONFIG_DIR and CODEX_HOME when set.
    std::optional<Path> claude_config_dir;
    std::optional<Path> codex_home;
    std::vector<Path> path_directories;
    // Folders beyond the PATH where a client's installer puts its command, and where its app is installed.
    std::vector<Path> extra_command_directories;
    std::vector<Path> application_directories;
    ProcessExecutor executor {run_process};
    std::chrono::milliseconds command_timeout {std::chrono::seconds {60}};
    std::string client_version;
};

[[nodiscard]] auto current_client_environment() -> ClientEnvironment;

// What one client is told to start.
struct ServerEntry {
    std::string command;
    std::vector<std::string> args;

    [[nodiscard]] auto operator==(const ServerEntry&) const -> bool = default;
};

enum class EntryRelation : u8 {
    Absent = 0,
    // The same command and arguments.
    Identical = 1,
    // A VidChopper MCP server, but another path or other arguments (a moved install, a customized entry).
    VidChopperOther = 2,
    // Something else is registered under the name.
    Foreign = 3,
};

[[nodiscard]] auto entry_relation_name(EntryRelation relation) -> std::string_view;

// Where to get the client and what to do once it is installed.
[[nodiscard]] auto client_install_hint(ClientKind kind) -> std::string;

// What a person copies to register by hand: Claude Code's command line, Codex's config.toml table, or the
// mcpServers member for Claude Desktop's configuration file. It is the same entry registration writes.
[[nodiscard]] auto manual_configuration(
    ClientKind kind, const ServerEntry& entry, ConfigPlatform platform) -> std::string;

enum class ClientRoute : u8 {
    None = 0,
    // The client's own command line.
    ClientCommand = 1,
    // A merge into the client's configuration file.
    ConfigFile = 2,
};

[[nodiscard]] auto client_route_name(ClientRoute route) -> std::string_view;

struct ClientStatus {
    ClientKind kind {ClientKind::ClaudeCode};
    bool installed {false};
    // False when the client does not exist for this operating system.
    bool supported_here {true};
    std::string version;
    Path command_path;
    Path config_path;
    ClientRoute route {ClientRoute::None};
    EntryRelation relation {EntryRelation::Absent};
    std::optional<ServerEntry> existing;
    // The configuration cannot be read or edited safely; nothing will be written until it is fixed.
    std::string problem;
    std::string restart_message;
};

[[nodiscard]] auto inspect_client(
    ClientKind kind, const ClientEnvironment& environment, const std::optional<ServerEntry>& wanted) -> ClientStatus;

enum class RegistrationOutcome : u8 {
    Registered = 0,
    WouldRegister = 1,
    Unchanged = 2,
    Conflict = 3,
    NotInstalled = 4,
    Unsupported = 5,
    Failed = 6,
    Removed = 7,
    WouldRemove = 8,
    NotRegistered = 9,
    NotVidChopper = 10,
};

[[nodiscard]] auto registration_outcome_name(RegistrationOutcome outcome) -> std::string_view;

struct RegistrationRequest {
    ClientKind client {ClientKind::ClaudeCode};
    // The MCP executable to register: absolute, an existing file.
    Path executable;
    // What --describe said, used to verify the handshake.
    std::optional<McpDescriptor> descriptor;
    bool dry_run {false};
};

struct RegistrationResult {
    RegistrationOutcome outcome {RegistrationOutcome::Failed};
    // Success means the request did what was asked, or nothing was needed.
    bool ok {false};
    std::string error_code;
    std::string message;
    std::string next_step;
    ClientStatus client;
    ServerEntry entry;
    // The exact command that ran or would run (ClientCommand route).
    std::vector<std::string> command_line;
    // The exact change to the file (ConfigFile route), as a unified diff.
    std::string diff;
    Path backup_path;
    bool restart_required {false};
    std::optional<HandshakeResult> handshake;
    std::vector<std::string> warnings;
};

[[nodiscard]] auto register_client(
    const ClientEnvironment& environment, const RegistrationRequest& request) -> RegistrationResult;
[[nodiscard]] auto unregister_client(
    const ClientEnvironment& environment, const RegistrationRequest& request) -> RegistrationResult;

} // namespace vidchopper
