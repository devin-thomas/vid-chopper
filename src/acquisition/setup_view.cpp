#include "acquisition/setup_view.hpp"

#include "core/path_utils.hpp"
#include "services/tool_discovery.hpp"

#include <format>

namespace vidchopper {

namespace {

constexpr auto server_check_failed_code = std::string_view {"SERVER_UNVERIFIED"};

auto media_tools_view(const ToolDiscoveryResult& tools, ServerView& view) -> void {
    if (tools.ok()) {
        view.media_status = "Found";
        view.media_detail = std::format("FFmpeg {} and ffprobe {} found.",
            format_tool_version(tools.ffmpeg.version),
            format_tool_version(tools.ffprobe.version));
        return;
    }
    view.media_status = "Not found";
    view.media_detail =
        "FFmpeg and ffprobe not found. Exports need both, version 6.1 through 9.x; registering does not. "
        + tools.failure_reason;
}

[[nodiscard]] auto server_view(const AgentSetupStatus& status, const SetupNotes& notes) -> ServerView {
    auto view = ServerView {};
    media_tools_view(status.discovery.media_tools, view);
    const InstallCandidate* chosen = selected_install(status);
    if (chosen == nullptr) {
        view.state = ServerState::NotFound;
        view.status = "Not found";
        view.detail = status.discovery.next_step;
        return view;
    }
    view.state = ServerState::Found;
    view.status = "Found";
    view.path = path_to_utf8(status.wanted.has_value() ? path_from_utf8(status.wanted->command) : chosen->mcp.path);
    view.version = chosen->version;
    view.integrity = chosen->integrity == IntegrityState::Verified
        ? "The files match vidchopper-install.json."
        : "No vidchopper-install.json was found beside it, so the server's own version and description are the only "
          "check.";
    if (notes.server_check.has_value()) {
        view.state = notes.server_check->ok ? ServerState::CheckPassed : ServerState::CheckFailed;
        view.status = notes.server_check->ok ? "Found, server check passed" : "Found, server check failed";
        view.detail = describe_server_check(*notes.server_check);
    } else {
        view.detail = "Use Check server to start it the way an agent would.";
    }
    return view;
}

auto set_action(ClientView& view, const SetupAction action, const bool server_usable) -> void {
    view.action = action;
    if (action == SetupAction::None) {
        return;
    }
    view.action_label = action == SetupAction::Register ? "Register" : "Remove entry";
    view.action_enabled = action == SetupAction::Remove || server_usable;
    if (!view.action_enabled) {
        view.action_blocked_reason = "Registering needs the VidChopper MCP server, which was not found. See the server "
                                     "section above.";
    }
}

[[nodiscard]] auto command_text(const ClientStatus& client) -> std::string {
    return client.existing.has_value() ? client.existing->command : std::string {};
}

auto client_state_text(ClientView& view, const ClientStatus& client, const ClientNote& note) -> void {
    const std::string name = view.name;
    if (!client.supported_here) {
        view.state = SetupClientState::Unsupported;
        view.status = "Not available here";
        view.detail = name + " does not run on this operating system.";
        return;
    }
    if (!client.installed) {
        view.state = SetupClientState::ClientMissing;
        view.status = "Not installed";
        view.detail = name + " was not found on this computer. " + client_install_hint(client.kind);
        return;
    }
    if (!client.problem.empty()) {
        view.state = SetupClientState::ConfigProblem;
        view.status = "Needs attention";
        view.detail = client.problem + " Nothing is changed until that is fixed.";
        return;
    }
    if (client.relation == EntryRelation::Identical) {
        view.state = note.restart_needed ? SetupClientState::RestartNeeded : SetupClientState::Registered;
        view.status = note.restart_needed ? "Registered, restart needed" : "Registered";
        view.detail = note.restart_needed
            ? client.restart_message
            : "The vidchopper entry runs this install. Whether " + name + " has loaded it is up to " + name + ".";
        return;
    }
    if (client.relation == EntryRelation::VidChopperOther) {
        view.state = SetupClientState::ConflictOtherInstall;
        view.status = "Registered at another path";
        view.detail = "The vidchopper entry runs " + command_text(client) + ", not this install. It was left as it is. "
            + "Remove entry deletes only that entry, and then this install can be registered.";
        return;
    }
    if (client.relation == EntryRelation::Foreign) {
        view.state = SetupClientState::ConflictOtherServer;
        view.status = "Name already in use";
        view.detail = "A different server is registered as vidchopper (" + command_text(client)
            + "). VidChopper never replaces an entry it did not add. Remove or rename that entry in " + name
            + ", then refresh.";
        return;
    }
    if (note.server_check_failed) {
        view.state = SetupClientState::ServerCheckFailed;
        view.status = "Server check failed";
        view.detail = note.failure_message + " Nothing was registered.";
        return;
    }
    view.state = SetupClientState::NotRegistered;
    view.status = "Not registered";
    view.detail = "Registering adds one entry named vidchopper for the current user and changes nothing else. "
                  "Preview change shows exactly what is written.";
}

} // namespace

auto client_display_name(const ClientKind kind) -> std::string {
    if (kind == ClientKind::ClaudeDesktop) {
        return "Claude Desktop";
    }
    return kind == ClientKind::Codex ? "Codex" : "Claude Code";
}

auto describe_server_check(const HandshakeResult& result) -> std::string {
    if (!result.ok) {
        return "The server did not pass the check: " + result.error;
    }
    return std::format("The server started, identified itself as {} {} and listed {} tools.",
        result.server_name,
        result.server_version,
        result.tools.size());
}

auto describe_setup(const AgentSetupStatus& status, const SetupNotes& notes) -> SetupView {
    auto view = SetupView {.server = server_view(status, notes)};
    const bool server_usable = status.wanted.has_value();
    for (const ClientStatus& client : status.clients) {
        auto row = ClientView {.kind = client.kind, .name = client_display_name(client.kind)};
        const auto found = notes.clients.find(client.kind);
        client_state_text(row, client, found == notes.clients.end() ? ClientNote {} : found->second);
        row.client_version = client.version;
        row.config_path = path_to_utf8(client.config_path);
        row.restart_guidance = client.restart_message;
        if (status.wanted.has_value()) {
            row.manual_configuration = manual_configuration(client.kind, *status.wanted, status.platform);
        }
        const bool installed = client.installed && client.supported_here && client.problem.empty();
        if (installed && (client.relation == EntryRelation::Absent)) {
            set_action(row, SetupAction::Register, server_usable);
        } else if (installed
            && (client.relation == EntryRelation::Identical || client.relation == EntryRelation::VidChopperOther)) {
            set_action(row, SetupAction::Remove, server_usable);
        }
        view.clients.push_back(std::move(row));
    }
    return view;
}

auto describe_registration(const RegistrationResult& result, const ClientKind client) -> ResultView {
    const std::string name = client_display_name(client);
    auto view = ResultView {.ok = result.ok};
    if (!result.command_line.empty()) {
        auto line = std::string {};
        for (const std::string& argument : result.command_line) {
            line += (line.empty() ? "" : " ") + argument;
        }
        view.preview = line;
    } else {
        view.preview = result.diff;
    }
    view.detail = result.next_step;
    if (result.outcome == RegistrationOutcome::WouldRegister) {
        view.headline = "Preview: register with " + name + ". Nothing has been changed.";
    } else if (result.outcome == RegistrationOutcome::WouldRemove) {
        view.headline = "Preview: remove the vidchopper entry from " + name + ". Nothing has been changed.";
    } else if (result.outcome == RegistrationOutcome::Registered) {
        view.headline = "Registered with " + name + ".";
        view.changed = true;
        view.restart_needed = true;
    } else if (result.outcome == RegistrationOutcome::Removed) {
        view.headline = "Removed the vidchopper entry from " + name + ".";
        view.changed = true;
        view.restart_needed = true;
    } else if (result.ok) {
        view.headline = result.message;
    } else {
        view.headline = result.message;
        view.server_check_failed = result.error_code == server_check_failed_code;
    }
    if (result.restart_required && view.detail.empty()) {
        view.detail = result.client.restart_message;
    }
    if (!result.backup_path.empty()) {
        view.detail += (view.detail.empty() ? "" : " ") + std::string {"A copy of the previous file is at "}
            + path_to_utf8(result.backup_path) + ".";
    }
    return view;
}

} // namespace vidchopper
