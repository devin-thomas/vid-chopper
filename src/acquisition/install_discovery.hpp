#pragma once

#include "acquisition/install_manifest.hpp"
#include "core/config_paths.hpp"
#include "core/types.hpp"
#include "services/process_runner.hpp"
#include "services/tool_discovery.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace vidchopper {

// Locating an installed VidChopper without being told where it is (SPEC section 7, "Installation discovery").
// Discovery only reads: it lists folders, hashes files named by a manifest and runs `--version` and
// `--describe` on the VidChopper executables. It never starts the desktop app and never changes the machine.

enum class IntegrityState : u8 {
    // A manifest listed the file and its SHA-256 matched.
    Verified = 0,
    // No manifest exists; the executable's own --version and --describe are the only evidence.
    NotVerified = 1,
    // A manifest exists and the file is missing from it, outside the package or does not match.
    Failed = 2,
};

struct ComponentReport {
    bool found {false};
    // The path as discovery met it and the path after symbolic links are followed.
    Path path;
    Path resolved_path;
    std::string version;
    // Why the component is unusable, empty when it is fine.
    std::string problem;
};

struct InstallCandidate {
    // The install folder, or the .app bundle on macOS.
    Path root;
    // Where it was looked for: running_executable, search_root, client_registration, path, standard_location or
    // package_search.
    std::string source;
    bool has_manifest {false};
    IntegrityState integrity {IntegrityState::NotVerified};
    std::vector<std::string> problems;
    ComponentReport mcp;
    ComponentReport cli;
    ComponentReport gui;
    std::optional<McpDescriptor> descriptor;
    // The one version every part agrees on, empty when they disagree or none could be read.
    std::string version;
    // The MCP server can be registered: found, described itself as vidchopper-mcp over stdio, and neither the
    // manifest nor the versions disagree.
    bool usable {false};
};

struct DiscoveryEnvironment {
    ConfigPlatform platform {current_config_environment().platform};
    std::optional<Path> home;
    std::optional<Path> local_app_data;
    std::optional<Path> program_files;
    std::vector<Path> path_directories;
    // Where an app bundle is dragged to on macOS: /Applications and ~/Applications.
    std::vector<Path> application_directories;
    // The executable that is running discovery; its own folder is looked at first.
    Path running_executable;
    // The folder a running AppImage is mounted on. It is gone when the app closes, so nothing in it can be registered.
    std::optional<Path> temporary_mount;
    // Folders the user named.
    std::vector<Path> search_roots;
    // Commands that client configurations already use for a vidchopper entry.
    std::vector<Path> registered_commands;
    // The PATH used to find FFmpeg; the process's own PATH when empty.
    std::optional<std::string> media_tool_path;
    ProcessExecutor executor {run_process};
    std::chrono::milliseconds probe_timeout {std::chrono::seconds {10}};
};

[[nodiscard]] auto current_discovery_environment(const Path& running_executable) -> DiscoveryEnvironment;

struct DiscoveryReport {
    std::vector<InstallCandidate> candidates;
    // Index of the candidate to use, or nothing.
    std::optional<size_t> selected;
    ToolDiscoveryResult media_tools;
    // Every folder that was looked at, for an agent that has to explain a miss.
    std::vector<Path> searched;
    // The precise next step when nothing usable was found.
    std::string next_step;
};

[[nodiscard]] auto discover_installation(const DiscoveryEnvironment& environment) -> DiscoveryReport;

// The desktop app that was installed together with this program, without starting anything. Looks beside the program
// first, then in the places the packages install to.
[[nodiscard]] auto find_desktop_app(const Path& running_executable) -> std::optional<Path>;

// File names of the executables, with the platform's extension, and the aliases the user-local installers create.
[[nodiscard]] auto mcp_executable_names(ConfigPlatform platform) -> std::vector<std::string>;
[[nodiscard]] auto cli_executable_names(ConfigPlatform platform) -> std::vector<std::string>;

} // namespace vidchopper
