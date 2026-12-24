#include "acquisition/install_discovery.hpp"

#include "core/path_utils.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <system_error>

namespace vidchopper {

namespace {

// The bounded search for a package extracted to an unknown folder (SPEC: "bounded search of known locations ...
// no full disk scan"). Two levels below each known folder reaches Downloads\VidChopper-1.4.0\VidChopper while
// the entry limit stops a large folder from turning the search into a scan.
constexpr auto search_depth = size_t {2};
constexpr auto search_entry_limit = size_t {5000};
constexpr auto manifest_size_limit = u64 {1024 * 1024};

[[nodiscard]] auto is_windows(const ConfigPlatform platform) -> bool {
    return platform == ConfigPlatform::Windows;
}

[[nodiscard]] auto with_extension(const std::string& stem, const ConfigPlatform platform) -> std::string {
    return is_windows(platform) ? stem + ".exe" : stem;
}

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

[[nodiscard]] auto is_inside(const Path& path, const Path& directory) -> bool {
    const Path inner = canonical_or(path);
    const Path outer = canonical_or(directory);
    return std::ranges::mismatch(outer, inner).in1 == outer.end();
}

[[nodiscard]] auto find_executable(
    const Path& directory, const std::vector<std::string>& names) -> std::optional<Path> {
    for (const std::string& name : names) {
        const Path candidate = directory / path_from_utf8(name);
        if (is_regular(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

[[nodiscard]] auto is_bundle(const Path& path) -> bool {
    return path.extension() == ".app";
}

// The .app that holds an executable in Contents/MacOS, or the executable's own folder.
[[nodiscard]] auto install_root_of(const Path& executable) -> Path {
    const Path folder = executable.parent_path();
    if (folder.filename() == "MacOS" && folder.parent_path().filename() == "Contents"
        && is_bundle(folder.parent_path().parent_path())) {
        return folder.parent_path().parent_path();
    }
    return folder;
}

[[nodiscard]] auto read_small_file(const Path& path) -> std::optional<std::string> {
    auto error = std::error_code {};
    if (!is_regular(path) || std::filesystem::file_size(path, error) > manifest_size_limit) {
        return std::nullopt;
    }
    auto stream = std::ifstream {path, std::ios::binary};
    if (!stream) {
        return std::nullopt;
    }
    return std::string {std::istreambuf_iterator<char> {stream}, std::istreambuf_iterator<char> {}};
}

[[nodiscard]] auto trimmed(std::string text) -> std::string {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.pop_back();
    }
    return text;
}

// `VidChopperMCP 1.4.0` or `VidChopperCLI 1.4.0`: the product name and the version.
[[nodiscard]] auto probe_version(const DiscoveryEnvironment& environment,
    const Path& executable,
    const std::string_view expected_name,
    std::string& problem) -> std::string {
    const ProcessResult result = environment.executor(ProcessRequest {.executable = executable,
        .arguments = {"--version"},
        .timeout = environment.probe_timeout,
        .stdout_limit_bytes = 4096});
    if (!result.ok()) {
        problem = std::format(
            "{} --version did not run: {}", path_to_utf8(executable.filename()), process_failure_reason(result));
        return {};
    }
    const std::string line = trimmed(result.standard_output.substr(0, result.standard_output.find('\n')));
    const std::string prefix = std::string {expected_name} + " ";
    if (!line.starts_with(prefix) || line.size() == prefix.size()) {
        problem = std::format(
            "{} --version did not print '{} <version>'.", path_to_utf8(executable.filename()), expected_name);
        return {};
    }
    return line.substr(prefix.size());
}

struct RootToInspect {
    Path root;
    std::string source;
};

auto fill_from_path(ComponentReport& component, const Path& path) -> void {
    component.found = true;
    component.path = path;
    component.resolved_path = canonical_or(path);
}

[[nodiscard]] auto inspect_root(
    const DiscoveryEnvironment& environment, const RootToInspect& request) -> std::optional<InstallCandidate> {
    const Path root = canonical_or(request.root);
    const bool bundle = is_bundle(root) && directory_exists(root);
    const Path executable_directory = bundle ? root / "Contents" / "MacOS" : root;
    const Path manifest_path = bundle ? root / "Contents" / "Resources" / path_from_utf8(install_manifest_file_name)
                                      : root / path_from_utf8(install_manifest_file_name);
    auto candidate = InstallCandidate {.root = root, .source = request.source};

    const std::optional<std::string> manifest_text = read_small_file(manifest_path);
    auto verification = std::optional<ManifestVerification> {};
    auto manifest = std::optional<InstallManifest> {};
    if (manifest_text.has_value()) {
        candidate.has_manifest = true;
        ManifestParse parsed = parse_install_manifest(*manifest_text);
        if (!parsed.manifest.has_value()) {
            candidate.integrity = IntegrityState::Failed;
            candidate.problems.push_back("vidchopper-install.json: " + parsed.error);
        } else {
            verification = verify_install_manifest(manifest_path, *parsed.manifest);
            manifest = std::move(parsed.manifest);
            candidate.integrity = verification->ok ? IntegrityState::Verified : IntegrityState::Failed;
            candidate.problems.insert(
                candidate.problems.end(), verification->problems.begin(), verification->problems.end());
        }
    }

    // With a valid manifest the verified paths are the components; without one the standard names decide.
    const bool trust_manifest = verification.has_value() && verification->ok;
    const std::optional<Path> mcp_path = trust_manifest && verification->mcp.has_value()
        ? std::optional<Path> {verification->mcp->path}
        : (trust_manifest ? std::nullopt
                          : find_executable(executable_directory, mcp_executable_names(environment.platform)));
    const std::optional<Path> cli_path = trust_manifest && verification->cli.has_value()
        ? std::optional<Path> {verification->cli->path}
        : (trust_manifest ? std::nullopt
                          : find_executable(executable_directory, cli_executable_names(environment.platform)));
    // The desktop app is listed by the manifest when it ships one; otherwise it is recognised by name.
    const std::optional<Path> gui_path = trust_manifest && verification->gui.has_value()
        ? std::optional<Path> {verification->gui->path}
        : find_executable(executable_directory, {with_extension("VidChopper", environment.platform)});
    if (!mcp_path.has_value() && !cli_path.has_value() && !gui_path.has_value() && !candidate.has_manifest) {
        return std::nullopt;
    }
    if (mcp_path.has_value()) {
        fill_from_path(candidate.mcp, *mcp_path);
    }
    if (cli_path.has_value()) {
        fill_from_path(candidate.cli, *cli_path);
    }
    if (gui_path.has_value()) {
        // The desktop app is never started to find its version.
        fill_from_path(candidate.gui, *gui_path);
    }

    auto versions = std::vector<std::string> {};
    if (manifest.has_value() && trust_manifest) {
        versions.push_back(manifest->version);
    }
    if (candidate.mcp.found && candidate.integrity != IntegrityState::Failed) {
        candidate.mcp.version =
            probe_version(environment, candidate.mcp.resolved_path, "VidChopperMCP", candidate.mcp.problem);
        if (!candidate.mcp.version.empty()) {
            versions.push_back(candidate.mcp.version);
            const ProcessResult described =
                environment.executor(ProcessRequest {.executable = candidate.mcp.resolved_path,
                    .arguments = {"--describe"},
                    .timeout = environment.probe_timeout,
                    .stdout_limit_bytes = 1024 * 1024});
            candidate.descriptor = described.ok() ? parse_mcp_descriptor(described.standard_output) : std::nullopt;
            if (!candidate.descriptor.has_value()) {
                candidate.mcp.problem = "VidChopperMCP --describe did not return a descriptor.";
            } else if (candidate.descriptor->name != "vidchopper-mcp" || candidate.descriptor->transport != "stdio") {
                candidate.mcp.problem = "The executable does not describe itself as the vidchopper-mcp stdio server.";
            } else if (std::ranges::find(candidate.descriptor->tool_names, "get_capabilities")
                == candidate.descriptor->tool_names.end()) {
                candidate.mcp.problem = "The server does not list get_capabilities.";
            } else if (candidate.descriptor->version != candidate.mcp.version) {
                candidate.mcp.problem = "--version and --describe report different versions.";
            }
        }
    }
    if (candidate.cli.found && candidate.integrity != IntegrityState::Failed) {
        candidate.cli.version =
            probe_version(environment, candidate.cli.resolved_path, "VidChopperCLI", candidate.cli.problem);
        if (!candidate.cli.version.empty()) {
            versions.push_back(candidate.cli.version);
        }
    }
    const bool agree = std::ranges::all_of(
        versions, [&versions](const std::string& version) -> bool { return version == versions.front(); });
    if (!agree) {
        auto list = std::string {};
        for (const std::string& version : versions) {
            list += (list.empty() ? "" : ", ") + version;
        }
        candidate.problems.push_back("The parts of this install report different versions: " + list + ".");
    } else if (!versions.empty()) {
        candidate.version = versions.front();
    }
    if (!candidate.mcp.problem.empty()) {
        candidate.problems.push_back(candidate.mcp.problem);
    }
    if (!candidate.cli.problem.empty()) {
        candidate.problems.push_back(candidate.cli.problem);
    }
    if (trust_manifest && !mcp_path.has_value() && candidate.mcp.problem.empty()) {
        candidate.mcp.problem = "The manifest does not list an MCP server.";
    }
    candidate.usable = candidate.mcp.found && candidate.mcp.problem.empty() && candidate.descriptor.has_value()
        && candidate.integrity != IntegrityState::Failed && agree;
    return candidate;
}

auto add_root(std::vector<RootToInspect>& roots,
    std::set<std::string>& seen,
    const Path& root,
    const std::string& source) -> void {
    const std::string key = path_to_utf8(canonical_or(root));
    if (seen.insert(key).second) {
        roots.push_back(RootToInspect {.root = root, .source = source});
    }
}

// A folder (or bundle) to inspect for each VidChopper executable that is in `directory`, resolving aliases so a
// symbolic link in ~/.local/bin leads to the real install and its manifest.
auto add_roots_for_executables(const DiscoveryEnvironment& environment,
    std::vector<RootToInspect>& roots,
    std::set<std::string>& seen,
    const Path& directory,
    const std::string& source) -> void {
    auto names = mcp_executable_names(environment.platform);
    const std::vector<std::string> cli = cli_executable_names(environment.platform);
    names.insert(names.end(), cli.begin(), cli.end());
    for (const std::string& name : names) {
        const Path executable = directory / path_from_utf8(name);
        if (is_regular(executable)) {
            add_root(roots, seen, install_root_of(canonical_or(executable)), source);
        }
    }
}

auto search_below(const DiscoveryEnvironment& environment,
    std::vector<RootToInspect>& roots,
    std::set<std::string>& seen,
    std::vector<Path>& searched,
    const Path& start) -> void {
    auto examined = size_t {0};
    auto pending = std::vector<std::pair<Path, size_t>> {{start, 0}};
    if (!directory_exists(start)) {
        return;
    }
    searched.push_back(start);
    while (!pending.empty() && examined < search_entry_limit) {
        const auto [directory, depth] = pending.back();
        pending.pop_back();
        add_roots_for_executables(environment, roots, seen, directory, "package_search");
        if (is_regular(directory / path_from_utf8(install_manifest_file_name))) {
            add_root(roots, seen, directory, "package_search");
        }
        if (depth >= search_depth) {
            continue;
        }
        auto error = std::error_code {};
        for (std::filesystem::directory_iterator entry {
                 directory, std::filesystem::directory_options::skip_permission_denied, error};
             !error && entry != std::filesystem::directory_iterator {};
             entry.increment(error)) {
            if (++examined > search_entry_limit) {
                break;
            }
            auto status_error = std::error_code {};
            // A link to a folder (a symbolic link, and on Windows a junction) is not followed.
            if (!entry->is_directory(status_error)
                || entry->symlink_status(status_error).type() != std::filesystem::file_type::directory) {
                continue;
            }
            if (is_bundle(entry->path())) {
                add_root(roots, seen, entry->path(), "package_search");
                continue;
            }
            pending.emplace_back(entry->path(), depth + 1);
        }
    }
}

[[nodiscard]] auto install_guidance(const ConfigPlatform platform) -> std::string {
    switch (platform) {
    case ConfigPlatform::MacOS:
        return "Install VidChopper from https://github.com/devin-thomas/vid-chopper/releases (drag VidChopper.app to "
               "Applications, or extract the standalone CLI archive), then run this again. If it is installed in an "
               "unusual folder, name that folder with --search <folder>.";
    case ConfigPlatform::Windows:
        return "Extract the VidChopper ZIP from https://github.com/devin-thomas/vid-chopper/releases to a folder, then run "
               "this again with --search <that folder> if it is not in Downloads, Desktop or Documents.";
    case ConfigPlatform::Linux:
        return "Install the VidChopper .deb package from https://github.com/devin-thomas/vid-chopper/releases, or extract "
               "the Linux command-line archive and run its install.sh, then run this again. If it is in an unusual "
               "folder, name that folder with --search <folder>.";
    }
    return {};
}

} // namespace

auto mcp_executable_names(const ConfigPlatform platform) -> std::vector<std::string> {
    return {with_extension("VidChopperMCP", platform), with_extension("vidchopper-mcp", platform)};
}

auto cli_executable_names(const ConfigPlatform platform) -> std::vector<std::string> {
    return {with_extension("VidChopperCLI", platform), with_extension("vidchopper", platform)};
}

auto current_discovery_environment(const Path& running_executable) -> DiscoveryEnvironment {
    const ConfigEnvironment config = current_config_environment();
    auto environment = DiscoveryEnvironment {
        .platform = config.platform, .home = config.home_directory, .running_executable = running_executable};
    if (config.platform == ConfigPlatform::Windows) {
        environment.local_app_data = environment_path("LOCALAPPDATA");
        environment.program_files = environment_path("ProgramFiles");
    }
    if (config.platform == ConfigPlatform::MacOS) {
        environment.application_directories = {Path {"/Applications"}};
        if (config.home_directory.has_value()) {
            environment.application_directories.push_back(*config.home_directory / "Applications");
        }
    }
    if (config.platform == ConfigPlatform::Linux && environment_path("APPIMAGE").has_value()) {
        environment.temporary_mount = environment_path("APPDIR");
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
    return environment;
}

auto discover_installation(const DiscoveryEnvironment& environment) -> DiscoveryReport {
    auto report = DiscoveryReport {};
    auto roots = std::vector<RootToInspect> {};
    auto seen = std::set<std::string> {};

    if (!environment.running_executable.empty() && environment.running_executable.has_parent_path()
        && !(environment.temporary_mount.has_value()
            && is_inside(environment.running_executable, *environment.temporary_mount))) {
        add_root(roots, seen, install_root_of(canonical_or(environment.running_executable)), "running_executable");
    }
    for (const Path& root : environment.search_roots) {
        add_root(roots, seen, root, "search_root");
        report.searched.push_back(root);
    }
    for (const Path& command : environment.registered_commands) {
        if (is_regular(command)) {
            add_root(roots, seen, install_root_of(canonical_or(command)), "client_registration");
        }
    }
    for (const Path& directory : environment.path_directories) {
        add_roots_for_executables(environment, roots, seen, directory, "path");
    }
    auto standard = std::vector<Path> {};
    for (const Path& folder : environment.application_directories) {
        standard.push_back(folder / "VidChopper.app");
    }
    if (environment.platform == ConfigPlatform::Windows) {
        if (environment.local_app_data.has_value()) {
            standard.push_back(*environment.local_app_data / "Programs" / "VidChopper");
        }
        if (environment.program_files.has_value()) {
            standard.push_back(*environment.program_files / "VidChopper");
        }
    } else if (environment.home.has_value()) {
        standard.push_back(*environment.home / ".local" / "bin");
    }
    for (const Path& location : standard) {
        report.searched.push_back(location);
        if (is_bundle(location)) {
            if (directory_exists(location)) {
                add_root(roots, seen, location, "standard_location");
            }
        } else {
            add_roots_for_executables(environment, roots, seen, location, "standard_location");
            if (is_regular(location / path_from_utf8(install_manifest_file_name))) {
                add_root(roots, seen, location, "standard_location");
            }
        }
    }

    const auto inspect_all = [&](const size_t from) -> void {
        for (auto index = from; index < roots.size(); ++index) {
            std::optional<InstallCandidate> candidate = inspect_root(environment, roots[index]);
            if (candidate.has_value()) {
                report.candidates.push_back(std::move(*candidate));
            }
        }
    };
    inspect_all(0);
    const auto usable = [&report]() -> std::optional<size_t> {
        for (auto index = size_t {0}; index < report.candidates.size(); ++index) {
            if (report.candidates[index].usable) {
                return index;
            }
        }
        return std::nullopt;
    };
    report.selected = usable();
    if (!report.selected.has_value() && environment.home.has_value()) {
        const auto before = roots.size();
        for (const char* const folder : {"Downloads", "Desktop", "Documents"}) {
            search_below(environment, roots, seen, report.searched, *environment.home / folder);
        }
        if (environment.platform == ConfigPlatform::Windows && environment.local_app_data.has_value()) {
            search_below(environment, roots, seen, report.searched, *environment.local_app_data / "Programs");
        }
        if (environment.platform == ConfigPlatform::Windows && environment.program_files.has_value()) {
            search_below(environment, roots, seen, report.searched, *environment.program_files);
        }
        inspect_all(before);
        report.selected = usable();
    }

    report.media_tools = discover_media_tools({},
        {},
        ToolDiscoveryOptions {.executor = environment.executor, .path_environment = environment.media_tool_path});
    if (!report.selected.has_value()) {
        if (report.candidates.empty()) {
            report.next_step = "No VidChopper install was found. " + install_guidance(environment.platform);
        } else {
            const InstallCandidate& first = report.candidates.front();
            report.next_step = first.problems.empty()
                ? "A VidChopper install was found but it has no MCP server (VidChopperMCP). Install VidChopper 1.4.0 or newer."
                : "The VidChopper install at " + path_to_utf8(first.root) + " cannot be used: " + first.problems.front()
                    + " Reinstall VidChopper from https://github.com/devin-thomas/vid-chopper/releases.";
        }
    }
    return report;
}

auto find_desktop_app(const Path& running_executable) -> std::optional<Path> {
    const DiscoveryEnvironment environment = current_discovery_environment(running_executable);
    auto error = std::error_code {};
    const Path resolved = std::filesystem::weakly_canonical(environment.running_executable, error);
    const Path folder = (error ? environment.running_executable : resolved).parent_path();
    const bool windows = environment.platform == ConfigPlatform::Windows;
    const auto bundled = Path {"VidChopper.app"} / "Contents" / "MacOS" / "VidChopper";

    auto places = std::vector<Path> {folder / (windows ? "VidChopper.exe" : "VidChopper"), folder / bundled};
    for (const Path& applications : environment.application_directories) {
        places.push_back(applications / bundled);
    }
    if (!windows) {
        places.emplace_back("/opt/vidchopper/VidChopper");
    }
    const auto found = std::ranges::find_if(
        places, [&error](const Path& place) -> bool { return std::filesystem::is_regular_file(place, error); });
    return found == places.end() ? std::nullopt : std::optional<Path> {*found};
}

} // namespace vidchopper
