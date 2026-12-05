#pragma once

#include "core/types.hpp"
#include "services/process_runner.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

// The installed product manifest, `vidchopper-install.json`, shipped inside each package (SPEC section 7,
// "Installation discovery"). It says which executables the package holds and the SHA-256 of each, with every
// path relative to the manifest's package root. Discovery reads it, checks every path stays inside the package
// and every hash matches, and still asks each executable for its own version.

inline constexpr auto install_manifest_file_name = std::string_view {"vidchopper-install.json"};
inline constexpr auto install_manifest_version = 1;

[[nodiscard]] auto current_os_name() -> std::string;
[[nodiscard]] auto current_architecture_name() -> std::string;

struct ManifestComponent {
    // Relative to the package root, with '/' separators.
    std::string path;
    std::string sha256;

    [[nodiscard]] auto operator==(const ManifestComponent&) const -> bool = default;
};

struct InstallManifest {
    i32 manifest_version {install_manifest_version};
    std::string product {"VidChopper"};
    std::string version;
    std::string os;
    std::string architecture;
    std::optional<ManifestComponent> gui;
    std::optional<ManifestComponent> cli;
    std::optional<ManifestComponent> mcp;
    // What the MCP server reports about itself in --describe.
    std::string transport {"stdio"};
    i32 tool_contract_version {0};
    std::vector<std::string> protocol_versions;
    // Skill directories, relative to the package root.
    std::vector<std::string> skills;
    std::string ffmpeg_requirement;

    [[nodiscard]] auto operator==(const InstallManifest&) const -> bool = default;
};

struct ManifestParse {
    std::optional<InstallManifest> manifest;
    std::string error;
};

[[nodiscard]] auto parse_install_manifest(std::string_view text) -> ManifestParse;
[[nodiscard]] auto install_manifest_json(const InstallManifest& manifest) -> nlohmann::ordered_json;

// Why a manifest path is not acceptable, or nothing when it is: it must be relative, use '/', and never leave
// the package through a ".." component.
[[nodiscard]] auto manifest_path_problem(std::string_view path) -> std::optional<std::string>;

// The directory every manifest path is relative to. For a manifest in an app bundle's Contents/Resources it is
// Contents (the bundle layout puts executables in Contents/MacOS); otherwise it is the manifest's own folder.
[[nodiscard]] auto manifest_package_root(const Path& manifest_path) -> Path;

struct VerifiedComponent {
    Path path;
    std::string sha256;
};

struct ManifestVerification {
    bool ok {false};
    Path package_root;
    std::optional<VerifiedComponent> gui;
    std::optional<VerifiedComponent> cli;
    std::optional<VerifiedComponent> mcp;
    std::vector<std::string> problems;
};

// Checks the manifest against the disk: each path stays inside the package after symbolic links are resolved,
// names a regular file, and has the recorded SHA-256.
[[nodiscard]] auto verify_install_manifest(
    const Path& manifest_path, const InstallManifest& manifest) -> ManifestVerification;

// What `VidChopperMCP --describe` says, as far as discovery and the manifest need it.
struct McpDescriptor {
    std::string name;
    std::string version;
    std::string transport;
    i32 tool_contract_version {0};
    std::vector<std::string> protocol_versions;
    std::vector<std::string> tool_names;
    std::string ffmpeg_requirement;
};

[[nodiscard]] auto parse_mcp_descriptor(std::string_view text) -> std::optional<McpDescriptor>;

// Inputs for generating a manifest from files on disk.
struct ManifestInputs {
    Path package_root;
    std::string gui;
    std::string cli;
    std::string mcp;
    std::vector<std::string> skills;
};

struct ManifestBuild {
    std::optional<InstallManifest> manifest;
    std::string error;
};

// Hashes the named files and asks the MCP executable to describe itself, so the manifest records what the
// binary reports, not what a script claims.
[[nodiscard]] auto build_install_manifest(
    const ManifestInputs& inputs, const ProcessExecutor& executor) -> ManifestBuild;

} // namespace vidchopper
