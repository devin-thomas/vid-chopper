#include "acquisition/agent_command.hpp"

#include "core/path_utils.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <ostream>
#include <set>
#include <system_error>

namespace vidchopper {

namespace {

using Json = nlohmann::ordered_json;

constexpr auto group_name = std::string_view {"agent"};

struct ParsedArguments {
    std::string subcommand;
    std::optional<ClientKind> client;
    bool dry_run {false};
    std::vector<Path> search_roots;
    // manifest
    Path root;
    std::string gui;
    std::string cli;
    std::string mcp;
    std::vector<std::string> skills;
    std::string error;
};

[[nodiscard]] auto parse_arguments(const std::vector<std::string>& arguments) -> ParsedArguments {
    auto parsed = ParsedArguments {};
    if (arguments.size() < 2) {
        parsed.error = "Name a subcommand: status, register, unregister or manifest.";
        return parsed;
    }
    parsed.subcommand = arguments[1];
    for (auto index = size_t {2}; index < arguments.size(); ++index) {
        const std::string& argument = arguments[index];
        const auto value = [&]() -> std::optional<std::string> {
            if (index + 1 >= arguments.size()) {
                parsed.error = argument + " needs a value.";
                return std::nullopt;
            }
            return arguments[++index];
        };
        if (argument == "--dry-run") {
            parsed.dry_run = true;
        } else if (argument == "--client") {
            if (const std::optional<std::string> name = value(); name.has_value()) {
                parsed.client = parse_client_kind(*name);
                if (!parsed.client.has_value()) {
                    parsed.error = "Unknown client '" + *name + "'. Use claude-code, claude-desktop or codex.";
                }
            }
        } else if (argument == "--scope") {
            if (const std::optional<std::string> scope = value(); scope.has_value() && *scope != "user") {
                parsed.error = "Only --scope user is offered. VidChopper is a per-user tool with a machine-specific "
                               "path, so it is not written into a project file that a repository would share.";
            }
        } else if (argument == "--search") {
            if (const std::optional<std::string> folder = value(); folder.has_value()) {
                parsed.search_roots.push_back(path_from_utf8(*folder));
            }
        } else if (argument == "--root") {
            if (const std::optional<std::string> folder = value(); folder.has_value()) {
                parsed.root = path_from_utf8(*folder);
            }
        } else if (argument == "--gui" || argument == "--cli" || argument == "--mcp" || argument == "--skill") {
            if (const std::optional<std::string> relative = value(); relative.has_value()) {
                if (argument == "--gui") {
                    parsed.gui = *relative;
                } else if (argument == "--cli") {
                    parsed.cli = *relative;
                } else if (argument == "--mcp") {
                    parsed.mcp = *relative;
                } else {
                    parsed.skills.push_back(*relative);
                }
            }
        } else {
            parsed.error = "Unknown option: " + argument;
        }
        if (!parsed.error.empty()) {
            return parsed;
        }
    }
    if (parsed.subcommand != "status" && parsed.subcommand != "register" && parsed.subcommand != "unregister"
        && parsed.subcommand != "manifest") {
        parsed.error = "Unknown subcommand '" + parsed.subcommand + "'.";
    } else if ((parsed.subcommand == "register" || parsed.subcommand == "unregister") && !parsed.client.has_value()) {
        parsed.error = parsed.subcommand + " needs --client claude-code, claude-desktop or codex.";
    } else if (parsed.subcommand == "manifest" && parsed.root.empty()) {
        parsed.error = "manifest needs --root <package folder>.";
    }
    return parsed;
}

[[nodiscard]] auto component_json(const ComponentReport& component) -> Json {
    auto json = Json::object();
    json["found"] = component.found;
    if (component.found) {
        json["path"] = path_to_utf8(component.path);
        json["resolved_path"] = path_to_utf8(component.resolved_path);
        if (!component.version.empty()) {
            json["version"] = component.version;
        }
    }
    if (!component.problem.empty()) {
        json["problem"] = component.problem;
    }
    return json;
}

[[nodiscard]] auto integrity_name(const IntegrityState state) -> std::string {
    if (state == IntegrityState::Verified) {
        return "verified";
    }
    return state == IntegrityState::Failed ? "failed" : "not_verified";
}

[[nodiscard]] auto candidate_json(const InstallCandidate& candidate) -> Json {
    auto json = Json::object();
    json["root"] = path_to_utf8(candidate.root);
    json["found_by"] = candidate.source;
    json["usable"] = candidate.usable;
    json["version"] = candidate.version;
    json["manifest"] = candidate.has_manifest;
    json["integrity"] = integrity_name(candidate.integrity);
    json["mcp"] = component_json(candidate.mcp);
    json["cli"] = component_json(candidate.cli);
    json["gui"] = component_json(candidate.gui);
    json["problems"] = candidate.problems;
    return json;
}

[[nodiscard]] auto tool_json(const ToolResolution& tool) -> Json {
    auto json = Json::object();
    json["status"] = tool.ok() ? "ready" : "unavailable";
    if (tool.ok()) {
        json["path"] = path_to_utf8(tool.selected_path);
        json["version"] = format_tool_version(tool.version);
    } else {
        json["reason"] = tool.failure_reason;
    }
    return json;
}

[[nodiscard]] auto entry_json(const ServerEntry& entry) -> Json {
    return Json {{"command", entry.command}, {"args", entry.args}};
}

[[nodiscard]] auto client_json(const ClientStatus& client) -> Json {
    auto json = Json::object();
    json["name"] = std::string {client_kind_name(client.kind)};
    json["installed"] = client.installed;
    json["version"] = client.version;
    json["route"] = std::string {client_route_name(client.route)};
    if (!client.command_path.empty()) {
        json["command_path"] = path_to_utf8(client.command_path);
    }
    json["config_path"] = path_to_utf8(client.config_path);
    json["scope"] = "user";
    json["entry"] = std::string {entry_relation_name(client.relation)};
    if (client.existing.has_value()) {
        json["existing"] = entry_json(*client.existing);
    }
    if (!client.problem.empty()) {
        json["problem"] = client.problem;
    }
    json["restart"] = client.restart_message;
    return json;
}

[[nodiscard]] auto envelope(const bool ok, Json data, std::vector<std::string> warnings = {}) -> Json {
    auto json = Json::object();
    json["ok"] = ok;
    json["data"] = std::move(data);
    json["warnings"] = std::move(warnings);
    return json;
}

[[nodiscard]] auto failure_envelope(const std::string& code,
    const std::string& message,
    const std::string& next_step,
    Json details = Json::object()) -> Json {
    auto error = Json::object();
    error["code"] = code;
    error["message"] = message;
    error["next_step"] = next_step;
    error["details"] = std::move(details);
    auto json = Json::object();
    json["ok"] = false;
    json["error"] = std::move(error);
    json["warnings"] = Json::array();
    return json;
}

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

[[nodiscard]] auto discover(const AgentCommandContext& context, const ParsedArguments& parsed) -> DiscoveryReport {
    auto environment = context.discovery;
    environment.search_roots.insert(
        environment.search_roots.end(), parsed.search_roots.begin(), parsed.search_roots.end());
    environment.registered_commands = registered_commands(context.clients);
    return discover_installation(environment);
}

[[nodiscard]] auto stable_path(const ComponentReport& component) -> Path {
    auto error = std::error_code {};
    return std::filesystem::is_symlink(component.path, error) ? component.resolved_path : component.path;
}

[[nodiscard]] auto status_command(
    const AgentCommandContext& context, const ParsedArguments& parsed) -> std::pair<Json, AgentExitCode> {
    const DiscoveryReport report = discover(context, parsed);
    auto data = Json::object();
    data["product"] = Json {{"name", "VidChopper"}, {"running_version", VIDCHOPPER_DISPLAY_VERSION}};
    data["platform"] = Json {{"os", current_os_name()}, {"architecture", current_architecture_name()}};

    auto installation = Json::object();
    installation["found"] = report.selected.has_value();
    auto wanted = std::optional<ServerEntry> {};
    if (report.selected.has_value()) {
        const InstallCandidate& chosen = report.candidates[*report.selected];
        installation["selected"] = candidate_json(chosen);
        wanted = ServerEntry {.command = path_to_utf8(stable_path(chosen.mcp)), .args = {}};
    }
    auto others = Json::array();
    for (auto index = size_t {0}; index < report.candidates.size(); ++index) {
        if (!report.selected.has_value() || index != *report.selected) {
            others.push_back(candidate_json(report.candidates[index]));
        }
    }
    installation["others"] = std::move(others);
    auto searched = Json::array();
    for (const Path& folder : report.searched) {
        searched.push_back(path_to_utf8(folder));
    }
    installation["searched"] = std::move(searched);
    if (!report.next_step.empty()) {
        installation["next_step"] = report.next_step;
    }
    data["installation"] = std::move(installation);

    auto media = Json::object();
    media["ready"] = report.media_tools.ok();
    media["supported_versions"] = "6.1 through 9.x";
    media["ffmpeg"] = tool_json(report.media_tools.ffmpeg);
    media["ffprobe"] = tool_json(report.media_tools.ffprobe);
    data["media_tools"] = std::move(media);

    auto clients = Json::array();
    auto next_steps = std::vector<std::string> {};
    for (const ClientKind kind : all_client_kinds()) {
        const ClientStatus status = inspect_client(kind, context.clients, wanted);
        clients.push_back(client_json(status));
        if (status.installed && status.relation == EntryRelation::Absent && status.problem.empty()) {
            next_steps.push_back("VidChopperCLI agent register --client " + std::string {client_kind_name(kind)});
        }
    }
    data["clients"] = std::move(clients);

    if (!report.selected.has_value()) {
        data["next_step"] = report.next_step;
    } else if (!report.media_tools.ok()) {
        data["next_step"] = "FFmpeg and ffprobe 6.1 through 9.x are not installed (VidChopper never downloads them). "
            + report.media_tools.failure_reason;
    } else if (!next_steps.empty()) {
        data["next_step"] = "To connect an agent, run one of: " + [&next_steps]() -> std::string {
            auto text = std::string {};
            for (const std::string& step : next_steps) {
                text += (text.empty() ? "" : "; ") + step;
            }
            return text;
        }();
    } else {
        data["next_step"] =
            "Nothing to do: no installed client needs registering, or VidChopper is already registered.";
    }
    return {envelope(true, std::move(data)), AgentExitCode::Success};
}

[[nodiscard]] auto verification_json(const std::optional<HandshakeResult>& handshake) -> Json {
    auto json = Json::object();
    if (!handshake.has_value()) {
        return json;
    }
    json["ok"] = handshake->ok;
    json["server"] = handshake->server_name;
    json["version"] = handshake->server_version;
    json["protocol_version"] = handshake->protocol_version;
    json["tools"] = handshake->tools;
    if (!handshake->error.empty()) {
        json["error"] = handshake->error;
    }
    return json;
}

[[nodiscard]] auto exit_code_for(const RegistrationResult& result) -> AgentExitCode {
    if (result.ok) {
        return AgentExitCode::Success;
    }
    static const auto broken = std::set<std::string> {"SERVER_UNVERIFIED",
        "CLIENT_COMMAND_FAILED",
        "WRITE_FAILED",
        "VERIFY_FAILED",
        "OTHER_ENTRIES_CHANGED",
        "CONFIG_CHANGED",
        "BACKUP_FAILED"};
    return broken.contains(result.error_code) ? AgentExitCode::Failed : AgentExitCode::NotDone;
}

[[nodiscard]] auto registration_command(const AgentCommandContext& context,
    const ParsedArguments& parsed,
    const bool registering) -> std::pair<Json, AgentExitCode> {
    const DiscoveryReport report = discover(context, parsed);
    auto request = RegistrationRequest {.client = *parsed.client, .dry_run = parsed.dry_run};
    auto install = Json::object();
    if (report.selected.has_value()) {
        const InstallCandidate& chosen = report.candidates[*report.selected];
        request.executable = stable_path(chosen.mcp);
        request.descriptor = chosen.descriptor;
        install = Json {{"root", path_to_utf8(chosen.root)},
            {"version", chosen.version},
            {"integrity", integrity_name(chosen.integrity)},
            {"mcp_path", path_to_utf8(request.executable)}};
    } else if (registering) {
        return {failure_envelope("INSTALL_NOT_FOUND", "No usable VidChopper MCP server was found.", report.next_step),
            AgentExitCode::NotDone};
    }
    const RegistrationResult result =
        registering ? register_client(context.clients, request) : unregister_client(context.clients, request);

    auto warnings = result.warnings;
    if (!result.ok) {
        auto details = Json::object();
        details["outcome"] = std::string {registration_outcome_name(result.outcome)};
        details["client"] = client_json(result.client);
        if (!result.command_line.empty()) {
            details["command_line"] = result.command_line;
        }
        if (result.handshake.has_value()) {
            details["verification"] = verification_json(result.handshake);
        }
        auto json = failure_envelope(result.error_code, result.message, result.next_step, std::move(details));
        return {std::move(json), exit_code_for(result)};
    }
    auto data = Json::object();
    data["outcome"] = std::string {registration_outcome_name(result.outcome)};
    data["message"] = result.message;
    data["client"] = client_json(result.client);
    data["scope"] = "user";
    data["server_name"] = std::string {server_entry_name};
    if (registering) {
        data["entry"] = entry_json(result.entry);
        data["installation"] = std::move(install);
    }
    if (!result.command_line.empty()) {
        data["command_line"] = result.command_line;
    }
    if (!result.diff.empty()) {
        data["diff"] = result.diff;
    }
    if (!result.backup_path.empty()) {
        data["backup_path"] = path_to_utf8(result.backup_path);
    }
    data["restart_required"] = result.restart_required;
    if (!result.next_step.empty()) {
        data["next_step"] = result.next_step;
    }
    if (result.handshake.has_value()) {
        data["verification"] = verification_json(result.handshake);
    }
    return {envelope(true, std::move(data), std::move(warnings)), AgentExitCode::Success};
}

[[nodiscard]] auto manifest_command(
    const AgentCommandContext& context, const ParsedArguments& parsed) -> std::pair<Json, AgentExitCode> {
    const ManifestBuild build = build_install_manifest(ManifestInputs {.package_root = parsed.root,
                                                           .gui = parsed.gui,
                                                           .cli = parsed.cli,
                                                           .mcp = parsed.mcp,
                                                           .skills = parsed.skills},
        context.discovery.executor);
    if (!build.manifest.has_value()) {
        return {failure_envelope("MANIFEST_INVALID", build.error, "Check the --root folder and the relative paths."),
            AgentExitCode::NotDone};
    }
    return {install_manifest_json(*build.manifest), AgentExitCode::Success};
}

} // namespace

auto is_agent_command(const std::vector<std::string>& arguments) -> bool {
    return !arguments.empty() && arguments.front() == group_name;
}

auto agent_usage() -> std::string {
    return "Usage:\n"
           "  agent status [--search <folder>]...\n"
           "      Report the VidChopper install, FFmpeg and each agent client as JSON. Changes nothing.\n"
           "  agent register --client <claude-code|claude-desktop|codex> [--dry-run] [--search <folder>]...\n"
           "      Add the vidchopper MCP server to that client for the current user, after checking that the\n"
           "      server starts. Never replaces or edits another entry. --dry-run shows the exact change.\n"
           "  agent unregister --client <claude-code|claude-desktop|codex> [--dry-run]\n"
           "      Remove the vidchopper entry, only if it is VidChopper's.\n"
           "  agent manifest --root <folder> [--mcp <path>] [--cli <path>] [--gui <path>] [--skill <path>]...\n"
           "      Print vidchopper-install.json for a package folder (paths are relative to --root).\n";
}

auto run_agent_command(const std::vector<std::string>& arguments, const AgentCommandContext& context) -> AgentExitCode {
    const ParsedArguments parsed = parse_arguments(arguments);
    if (!parsed.error.empty()) {
        context.output << failure_envelope("INVALID_ARGUMENT", parsed.error, "See the usage on standard error.").dump(2)
                       << "\n";
        context.error_output << agent_usage();
        return AgentExitCode::NotDone;
    }
    auto outcome = std::pair<Json, AgentExitCode> {};
    if (parsed.subcommand == "status") {
        outcome = status_command(context, parsed);
    } else if (parsed.subcommand == "manifest") {
        outcome = manifest_command(context, parsed);
    } else {
        outcome = registration_command(context, parsed, parsed.subcommand == "register");
    }
    context.output << outcome.first.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
    return outcome.second;
}

} // namespace vidchopper
