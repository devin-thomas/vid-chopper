#include "acquisition/client_registration.hpp"

#include "acquisition/config_file.hpp"
#include "acquisition/config_text.hpp"
#include "core/path_utils.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <system_error>

namespace vidchopper {

namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;

constexpr auto maximum_message_detail_bytes = size_t {400};

[[nodiscard]] auto is_regular(const Path& path) -> bool {
    auto error = std::error_code {};
    return std::filesystem::is_regular_file(path, error);
}

[[nodiscard]] auto directory_exists(const Path& path) -> bool {
    auto error = std::error_code {};
    return std::filesystem::is_directory(path, error);
}

[[nodiscard]] auto canonical_or(const Path& path) -> Path {
    auto error = std::error_code {};
    const Path canonical = std::filesystem::canonical(path, error);
    return error ? path : canonical;
}

[[nodiscard]] auto executable_name(const std::string_view stem, const ConfigPlatform platform) -> std::string {
    return platform == ConfigPlatform::Windows ? std::string {stem} + ".exe" : std::string {stem};
}

// The client's command line: the PATH first, then the places its own installers use.
[[nodiscard]] auto find_client_command(
    const ClientEnvironment& environment, const std::string_view stem) -> std::optional<Path> {
    const std::string name = executable_name(stem, environment.platform);
    auto directories = environment.path_directories;
    if (environment.home.has_value()) {
        directories.push_back(*environment.home / ".local" / "bin");
    }
    directories.insert(
        directories.end(), environment.extra_command_directories.begin(), environment.extra_command_directories.end());
    for (const Path& directory : directories) {
        const Path candidate = directory / path_from_utf8(name);
        if (is_regular(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

[[nodiscard]] auto run_command(
    const ClientEnvironment& environment, const Path& executable, std::vector<std::string> arguments) -> ProcessResult {
    return environment.executor(ProcessRequest {.executable = executable,
        .arguments = std::move(arguments),
        .timeout = environment.command_timeout,
        .stdout_limit_bytes = 4 * 1024 * 1024,
        .stderr_limit_bytes = 16 * 1024});
}

[[nodiscard]] auto first_token(const std::string& text) -> std::string {
    const size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    const size_t end = text.find_first_of(" \t\r\n", begin);
    return text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
}

// "codex-cli 0.171.0": the last word of the first line.
[[nodiscard]] auto last_token(const std::string& text) -> std::string {
    const std::string line = text.substr(0, text.find('\n'));
    const size_t end = line.find_last_not_of(" \r\t");
    if (end == std::string::npos) {
        return {};
    }
    const size_t space = line.find_last_of(" \t", end);
    const size_t begin = space == std::string::npos ? size_t {0} : space + 1;
    return line.substr(begin, end - begin + 1);
}

[[nodiscard]] auto is_vidchopper_command(const std::string& command) -> bool {
    const std::string name = path_to_utf8(path_from_utf8(command).filename());
    return name == "VidChopperMCP" || name == "VidChopperMCP.exe" || name == "vidchopper-mcp"
        || name == "vidchopper-mcp.exe";
}

[[nodiscard]] auto same_command(const std::string& left, const std::string& right) -> bool {
    return left == right || canonical_or(path_from_utf8(left)) == canonical_or(path_from_utf8(right));
}

[[nodiscard]] auto relation_of(
    const std::optional<ServerEntry>& existing, const std::optional<ServerEntry>& wanted) -> EntryRelation {
    if (!existing.has_value()) {
        return EntryRelation::Absent;
    }
    if (wanted.has_value() && same_command(existing->command, wanted->command) && existing->args == wanted->args) {
        return EntryRelation::Identical;
    }
    return is_vidchopper_command(existing->command) ? EntryRelation::VidChopperOther : EntryRelation::Foreign;
}

// An entry as a client wrote it. A server that is not a plain command (a URL, say) can never be VidChopper's.
[[nodiscard]] auto entry_from_json(const Json& value) -> ServerEntry {
    auto entry = ServerEntry {};
    if (!value.is_object()) {
        entry.command = "(not a command)";
        return entry;
    }
    const std::string type = value.value("type", "stdio");
    if (type != "stdio" || !value.contains("command") || !value["command"].is_string()) {
        entry.command =
            value.contains("url") && value["url"].is_string() ? value["url"].get<std::string>() : "(not a command)";
        return entry;
    }
    entry.command = value["command"].get<std::string>();
    if (value.contains("args") && value["args"].is_array()) {
        for (const Json& argument : value["args"]) {
            entry.args.push_back(argument.is_string() ? argument.get<std::string>() : argument.dump());
        }
    }
    return entry;
}

[[nodiscard]] auto display_command(
    const std::vector<std::string>& arguments, const ConfigPlatform platform) -> std::string {
    auto text = std::string {};
    for (const std::string& argument : arguments) {
        const bool plain = !argument.empty() && argument.find_first_of(" \t\"'\\$&;|<>()`") == std::string::npos;
        auto shown = argument;
        if (!plain) {
            if (platform == ConfigPlatform::Windows) {
                shown = "\"" + argument + "\"";
            } else {
                shown = "'";
                for (const char character : argument) {
                    shown += character == '\'' ? std::string {"'\\''"} : std::string {character};
                }
                shown += "'";
            }
        }
        text += (text.empty() ? "" : " ") + shown;
    }
    return text;
}

// ---- Claude Code ---------------------------------------------------------------------------------------------

[[nodiscard]] auto claude_config_path(const ClientEnvironment& environment) -> std::optional<Path> {
    if (environment.claude_config_dir.has_value()) {
        return *environment.claude_config_dir / ".claude.json";
    }
    if (environment.home.has_value()) {
        return *environment.home / ".claude.json";
    }
    return std::nullopt;
}

struct FileView {
    ConfigFileRead file;
    std::optional<Json> json;
};

[[nodiscard]] auto read_json_file(const Path& path) -> FileView {
    auto view = FileView {.file = read_config_file(path)};
    if (view.file.ok && view.file.exists) {
        Json parsed = Json::parse(view.file.text, nullptr, false, true);
        if (!parsed.is_discarded()) {
            view.json = std::move(parsed);
        }
    }
    return view;
}

[[nodiscard]] auto inspect_claude_code(
    const ClientEnvironment& environment, const std::optional<ServerEntry>& wanted) -> ClientStatus {
    auto status = ClientStatus {.kind = ClientKind::ClaudeCode};
    status.restart_message =
        "Claude Code reads its servers when a session starts: open a new session (or restart the current one) to use "
        "VidChopper.";
    const std::optional<Path> command = find_client_command(environment, "claude");
    const std::optional<Path> config = claude_config_path(environment);
    if (config.has_value()) {
        status.config_path = *config;
    }
    if (!command.has_value()) {
        return status;
    }
    status.installed = true;
    status.command_path = *command;
    status.route = ClientRoute::ClientCommand;
    const ProcessResult version = run_command(environment, *command, {"--version"});
    if (version.ok()) {
        status.version = first_token(version.standard_output);
    }
    if (!config.has_value()) {
        status.problem = "HOME is not set, so Claude Code's configuration cannot be located.";
        return status;
    }
    const FileView view = read_json_file(*config);
    if (!view.file.ok) {
        status.problem = path_to_utf8(*config) + ": " + view.file.error;
        return status;
    }
    if (view.file.exists && !view.json.has_value()) {
        status.problem = path_to_utf8(*config) + " is not valid JSON.";
        return status;
    }
    if (view.json.has_value() && view.json->contains("mcpServers") && (*view.json)["mcpServers"].is_object()
        && (*view.json)["mcpServers"].contains(std::string {server_entry_name})) {
        status.existing = entry_from_json((*view.json)["mcpServers"][std::string {server_entry_name}]);
    }
    status.relation = relation_of(status.existing, wanted);
    return status;
}

// ---- Codex ---------------------------------------------------------------------------------------------------

[[nodiscard]] auto codex_config_path(const ClientEnvironment& environment) -> std::optional<Path> {
    if (environment.codex_home.has_value()) {
        return *environment.codex_home / "config.toml";
    }
    if (environment.home.has_value()) {
        return *environment.home / ".codex" / "config.toml";
    }
    return std::nullopt;
}

[[nodiscard]] auto inspect_codex(
    const ClientEnvironment& environment, const std::optional<ServerEntry>& wanted) -> ClientStatus {
    auto status = ClientStatus {.kind = ClientKind::Codex};
    status.restart_message =
        "Start a new Codex session to use VidChopper. The Codex desktop app and IDE extension need Restart after a "
        "server is saved.";
    const std::optional<Path> command = find_client_command(environment, "codex");
    const std::optional<Path> config = codex_config_path(environment);
    if (config.has_value()) {
        status.config_path = *config;
    }
    const bool home_exists = config.has_value() && directory_exists(config->parent_path());
    status.installed = command.has_value() || home_exists;
    if (!status.installed) {
        return status;
    }
    // Codex's own `mcp add` rewrites the whole file and drops inline comments, so the file is edited as text
    // whether or not the command exists. Its documentation lists editing config.toml directly as a supported way
    // to configure a server: https://developers.openai.com/codex/mcp (checked 2026-12-05).
    status.route = ClientRoute::ConfigFile;
    if (command.has_value()) {
        status.command_path = *command;
        const ProcessResult version = run_command(environment, *command, {"--version"});
        if (version.ok()) {
            status.version = last_token(version.standard_output);
        }
    }
    if (!config.has_value()) {
        status.problem = "HOME is not set, so Codex's configuration cannot be located.";
        return status;
    }
    const ConfigFileRead file = read_config_file(*config);
    if (!file.ok) {
        status.problem = path_to_utf8(*config) + ": " + file.error;
        return status;
    }
    if (file.exists) {
        const TomlServerLookup lookup = toml_lookup_server(file.text, server_entry_name);
        if (lookup.malformed) {
            status.problem = path_to_utf8(*config)
                + " is not valid TOML (it ends inside a multi-line string, an array or an inline table).";
            return status;
        }
        if (lookup.unsupported_shape) {
            status.problem = path_to_utf8(*config)
                + " defines mcp_servers.vidchopper in a form VidChopper does not edit (dotted keys or an inline "
                  "table).";
            return status;
        }
        if (lookup.found) {
            status.existing = ServerEntry {
                .command = lookup.has_command ? lookup.command : std::string {"(no command)"}, .args = lookup.args};
        }
    }
    status.relation = relation_of(status.existing, wanted);
    return status;
}

// ---- Claude Desktop ------------------------------------------------------------------------------------------

[[nodiscard]] auto desktop_config_path(const ClientEnvironment& environment) -> std::optional<Path> {
    if (environment.platform == ConfigPlatform::Windows) {
        return environment.roaming_app_data.has_value()
            ? std::optional<Path> {*environment.roaming_app_data / "Claude" / "claude_desktop_config.json"}
            : std::nullopt;
    }
    if (!environment.home.has_value()) {
        return std::nullopt;
    }
    if (environment.platform == ConfigPlatform::MacOS) {
        return *environment.home / "Library" / "Application Support" / "Claude" / "claude_desktop_config.json";
    }
    return environment.xdg_config_home.value_or(*environment.home / ".config") / "Claude"
        / "claude_desktop_config.json";
}

[[nodiscard]] auto inspect_desktop(
    const ClientEnvironment& environment, const std::optional<ServerEntry>& wanted) -> ClientStatus {
    auto status = ClientStatus {.kind = ClientKind::ClaudeDesktop};
    status.restart_message =
        "Quit Claude Desktop completely and open it again; it reads its server list only at startup.";
    const std::optional<Path> config = desktop_config_path(environment);
    if (config.has_value()) {
        status.config_path = *config;
    }
    auto app = Path {};
    if (environment.platform == ConfigPlatform::MacOS) {
        for (const Path& folder : environment.application_directories) {
            const Path candidate = folder / "Claude.app";
            if (directory_exists(candidate)) {
                app = candidate;
                break;
            }
        }
    }
    status.installed = !app.empty() || (config.has_value() && directory_exists(config->parent_path()));
    if (!status.installed) {
        return status;
    }
    status.route = ClientRoute::ConfigFile;
    if (!app.empty()) {
        const ProcessResult version = run_command(environment,
            Path {"/usr/bin/plutil"},
            {"-extract",
                "CFBundleShortVersionString",
                "raw",
                "-o",
                "-",
                path_to_utf8(app / "Contents" / "Info.plist")});
        if (version.ok()) {
            status.version = first_token(version.standard_output);
        }
    }
    if (!config.has_value()) {
        status.problem =
            "The location of Claude Desktop's configuration cannot be worked out (HOME or APPDATA is not set).";
        return status;
    }
    const ConfigFileRead file = read_config_file(*config);
    if (!file.ok) {
        status.problem = path_to_utf8(*config) + ": " + file.error;
        return status;
    }
    if (file.exists) {
        const JsonMemberLookup lookup = json_lookup_member(file.text, {"mcpServers"}, server_entry_name);
        if (!lookup.valid) {
            status.problem = path_to_utf8(*config) + " is not valid JSON: " + lookup.error + ".";
            return status;
        }
        if (lookup.parent_not_object) {
            status.problem = path_to_utf8(*config) + " has an mcpServers value that is not an object.";
            return status;
        }
        if (lookup.member_exists) {
            const std::optional<Json> value = parse_json_tolerant(lookup.value_text);
            status.existing = value.has_value() ? entry_from_json(*value) : ServerEntry {.command = "(unreadable)"};
        }
    }
    status.relation = relation_of(status.existing, wanted);
    return status;
}

// ---- Shared flow ---------------------------------------------------------------------------------------------

[[nodiscard]] auto status_for(const ClientKind kind,
    const ClientEnvironment& environment,
    const std::optional<ServerEntry>& wanted) -> ClientStatus {
    if (kind == ClientKind::ClaudeCode) {
        return inspect_claude_code(environment, wanted);
    }
    if (kind == ClientKind::Codex) {
        return inspect_codex(environment, wanted);
    }
    return inspect_desktop(environment, wanted);
}

[[nodiscard]] auto manual_hint(
    const ClientKind kind, const ServerEntry& entry, const ConfigPlatform platform) -> std::string {
    if (kind == ClientKind::ClaudeCode) {
        return "claude mcp add --scope user vidchopper -- " + display_command({entry.command}, platform);
    }
    if (kind == ClientKind::Codex) {
        return "codex mcp add vidchopper -- " + display_command({entry.command}, platform);
    }
    return "add \"vidchopper\": {\"command\": " + OrderedJson(entry.command).dump()
        + "} under \"mcpServers\" in claude_desktop_config.json";
}

[[nodiscard]] auto install_hint(const ClientKind kind) -> std::string {
    if (kind == ClientKind::ClaudeCode) {
        return "Install Claude Code from https://code.claude.com/docs/en/setup and make sure `claude` is on the PATH, "
               "then register again.";
    }
    if (kind == ClientKind::Codex) {
        return "Install the Codex CLI (https://developers.openai.com/codex/cli) and make sure `codex` is on the PATH, "
               "then register again.";
    }
    return "Install Claude Desktop from https://claude.ai/download and open it once so it creates its configuration "
           "folder, then register again.";
}

// Only Claude Code is registered through its own command line; the other two clients are edited as text.
[[nodiscard]] auto remove_command(const ClientStatus& client) -> std::vector<std::string> {
    return {path_to_utf8(client.command_path), "mcp", "remove", "--scope", "user", std::string {server_entry_name}};
}

[[nodiscard]] auto add_command(const ClientStatus& client, const ServerEntry& entry) -> std::vector<std::string> {
    return {path_to_utf8(client.command_path),
        "mcp",
        "add",
        "--scope",
        "user",
        std::string {server_entry_name},
        "--",
        entry.command};
}

// What to say when a configuration file cannot be edited safely. Codex's own `codex mcp add` is the documented
// last resort for a file the text editor cannot handle: it rewrites the whole file and drops inline comments, so
// it is never run on the user's behalf.
[[nodiscard]] auto unreadable_next_step(
    const ClientKind kind, const ServerEntry& entry, const ConfigPlatform platform) -> std::string {
    auto text = std::string {"Nothing was changed. Fix or move that file, then try again."};
    if (kind == ClientKind::Codex) {
        text += " If you would rather have Codex rewrite the file itself, run `" + manual_hint(kind, entry, platform)
            + "`; Codex then rewrites the whole file and drops inline comments, so copy config.toml first.";
    }
    return text;
}

// Every server except ours, so a client command that touches another entry is noticed.
[[nodiscard]] auto other_entries(const ClientStatus& client) -> std::optional<Json> {
    if (client.kind == ClientKind::ClaudeCode) {
        const FileView view = read_json_file(client.config_path);
        if (!view.json.has_value() || !view.json->contains("mcpServers") || !(*view.json)["mcpServers"].is_object()) {
            return Json::object();
        }
        Json servers = (*view.json)["mcpServers"];
        servers.erase(std::string {server_entry_name});
        return servers;
    }
    return std::nullopt;
}

auto fail(RegistrationResult& result,
    const RegistrationOutcome outcome,
    std::string code,
    std::string message,
    std::string next_step) -> void {
    result.outcome = outcome;
    result.ok = false;
    result.error_code = std::move(code);
    result.message = std::move(message);
    result.next_step = std::move(next_step);
}

// Checks shared by register and unregister: the client exists and its configuration can be edited.
[[nodiscard]] auto precheck(RegistrationResult& result, const ConfigPlatform platform) -> bool {
    const ClientStatus& client = result.client;
    const std::string name {client_kind_name(client.kind)};
    if (!client.supported_here) {
        fail(result,
            RegistrationOutcome::Unsupported,
            "CLIENT_UNSUPPORTED",
            name + " is not available on this operating system.",
            "Use a client that runs here.");
        return false;
    }
    if (!client.installed) {
        fail(result,
            RegistrationOutcome::NotInstalled,
            "CLIENT_NOT_INSTALLED",
            name + " was not found on this computer.",
            install_hint(client.kind) + " To register by hand: " + manual_hint(client.kind, result.entry, platform)
                + ".");
        return false;
    }
    if (!client.problem.empty()) {
        fail(result,
            RegistrationOutcome::Failed,
            "CONFIG_UNREADABLE",
            client.problem,
            unreadable_next_step(client.kind, result.entry, platform));
        return false;
    }
    return true;
}

[[nodiscard]] auto run_client_edit(
    const ClientEnvironment& environment, RegistrationResult& result, const bool removing) -> bool {
    const ClientStatus client = result.client;
    const std::optional<Json> before = other_entries(client);
    // Claude Code's file holds credentials, so it is not copied here; the client keeps its own backup of it.
    const std::vector<std::string>& line = result.command_line;
    const ProcessResult ran =
        run_command(environment, path_from_utf8(line.front()), std::vector<std::string> {line.begin() + 1, line.end()});
    if (!ran.ok()) {
        auto detail = ran.standard_error.empty() ? ran.standard_output : ran.standard_error;
        if (detail.size() > maximum_message_detail_bytes) {
            detail.resize(maximum_message_detail_bytes);
        }
        fail(result,
            RegistrationOutcome::Failed,
            "CLIENT_COMMAND_FAILED",
            std::string {client_kind_name(client.kind)} + " rejected the change: " + detail,
            "Run the command shown in command_line yourself to see the client's own message.");
        return false;
    }
    const ClientStatus after = status_for(
        client.kind, environment, removing ? std::optional<ServerEntry> {} : std::optional<ServerEntry> {result.entry});
    const bool landed = removing ? after.relation == EntryRelation::Absent : after.relation == EntryRelation::Identical;
    if (!landed || !after.problem.empty()) {
        fail(result,
            RegistrationOutcome::Failed,
            "VERIFY_FAILED",
            std::string {client_kind_name(client.kind)}
                + " accepted the command but its configuration does not show the expected change.",
            "Check the client's own server list.");
        return false;
    }
    const std::optional<Json> later = other_entries(after);
    if (before.has_value() && later.has_value() && *before != *later) {
        fail(result,
            RegistrationOutcome::Failed,
            "OTHER_ENTRIES_CHANGED",
            "The client changed other servers while saving. VidChopper did not do that.",
            result.backup_path.empty() ? std::string {"Check the client's own server list."}
                                       : "A copy of the previous file is at " + path_to_utf8(result.backup_path) + ".");
        return false;
    }
    result.client = after;
    return true;
}

[[nodiscard]] auto run_file_edit(
    RegistrationResult& result, const bool removing, const ConfigPlatform platform) -> bool {
    const ClientStatus& client = result.client;
    const ConfigFileRead file = read_config_file(client.config_path);
    if (!file.ok) {
        fail(result, RegistrationOutcome::Failed, "CONFIG_UNREADABLE", file.error, "Nothing was changed.");
        return false;
    }
    auto edit = TextEditResult {};
    if (client.kind == ClientKind::ClaudeDesktop) {
        if (removing) {
            edit = json_remove_member(file.text, {"mcpServers"}, server_entry_name);
        } else {
            auto value = OrderedJson::object();
            value["command"] = result.entry.command;
            value["args"] = OrderedJson(result.entry.args);
            edit = json_insert_member(file.text, {"mcpServers"}, server_entry_name, value);
        }
    } else if (removing) {
        edit = toml_remove_server(file.text, server_entry_name);
    } else {
        edit = toml_append_server(file.text, server_entry_name, result.entry.command, result.entry.args);
    }
    if (!edit.ok) {
        fail(result,
            RegistrationOutcome::Failed,
            "CONFIG_UNREADABLE",
            edit.error,
            unreadable_next_step(client.kind, result.entry, platform));
        return false;
    }
    const std::string label = path_to_utf8(client.config_path);
    result.diff = unified_diff(file.text, edit.text, label, label);
    if (result.outcome == RegistrationOutcome::WouldRegister || result.outcome == RegistrationOutcome::WouldRemove) {
        return true;
    }
    const ConfigWriteResult written = write_config_file(client.config_path, file.exists, file.text, edit.text);
    if (written.status == ConfigWriteStatus::Changed) {
        fail(result,
            RegistrationOutcome::Failed,
            "CONFIG_CHANGED",
            "The client's configuration changed while it was being edited, so nothing was written.",
            "Close the client, then try again.");
        return false;
    }
    if (written.status != ConfigWriteStatus::Written) {
        fail(result, RegistrationOutcome::Failed, "WRITE_FAILED", written.error, "Nothing was changed.");
        return false;
    }
    result.backup_path = written.backup_path;
    return true;
}

} // namespace

auto client_kind_name(const ClientKind kind) -> std::string_view {
    if (kind == ClientKind::ClaudeDesktop) {
        return "claude-desktop";
    }
    if (kind == ClientKind::Codex) {
        return "codex";
    }
    return "claude-code";
}

auto all_client_kinds() -> std::vector<ClientKind> {
    return {ClientKind::ClaudeCode, ClientKind::ClaudeDesktop, ClientKind::Codex};
}

auto parse_client_kind(const std::string_view name) -> std::optional<ClientKind> {
    for (const ClientKind kind : all_client_kinds()) {
        if (client_kind_name(kind) == name) {
            return kind;
        }
    }
    return std::nullopt;
}

auto client_install_hint(const ClientKind kind) -> std::string {
    return install_hint(kind);
}

auto manual_configuration(
    const ClientKind kind, const ServerEntry& entry, const ConfigPlatform platform) -> std::string {
    if (kind == ClientKind::ClaudeCode) {
        auto line = std::vector<std::string> {
            "claude", "mcp", "add", "--scope", "user", std::string {server_entry_name}, "--", entry.command};
        line.insert(line.end(), entry.args.begin(), entry.args.end());
        return display_command(line, platform);
    }
    if (kind == ClientKind::Codex) {
        return toml_append_server("", server_entry_name, entry.command, entry.args).text;
    }
    auto member = OrderedJson::object();
    member["command"] = entry.command;
    member["args"] = OrderedJson(entry.args);
    auto document = OrderedJson::object();
    document["mcpServers"][std::string {server_entry_name}] = member;
    return document.dump(2) + std::string {'\n'};
}

auto entry_relation_name(const EntryRelation relation) -> std::string_view {
    if (relation == EntryRelation::Identical) {
        return "identical";
    }
    if (relation == EntryRelation::VidChopperOther) {
        return "vidchopper_other";
    }
    if (relation == EntryRelation::Foreign) {
        return "foreign";
    }
    return "absent";
}

auto client_route_name(const ClientRoute route) -> std::string_view {
    if (route == ClientRoute::ClientCommand) {
        return "client_command";
    }
    if (route == ClientRoute::ConfigFile) {
        return "config_file";
    }
    return "none";
}

auto registration_outcome_name(const RegistrationOutcome outcome) -> std::string_view {
    constexpr auto names = std::to_array<std::string_view>({"registered",
        "would_register",
        "unchanged",
        "conflict",
        "not_installed",
        "unsupported",
        "failed",
        "removed",
        "would_remove",
        "not_registered",
        "not_vidchopper"});
    return names[static_cast<size_t>(outcome)];
}

auto current_client_environment() -> ClientEnvironment {
    const ConfigEnvironment config = current_config_environment();
    auto environment = ClientEnvironment {.platform = config.platform, .home = config.home_directory};
    if (config.platform == ConfigPlatform::MacOS) {
        // Homebrew's two prefixes, and where an app is dragged to.
        environment.extra_command_directories = {Path {"/opt/homebrew/bin"}, Path {"/usr/local/bin"}};
        environment.application_directories = {Path {"/Applications"}};
        if (config.home_directory.has_value()) {
            environment.application_directories.push_back(*config.home_directory / "Applications");
        }
    }
    environment.claude_config_dir = environment_path("CLAUDE_CONFIG_DIR");
    environment.codex_home = environment_path("CODEX_HOME");
    if (config.platform == ConfigPlatform::Windows) {
        environment.roaming_app_data = environment_path("APPDATA");
        environment.local_app_data = environment_path("LOCALAPPDATA");
    }
    if (config.platform == ConfigPlatform::Linux && config.xdg_config_home.has_value()
        && config.xdg_config_home->is_absolute()) {
        environment.xdg_config_home = config.xdg_config_home;
    }
    if (const std::optional<Path> path = environment_path("PATH"); path.has_value()) {
        const std::string text = path_to_utf8(*path);
        const char separator = config.platform == ConfigPlatform::Windows ? ';' : ':';
        auto begin = size_t {0};
        while (begin <= text.size()) {
            const size_t end = text.find(separator, begin);
            const std::string part = text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
            if (!part.empty()) {
                environment.path_directories.push_back(path_from_utf8(part));
            }
            if (end == std::string::npos) {
                break;
            }
            begin = end + 1;
        }
    }
    environment.client_version = VIDCHOPPER_DISPLAY_VERSION;
    return environment;
}

auto inspect_client(const ClientKind kind,
    const ClientEnvironment& environment,
    const std::optional<ServerEntry>& wanted) -> ClientStatus {
    return status_for(kind, environment, wanted);
}

auto register_client(const ClientEnvironment& environment, const RegistrationRequest& request) -> RegistrationResult {
    auto result = RegistrationResult {};
    result.entry = ServerEntry {.command = path_to_utf8(request.executable), .args = {}};
    auto error = std::error_code {};
    if (!request.executable.is_absolute() || !std::filesystem::is_regular_file(request.executable, error)) {
        fail(result,
            RegistrationOutcome::Failed,
            "EXECUTABLE_INVALID",
            "The MCP executable must be an absolute path to an existing file: " + path_to_utf8(request.executable),
            "Run `agent status` to find the installed VidChopperMCP.");
        return result;
    }
    result.client = status_for(request.client, environment, result.entry);
    if (!precheck(result, environment.platform)) {
        return result;
    }
    const ClientStatus client = result.client;

    if (client.relation == EntryRelation::VidChopperOther || client.relation == EntryRelation::Foreign) {
        const std::string existing = client.existing.has_value() ? client.existing->command : std::string {};
        if (client.relation == EntryRelation::VidChopperOther) {
            fail(result,
                RegistrationOutcome::Conflict,
                "ENTRY_CONFLICT",
                "A server named 'vidchopper' is already registered at a different path or with other arguments: "
                    + existing + ". It was left as it is.",
                "If that install is gone, or you want this one instead, run `VidChopperCLI agent unregister --client "
                    + std::string {client_kind_name(client.kind)} + "` and then register again.");
        } else {
            fail(result,
                RegistrationOutcome::Conflict,
                "ENTRY_CONFLICT",
                "A different server is already registered under the name 'vidchopper': " + existing
                    + ". It was left as it is.",
                "Remove or rename that entry in the client yourself if it is not needed, then register again. "
                "VidChopper never replaces an entry it did not create.");
        }
        return result;
    }

    // A server that does not start is never registered.
    if (!request.descriptor.has_value()) {
        fail(result,
            RegistrationOutcome::Failed,
            "SERVER_UNVERIFIED",
            "No --describe output was given for the executable.",
            "Run `agent status` first.");
        return result;
    }
    const HandshakeResult handshake = verify_mcp_handshake(request.executable,
        *request.descriptor,
        HandshakeOptions {.executor = environment.executor, .client_version = environment.client_version});
    result.handshake = handshake;
    if (!handshake.ok) {
        fail(result,
            RegistrationOutcome::Failed,
            "SERVER_UNVERIFIED",
            "The MCP server did not pass the handshake check: " + handshake.error,
            "Nothing was registered. Reinstall VidChopper, or run `" + path_to_utf8(request.executable)
                + " --describe` to see what it reports.");
        return result;
    }

    if (client.relation == EntryRelation::Identical) {
        result.outcome = RegistrationOutcome::Unchanged;
        result.ok = true;
        result.message = "VidChopper is already registered with " + std::string {client_kind_name(client.kind)}
            + ", with the same command. Nothing was changed.";
        return result;
    }

    result.outcome = request.dry_run ? RegistrationOutcome::WouldRegister : RegistrationOutcome::Registered;
    if (client.route == ClientRoute::ClientCommand) {
        result.command_line = add_command(client, result.entry);
        if (!request.dry_run && !run_client_edit(environment, result, false)) {
            return result;
        }
    } else if (!run_file_edit(result, false, environment.platform)) {
        return result;
    }
    result.ok = true;
    result.restart_required = !request.dry_run;
    result.message = request.dry_run
        ? "Nothing was changed. This is what registration would do."
        : "VidChopper is registered with " + std::string {client_kind_name(client.kind)} + " (user scope).";
    if (!request.dry_run) {
        result.next_step = client.restart_message;
    }
    return result;
}

auto unregister_client(const ClientEnvironment& environment, const RegistrationRequest& request) -> RegistrationResult {
    auto result = RegistrationResult {};
    result.entry = ServerEntry {.command = path_to_utf8(request.executable), .args = {}};
    result.client = status_for(request.client, environment, std::nullopt);
    if (!precheck(result, environment.platform)) {
        return result;
    }
    const ClientStatus client = result.client;
    if (client.relation == EntryRelation::Absent) {
        result.outcome = RegistrationOutcome::NotRegistered;
        result.ok = true;
        result.message = "VidChopper is not registered with this client. Nothing was changed.";
        return result;
    }
    if (client.relation == EntryRelation::Foreign) {
        fail(result,
            RegistrationOutcome::NotVidChopper,
            "ENTRY_NOT_VIDCHOPPER",
            "The server named 'vidchopper' is not VidChopper's ("
                + (client.existing.has_value() ? client.existing->command : std::string {})
                + "), so it was left in place.",
            "Remove it in the client yourself if you want it gone.");
        return result;
    }
    result.outcome = request.dry_run ? RegistrationOutcome::WouldRemove : RegistrationOutcome::Removed;
    if (client.route == ClientRoute::ClientCommand) {
        result.command_line = remove_command(client);
        if (!request.dry_run && !run_client_edit(environment, result, true)) {
            return result;
        }
    } else if (!run_file_edit(result, true, environment.platform)) {
        return result;
    }
    result.ok = true;
    result.restart_required = !request.dry_run;
    result.message = request.dry_run
        ? "Nothing was changed. This is what removal would do."
        : "The vidchopper entry was removed from " + std::string {client_kind_name(client.kind)} + ".";
    if (!request.dry_run) {
        result.next_step = client.restart_message;
    }
    return result;
}

} // namespace vidchopper
