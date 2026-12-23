#include "acquisition/setup_view.hpp"

#include "core/path_utils.hpp"
#include "services/tool_discovery.hpp"

#include <format>
#include <string>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto server_check_failed_code = std::string_view {"SERVER_UNVERIFIED"};
constexpr auto releases_url = std::string_view {"https://github.com/devin-thomas/vid-chopper/releases"};

[[nodiscard]] auto install_steps(const ConfigPlatform platform) -> std::string {
    switch (platform) {
    case ConfigPlatform::MacOS:
        return std::format("Install VidChopper from {} (drag VidChopper.app to "
                           "Applications), then choose Refresh.",
            releases_url);
    case ConfigPlatform::Windows:
        return std::format("Extract the VidChopper ZIP from {} into Downloads, "
                           "Desktop or Documents, then choose "
                           "Refresh.",
            releases_url);
    case ConfigPlatform::Linux:
        return std::format("Install the VidChopper .deb package from {}, or extract the Linux "
                           "command-line archive and run its install.sh, then choose Refresh.",
            releases_url);
    }
    return {};
}

// Why no install can be used, in the screen's own terms: the headless command's
// wording names its --search flag.
auto missing_server_view(const AgentSetupStatus& status, ServerView& view) -> void {
    view.state = ServerState::NotFound;
    if (status.discovery.candidates.empty()) {
        view.status = "Not found";
        view.detail = install_steps(status.platform);
        return;
    }
    const InstallCandidate& first = status.discovery.candidates.front();
    view.status = "Cannot be used";
    if (first.problems.empty()) {
        view.detail = "The VidChopper install has no MCP server. Install "
                      "VidChopper 1.4.0 or newer, then choose "
                      "Refresh.";
        return;
    }
    view.detail = std::format("The VidChopper install at {} cannot be used: {} "
                              "Reinstall VidChopper from {}, then "
                              "choose Refresh.",
        path_to_utf8(first.root),
        first.problems.front(),
        releases_url);
}

auto media_tools_view(const ToolDiscoveryResult& tools, ServerView& view) -> void {
    if (tools.ok()) {
        view.media_status = "Found";
        view.media_detail = std::format("FFmpeg {} and ffprobe {} found.",
            format_tool_version(tools.ffmpeg.version),
            format_tool_version(tools.ffprobe.version));
        return;
    }
    view.media_status = "Not found";
    view.media_detail = "FFmpeg and ffprobe not found. Exports need both, "
                        "version 6.1 through 9.x; registering does not. "
        + tools.failure_reason;
}

[[nodiscard]] auto server_view(const AgentSetupStatus& status, const SetupNotes& notes) -> ServerView {
    auto view = ServerView {};
    media_tools_view(status.discovery.media_tools, view);
    const InstallCandidate* chosen = selected_install(status);
    if (chosen == nullptr) {
        missing_server_view(status, view);
        return view;
    }
    view.state = ServerState::Found;
    view.path = path_to_utf8(status.wanted.has_value() ? path_from_utf8(status.wanted->command) : chosen->mcp.path);
    view.version = chosen->version;
    // A missing install record is normal and says nothing; only files that
    // contradict the record are reported.
    if (chosen->integrity == IntegrityState::Failed) {
        view.integrity = std::format("The installed files do not match the install "
                                     "record. Reinstall VidChopper from "
                                     "{}, then choose Refresh.",
            releases_url);
    }
    if (notes.server_check.has_value()) {
        view.state = notes.server_check->ok ? ServerState::CheckPassed : ServerState::CheckFailed;
        view.status = notes.server_check->ok ? "Server check passed" : "Server check failed";
        view.detail = describe_server_check(*notes.server_check);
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
        view.action_blocked_reason = "Registering needs the VidChopper MCP server, which was not found.";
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
        view.detail = client_install_hint(client.kind);
        return;
    }
    if (!client.problem.empty()) {
        view.state = SetupClientState::ConfigProblem;
        view.status = "Needs attention";
        view.detail = client.problem + " Nothing is changed until that is fixed.";
        return;
    }
    if (note.restart_needed && client.relation == EntryRelation::Absent) {
        // The entry was removed in this session.
        view.state = SetupClientState::RestartNeeded;
        view.status = "Entry removed, restart needed";
        view.detail = client.restart_message;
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
        view.detail = "The vidchopper entry runs " + command_text(client) + ", not this install. Remove the entry to "
            + "register this one.";
        return;
    }
    if (client.relation == EntryRelation::Foreign) {
        view.state = SetupClientState::ConflictOtherServer;
        view.status = "Name already in use";
        view.detail = "A different server is registered as vidchopper (" + command_text(client)
            + "). VidChopper never replaces an entry it did not add. "
              "Remove or rename that entry in "
            + name + ", then choose Refresh.";
        return;
    }
    if (note.server_check_failed) {
        view.state = SetupClientState::ServerCheckFailed;
        view.status = "Server check failed";
        view.detail = "Nothing was registered.";
        return;
    }
    view.state = SetupClientState::NotRegistered;
    view.status = "Not registered";
    view.detail = "Registering adds one entry named vidchopper for the current "
                  "user and changes nothing else.";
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
        return result.error;
    }
    return std::format("The server started, identified itself as {} {} and listed {} tools.",
        result.server_name,
        result.server_version,
        result.tools.size());
}

namespace {

// The command line and agent messages put commands between backticks for the terminal; a window shows the
// characters as they are, so they are left out of what the window says.
[[nodiscard]] auto without_backticks(std::string text) -> std::string {
    std::erase(text, '`');
    return text;
}

} // namespace

auto describe_setup(const AgentSetupStatus& status, const SetupNotes& notes) -> SetupView {
    auto view = SetupView {.server = server_view(status, notes)};
    const bool server_usable = status.wanted.has_value();
    for (const ClientStatus& client : status.clients) {
        auto row = ClientView {.kind = client.kind, .name = client_display_name(client.kind)};
        const auto found = notes.clients.find(client.kind);
        client_state_text(row, client, found == notes.clients.end() ? ClientNote {} : found->second);
        row.client_version = client.version;
        row.config_path = path_to_utf8(client.config_path);
        row.restart_guidance = without_backticks(client.restart_message);
        row.detail = without_backticks(std::move(row.detail));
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
        view.detail.clear(); // The restart steps are shown once, with the client's status.
        view.changed = true;
        view.restart_needed = true;
    } else if (result.outcome == RegistrationOutcome::Removed) {
        view.headline = "Removed the vidchopper entry from " + name + ".";
        view.detail.clear();
        view.changed = true;
        view.restart_needed = true;
    } else if (result.ok) {
        view.headline = result.message;
    } else if (result.error_code == server_check_failed_code) {
        view.headline = "The server failed its check, so nothing was registered.";
        view.detail = "Reinstall VidChopper, then register again.";
        view.server_error = result.handshake.has_value() ? result.handshake->error : std::string {};
        view.server_check_failed = true;
    } else {
        view.headline = result.message;
    }
    if (!result.backup_path.empty()) {
        view.backup_path = path_to_utf8(result.backup_path);
    }
    return view;
}

} // namespace vidchopper
