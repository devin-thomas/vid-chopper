#pragma once

#include "acquisition/agent_setup.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace vidchopper {

// What the desktop app's MCP setup screen says, worked out from the same facts
// the headless `agent` command reports (AgentSetupStatus) and the registration
// results (RegistrationResult). The screen only draws these values, so every
// distinction below is testable without a window.
//
// Nothing here says "connected". A written entry is "Registered", and a server
// that starts and lists its tools is "passed the server check": whether a
// client has loaded the server is that client's own state, which VidChopper
// cannot see.

enum class SetupClientState : u8 {
    ClientMissing = 0,
    Unsupported = 1,
    // The client's configuration cannot be read or edited safely.
    ConfigProblem = 2,
    NotRegistered = 3,
    Registered = 4,
    // Registered or removed during this session: the client reads its servers
    // when it starts.
    RestartNeeded = 5,
    // A VidChopper entry that runs a different install.
    ConflictOtherInstall = 6,
    // Another server already uses the name.
    ConflictOtherServer = 7,
    // The last attempt did not register because the server failed its check.
    ServerCheckFailed = 8,
};

enum class SetupAction : u8 {
    None = 0,
    Register = 1,
    Remove = 2,
};

enum class ServerState : u8 {
    NotFound = 0,
    Found = 1,
    CheckPassed = 2,
    CheckFailed = 3,
};

// What happened in this session that the files on disk cannot show.
struct ClientNote {
    // The entry was added or removed here, so the client has to be restarted to
    // notice.
    bool restart_needed {false};
    // The last registration attempt stopped at the server check.
    bool server_check_failed {false};
    std::string failure_message;
};

struct SetupNotes {
    std::map<ClientKind, ClientNote> clients;
    // The last explicit server check, when one ran.
    std::optional<HandshakeResult> server_check;
};

struct ServerView {
    ServerState state {ServerState::NotFound};
    std::string status;
    std::string detail;
    std::string path;
    std::string version;
    std::string integrity;
    std::string media_status;
    std::string media_detail;
};

struct ClientView {
    ClientKind kind {ClientKind::ClaudeCode};
    std::string name;
    SetupClientState state {SetupClientState::ClientMissing};
    std::string status;
    std::string detail;
    std::string client_version;
    std::string config_path;
    std::string restart_guidance;
    // What the apply button does for this state, and why it cannot when it is
    // blocked.
    SetupAction action {SetupAction::None};
    std::string action_label;
    bool action_enabled {false};
    std::string action_blocked_reason;
    // The text to copy to register by hand.
    std::string manual_configuration;
};

struct SetupView {
    ServerView server;
    std::vector<ClientView> clients;
};

[[nodiscard]] auto client_display_name(ClientKind kind) -> std::string;
[[nodiscard]] auto describe_setup(const AgentSetupStatus& status, const SetupNotes& notes) -> SetupView;

// The outcome of one register or unregister call (a dry run or the real thing),
// in words for the screen.
struct ResultView {
    bool ok {false};
    // The change was made, not only previewed.
    bool changed {false};
    bool restart_needed {false};
    bool server_check_failed {false};
    std::string headline;
    std::string detail;
    // Why the server failed its check, when that is what stopped the change.
    std::string server_error;
    // Where the copy of the previous configuration file was written, when one
    // was.
    std::string backup_path;
    // The exact command or diff, or nothing.
    std::string preview;
};

[[nodiscard]] auto describe_registration(const RegistrationResult& result, ClientKind client) -> ResultView;
[[nodiscard]] auto describe_server_check(const HandshakeResult& result) -> std::string;

} // namespace vidchopper
