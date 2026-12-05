#include "acquisition/install_manifest.hpp"

#include "acquisition/sha256.hpp"
#include "core/path_utils.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace vidchopper {

namespace {

using OrderedJson = nlohmann::ordered_json;

constexpr auto describe_timeout = std::chrono::seconds {10};

[[nodiscard]] auto string_member(const OrderedJson& object, const char* const key) -> std::string {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string {};
}

[[nodiscard]] auto string_array(const OrderedJson& object, const char* const key) -> std::vector<std::string> {
    auto values = std::vector<std::string> {};
    const auto found = object.find(key);
    if (found != object.end() && found->is_array()) {
        for (const OrderedJson& item : *found) {
            if (item.is_string()) {
                values.push_back(item.get<std::string>());
            }
        }
    }
    return values;
}

[[nodiscard]] auto parse_component(
    const OrderedJson& root, const char* const key, std::string& error) -> std::optional<ManifestComponent> {
    const auto found = root.find(key);
    if (found == root.end()) {
        return std::nullopt;
    }
    if (!found->is_object()) {
        error = std::string {"components."} + key + " must be an object.";
        return std::nullopt;
    }
    auto component =
        ManifestComponent {.path = string_member(*found, "path"), .sha256 = string_member(*found, "sha256")};
    if (const std::optional<std::string> problem = manifest_path_problem(component.path); problem.has_value()) {
        error = std::string {"components."} + key + ".path: " + *problem;
        return std::nullopt;
    }
    const bool hex =
        component.sha256.size() == 64 && std::ranges::all_of(component.sha256, [](const char character) -> bool {
            return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
        });
    if (!hex) {
        error = std::string {"components."} + key + ".sha256 must be 64 lowercase hexadecimal characters.";
        return std::nullopt;
    }
    return component;
}

[[nodiscard]] auto component_json(const ManifestComponent& component) -> OrderedJson {
    return OrderedJson {{"path", component.path}, {"sha256", component.sha256}};
}

auto verify_component(const Path& root,
    const Path& canonical_root,
    const std::optional<ManifestComponent>& component,
    const char* const name,
    ManifestVerification& verification,
    std::optional<VerifiedComponent>& output) -> void {
    if (!component.has_value()) {
        return;
    }
    const Path declared = root / path_from_utf8(component->path);
    auto error = std::error_code {};
    const Path canonical = std::filesystem::canonical(declared, error);
    if (error) {
        verification.problems.push_back(std::string {name} + ": " + component->path + " does not exist.");
        return;
    }
    // The path must lead to a file inside the package even after symbolic links are followed.
    const Path relative = canonical.lexically_relative(canonical_root);
    if (relative.empty() || relative.native().starts_with(Path {".."}.native())) {
        verification.problems.push_back(std::string {name} + ": " + component->path + " leads outside the package.");
        return;
    }
    if (!std::filesystem::is_regular_file(canonical, error)) {
        verification.problems.push_back(std::string {name} + ": " + component->path + " is not a regular file.");
        return;
    }
    const std::optional<std::string> hash = sha256_hex_of_file(canonical);
    if (!hash.has_value()) {
        verification.problems.push_back(std::string {name} + ": " + component->path + " could not be read.");
        return;
    }
    if (*hash != component->sha256) {
        verification.problems.push_back(
            std::string {name} + ": " + component->path + " does not match its recorded SHA-256.");
        return;
    }
    output = VerifiedComponent {.path = canonical, .sha256 = *hash};
}

} // namespace

auto current_os_name() -> std::string {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "other";
#endif
}

auto current_architecture_name() -> std::string {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#else
    return "other";
#endif
}

auto manifest_path_problem(const std::string_view path) -> std::optional<std::string> {
    if (path.empty()) {
        return "is empty.";
    }
    if (path.find('\0') != std::string_view::npos || path.find('\\') != std::string_view::npos) {
        return "must use '/' separators.";
    }
    if (path.front() == '/' || (path.size() >= 2 && path[1] == ':')) {
        return "must be relative to the package.";
    }
    auto begin = size_t {0};
    while (begin <= path.size()) {
        const size_t slash = path.find('/', begin);
        const std::string_view part =
            path.substr(begin, slash == std::string_view::npos ? std::string_view::npos : slash - begin);
        if (part == "..") {
            return "must not contain '..'.";
        }
        if (slash == std::string_view::npos) {
            break;
        }
        begin = slash + 1;
    }
    return std::nullopt;
}

auto manifest_package_root(const Path& manifest_path) -> Path {
    const Path folder = manifest_path.parent_path();
    if (folder.filename() == "Resources" && folder.parent_path().filename() == "Contents") {
        return folder.parent_path();
    }
    return folder;
}

auto parse_install_manifest(const std::string_view text) -> ManifestParse {
    const OrderedJson root = OrderedJson::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return ManifestParse {.error = "The manifest is not a JSON object."};
    }
    auto manifest = InstallManifest {};
    const auto version = root.find("manifest_version");
    if (version == root.end() || !version->is_number_integer() || version->get<i32>() != install_manifest_version) {
        return ManifestParse {.error = "Unsupported manifest_version; this build reads version 1."};
    }
    manifest.product = string_member(root, "product");
    if (manifest.product != "VidChopper") {
        return ManifestParse {.error = "The manifest is not for VidChopper."};
    }
    manifest.version = string_member(root, "version");
    if (manifest.version.empty()) {
        return ManifestParse {.error = "The manifest has no version."};
    }
    const auto platform = root.find("platform");
    if (platform != root.end() && platform->is_object()) {
        manifest.os = string_member(*platform, "os");
        manifest.architecture = string_member(*platform, "architecture");
    }
    const auto components = root.find("components");
    if (components == root.end() || !components->is_object()) {
        return ManifestParse {.error = "The manifest has no components."};
    }
    auto error = std::string {};
    manifest.gui = parse_component(*components, "gui", error);
    manifest.cli = error.empty() ? parse_component(*components, "cli", error) : std::nullopt;
    manifest.mcp = error.empty() ? parse_component(*components, "mcp", error) : std::nullopt;
    if (!error.empty()) {
        return ManifestParse {.error = error};
    }
    const auto mcp = components->find("mcp");
    if (mcp != components->end() && mcp->is_object()) {
        manifest.transport = string_member(*mcp, "transport");
        const auto contract = mcp->find("tool_contract_version");
        manifest.tool_contract_version =
            contract != mcp->end() && contract->is_number_integer() ? contract->get<i32>() : 0;
        manifest.protocol_versions = string_array(*mcp, "protocol_versions");
    }
    const auto skills = root.find("skills");
    if (skills != root.end() && skills->is_array()) {
        for (const OrderedJson& skill : *skills) {
            const std::string path = skill.is_string() ? skill.get<std::string>() : std::string {};
            if (const std::optional<std::string> problem = manifest_path_problem(path); problem.has_value()) {
                return ManifestParse {
                    .error = "skills: " + (path.empty() ? std::string {"an entry"} : path) + " " + *problem};
            }
            manifest.skills.push_back(path);
        }
    }
    const auto requires_member = root.find("requires");
    if (requires_member != root.end() && requires_member->is_object()) {
        manifest.ffmpeg_requirement = string_member(*requires_member, "ffmpeg");
    }
    if (!manifest.mcp.has_value() && !manifest.cli.has_value() && !manifest.gui.has_value()) {
        return ManifestParse {.error = "The manifest lists no components."};
    }
    return ManifestParse {.manifest = std::move(manifest)};
}

auto install_manifest_json(const InstallManifest& manifest) -> nlohmann::ordered_json {
    auto root = OrderedJson::object();
    root["manifest_version"] = manifest.manifest_version;
    root["product"] = manifest.product;
    root["version"] = manifest.version;
    root["platform"] = OrderedJson {{"os", manifest.os}, {"architecture", manifest.architecture}};
    auto components = OrderedJson::object();
    if (manifest.gui.has_value()) {
        components["gui"] = component_json(*manifest.gui);
    }
    if (manifest.cli.has_value()) {
        components["cli"] = component_json(*manifest.cli);
    }
    if (manifest.mcp.has_value()) {
        auto mcp = component_json(*manifest.mcp);
        mcp["transport"] = manifest.transport;
        mcp["tool_contract_version"] = manifest.tool_contract_version;
        mcp["protocol_versions"] = manifest.protocol_versions;
        components["mcp"] = std::move(mcp);
    }
    root["components"] = std::move(components);
    root["skills"] = manifest.skills;
    root["requires"] = OrderedJson {{"ffmpeg", manifest.ffmpeg_requirement}, {"network", false}};
    return root;
}

auto verify_install_manifest(const Path& manifest_path, const InstallManifest& manifest) -> ManifestVerification {
    auto verification = ManifestVerification {.package_root = manifest_package_root(manifest_path)};
    auto error = std::error_code {};
    const Path canonical_root = std::filesystem::canonical(verification.package_root, error);
    if (error) {
        verification.problems.emplace_back("The package folder cannot be resolved.");
        return verification;
    }
    verify_component(verification.package_root, canonical_root, manifest.gui, "gui", verification, verification.gui);
    verify_component(verification.package_root, canonical_root, manifest.cli, "cli", verification, verification.cli);
    verify_component(verification.package_root, canonical_root, manifest.mcp, "mcp", verification, verification.mcp);
    for (const std::string& skill : manifest.skills) {
        const Path skill_path = std::filesystem::canonical(verification.package_root / path_from_utf8(skill), error);
        const Path relative = error ? Path {} : skill_path.lexically_relative(canonical_root);
        if (error || relative.empty() || relative.native().starts_with(Path {".."}.native())
            || !std::filesystem::is_directory(skill_path, error)) {
            verification.problems.push_back("skill: " + skill + " is not a folder inside the package.");
        }
    }
    verification.ok = verification.problems.empty();
    return verification;
}

auto parse_mcp_descriptor(const std::string_view text) -> std::optional<McpDescriptor> {
    const OrderedJson root = OrderedJson::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return std::nullopt;
    }
    auto descriptor = McpDescriptor {};
    descriptor.name = string_member(root, "name");
    descriptor.version = string_member(root, "version");
    descriptor.transport = string_member(root, "transport");
    const auto contract = root.find("tool_contract_version");
    descriptor.tool_contract_version =
        contract != root.end() && contract->is_number_integer() ? contract->get<i32>() : 0;
    const auto protocol = root.find("protocol");
    if (protocol != root.end() && protocol->is_object()) {
        const std::string current = string_member(*protocol, "current");
        if (!current.empty()) {
            descriptor.protocol_versions.push_back(current);
        }
        for (const std::string& revision : string_array(*protocol, "handshake")) {
            if (std::ranges::find(descriptor.protocol_versions, revision) == descriptor.protocol_versions.end()) {
                descriptor.protocol_versions.push_back(revision);
            }
        }
    }
    const auto tools = root.find("tools");
    if (tools != root.end() && tools->is_array()) {
        for (const OrderedJson& tool : *tools) {
            const std::string name = string_member(tool, "name");
            if (!name.empty()) {
                descriptor.tool_names.push_back(name);
            }
        }
    }
    const auto requires_member = root.find("requires");
    if (requires_member != root.end() && requires_member->is_object()) {
        descriptor.ffmpeg_requirement = string_member(*requires_member, "ffmpeg");
    }
    if (descriptor.name.empty() || descriptor.version.empty()) {
        return std::nullopt;
    }
    return descriptor;
}

auto build_install_manifest(const ManifestInputs& inputs, const ProcessExecutor& executor) -> ManifestBuild {
    auto error = std::error_code {};
    const Path root = std::filesystem::canonical(inputs.package_root, error);
    if (error || !std::filesystem::is_directory(root, error)) {
        return ManifestBuild {.error = "The package folder does not exist."};
    }
    auto manifest = InstallManifest {.os = current_os_name(), .architecture = current_architecture_name()};
    const auto hash = [&](const std::string& relative,
                          std::optional<ManifestComponent>& output,
                          const char* const name) -> std::string {
        if (relative.empty()) {
            return {};
        }
        if (const std::optional<std::string> problem = manifest_path_problem(relative); problem.has_value()) {
            return std::string {name} + " path " + *problem;
        }
        const Path file = std::filesystem::canonical(root / path_from_utf8(relative), error);
        const Path inside = error ? Path {} : file.lexically_relative(root);
        if (error || inside.empty() || inside.native().starts_with(Path {".."}.native())
            || !std::filesystem::is_regular_file(file, error)) {
            return std::string {name} + ": " + relative + " is not a file inside the package.";
        }
        const std::optional<std::string> digest = sha256_hex_of_file(file);
        if (!digest.has_value()) {
            return std::string {name} + ": " + relative + " could not be read.";
        }
        output = ManifestComponent {.path = relative, .sha256 = *digest};
        return {};
    };
    for (const std::string& problem : {hash(inputs.gui, manifest.gui, "gui"),
             hash(inputs.cli, manifest.cli, "cli"),
             hash(inputs.mcp, manifest.mcp, "mcp")}) {
        if (!problem.empty()) {
            return ManifestBuild {.error = problem};
        }
    }
    if (!manifest.mcp.has_value() && !manifest.cli.has_value() && !manifest.gui.has_value()) {
        return ManifestBuild {.error = "Name at least one component."};
    }
    if (manifest.mcp.has_value()) {
        const ProcessResult described =
            executor(ProcessRequest {.executable = root / path_from_utf8(manifest.mcp->path),
                .arguments = {"--describe"},
                .timeout = describe_timeout,
                .stdout_limit_bytes = 1024 * 1024});
        const std::optional<McpDescriptor> descriptor =
            described.ok() ? parse_mcp_descriptor(described.standard_output) : std::nullopt;
        if (!descriptor.has_value()) {
            return ManifestBuild {.error = "The MCP executable did not describe itself with --describe."};
        }
        manifest.version = descriptor->version;
        manifest.transport = descriptor->transport;
        manifest.tool_contract_version = descriptor->tool_contract_version;
        manifest.protocol_versions = descriptor->protocol_versions;
        manifest.ffmpeg_requirement = descriptor->ffmpeg_requirement;
    } else {
        manifest.version = VIDCHOPPER_DISPLAY_VERSION;
    }
    for (const std::string& skill : inputs.skills) {
        if (const std::optional<std::string> problem = manifest_path_problem(skill); problem.has_value()) {
            return ManifestBuild {.error = "skill " + skill + " " + *problem};
        }
        manifest.skills.push_back(skill);
    }
    return ManifestBuild {.manifest = std::move(manifest)};
}

} // namespace vidchopper
