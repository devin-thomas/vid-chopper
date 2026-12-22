#include "acquisition/install_discovery.hpp"
#include "acquisition/sha256.hpp"
#include "acquisition_test_support.hpp"
#include "test_links.hpp"

#include <filesystem>
#include <string>

using namespace vidchopper;
using acq_test::World;
using test_process_support::write_file;

namespace {

// A package folder or bundle with an MCP server and a CLI, and optionally a manifest that matches them.
auto make_package(const Path& executables,
    const Path& manifest_path,
    const bool with_manifest,
    const std::string& version = "1.4.0") -> void {
    acq_test::make_executable(executables / "VidChopperMCP", "mcp bytes");
    acq_test::make_executable(executables / "VidChopperCLI", "cli bytes");
    if (!with_manifest) {
        return;
    }
    const Path root = manifest_package_root(manifest_path);
    // Manifest paths use '/' on every platform.
    const auto relative = [&root](const Path& file) -> std::string {
        return path_to_utf8(file.lexically_relative(root).generic_string());
    };
    const auto manifest = InstallManifest {.version = version,
        .os = current_os_name(),
        .architecture = current_architecture_name(),
        .cli = ManifestComponent {.path = relative(executables / "VidChopperCLI"),
            .sha256 = *sha256_hex_of_file(executables / "VidChopperCLI")},
        .mcp = ManifestComponent {.path = relative(executables / "VidChopperMCP"),
            .sha256 = *sha256_hex_of_file(executables / "VidChopperMCP")},
        .tool_contract_version = 1,
        .protocol_versions = {"2025-11-25"}};
    write_file(manifest_path, install_manifest_json(manifest).dump(2));
}

auto make_bundle(const Path& app, const bool with_manifest, const std::string& version = "1.4.0") -> void {
    make_package(app / "Contents" / "MacOS",
        app / "Contents" / "Resources" / path_from_utf8(install_manifest_file_name),
        with_manifest,
        version);
    acq_test::make_executable(app / "Contents" / "MacOS" / "VidChopper", "gui bytes");
}

auto nothing_installed() -> void {
    const World world;
    const DiscoveryReport report = discover_installation(world.discovery_environment());
    test_support::expect_true(!report.selected.has_value() && report.candidates.empty(), "nothing found");
    test_support::expect_true(
        acq_test::contains(report.next_step, "No VidChopper install was found"), "the next step says so");
    test_support::expect_true(acq_test::contains(report.next_step, "--search"), "and how to point at a folder");
    test_support::expect_true(report.media_tools.ok(), "FFmpeg is reported from the fake machine");
}

auto finds_a_verified_bundle() -> void {
    const World world;
    make_bundle(world.home / "Applications" / "VidChopper.app", true);
    const DiscoveryReport report = discover_installation(world.discovery_environment());
    test_support::expect_true(report.selected.has_value(), "found");
    const InstallCandidate& found = report.candidates[*report.selected];
    test_support::expect_eq(found.source, std::string {"standard_location"}, "source");
    test_support::expect_true(
        found.integrity == IntegrityState::Verified && found.has_manifest, "verified by manifest");
    test_support::expect_eq(found.version, std::string {"1.4.0"}, "version");
    test_support::expect_true(found.mcp.found && found.cli.found && found.gui.found, "all three parts");
    test_support::expect_true(found.usable, "usable");
    for (const std::string& line : *world.log) {
        test_support::expect_true(
            line.find("VidChopper ") != 0 && line != "VidChopper", "the desktop app is never started: " + line);
    }
}

auto detects_tampering_and_skew() -> void {
    {
        const World world;
        const Path app = world.home / "Applications" / "VidChopper.app";
        make_bundle(app, true);
        write_file(app / "Contents" / "MacOS" / "VidChopperMCP", "tampered");
        const DiscoveryReport report = discover_installation(world.discovery_environment());
        test_support::expect_true(!report.selected.has_value(), "a changed executable is not used");
        test_support::expect_true(report.candidates.front().integrity == IntegrityState::Failed, "integrity failed");
        test_support::expect_true(
            acq_test::contains(report.next_step, "cannot be used") && acq_test::contains(report.next_step, "SHA-256"),
            "the next step names the problem");
        for (const std::string& line : *world.log) {
            test_support::expect_true(
                !acq_test::contains(line, "VidChopperMCP"), "a file that failed its hash is never run");
        }
    }
    {
        const World world;
        make_bundle(world.home / "Applications" / "VidChopper.app", false);
        auto environment = world.discovery_environment();
        // The CLI reports another version than the server.
        const World* self = &world;
        environment.executor = [self](const ProcessRequest& request) -> ProcessResult {
            if (request.executable.filename() == "VidChopperCLI") {
                return ProcessResult {.state = ProcessExitState::Success, .standard_output = "VidChopperCLI 1.2.0\n"};
            }
            return self->executor()(request);
        };
        const DiscoveryReport report = discover_installation(environment);
        test_support::expect_true(!report.selected.has_value(), "versions that disagree are not used");
        test_support::expect_true(acq_test::contains(report.candidates.front().problems.front(), "different versions"),
            "and the problem says which");
    }
    {
        const World world;
        make_bundle(world.home / "Applications" / "VidChopper.app", false);
        auto environment = world.discovery_environment();
        const World* self = &world;
        environment.executor = [self](const ProcessRequest& request) -> ProcessResult {
            if (request.executable.filename() == "VidChopperMCP"
                && request.arguments == std::vector<std::string> {"--describe"}) {
                return ProcessResult {.state = ProcessExitState::Success,
                    .standard_output =
                        "{\"name\": \"other\", \"version\": \"1.4.0\", \"transport\": \"stdio\", \"tools\": [{\"name\": \"get_capabilities\"}]}"};
            }
            return self->executor()(request);
        };
        const DiscoveryReport report = discover_installation(environment);
        test_support::expect_true(
            !report.selected.has_value(), "an executable that is not the vidchopper-mcp server is not used");
    }
    {
        const World world;
        make_bundle(world.home / "Applications" / "VidChopper.app", false);
        auto environment = world.discovery_environment();
        environment.executor = [](const ProcessRequest&) -> ProcessResult {
            return ProcessResult {.state = ProcessExitState::NonzeroExit, .exit_code = 1};
        };
        test_support::expect_true(
            !discover_installation(environment).selected.has_value(), "an executable that will not run is not used");
    }
}

auto finds_standalone_installs() -> void {
    const World world;
    make_package(world.home / ".local" / "bin", world.home / ".local" / "bin" / "vidchopper-install.json", false);
    const DiscoveryReport report = discover_installation(world.discovery_environment());
    test_support::expect_true(report.selected.has_value(), "a user-local install is found");
    const InstallCandidate& found = report.candidates[*report.selected];
    test_support::expect_true(found.integrity == IntegrityState::NotVerified && !found.has_manifest,
        "without a manifest the executables vouch for themselves");
    test_support::expect_true(found.usable, "and that is enough to use it");
}

auto follows_aliases() -> void {
    test_links::scenario("a PATH alias that is a symbolic link", []() -> void {
        const World world;
        const Path app = world.home / "Applications" / "VidChopper.app";
        make_bundle(app, true);
        std::filesystem::create_directories(world.bin());
        test_links::file_symlink_kind().create(
            app / "Contents" / "MacOS" / "VidChopperMCP", world.bin() / "vidchopper-mcp");
        auto environment = world.discovery_environment();
        // Only the PATH leads to the install here.
        environment.home = std::nullopt;
        const DiscoveryReport report = discover_installation(environment);
        test_support::expect_true(report.selected.has_value(), "found through a PATH alias");
        const InstallCandidate& found = report.candidates[*report.selected];
        test_support::expect_eq(found.source, std::string {"path"}, "found by PATH");
        test_support::expect_true(found.has_manifest && found.integrity == IntegrityState::Verified,
            "the alias leads to the bundle and its manifest");
        test_support::expect_eq(found.root, std::filesystem::canonical(app), "the install root is the bundle");
    });

    // A PATH folder that is itself a link to the install folder (a symbolic link, and on Windows a junction).
    auto folder_number = 0;
    for (const test_links::LinkKind& kind : test_links::directory_links()) {
        test_links::scenario("a PATH folder reached through a " + kind.name, [&]() -> void {
            const World world;
            const Path app = world.home / "Applications" / "VidChopper.app";
            make_bundle(app, true);
            const Path alias = world.dir.path() / ("tools" + std::to_string(++folder_number));
            kind.create(app / "Contents" / "MacOS", alias);
            auto environment = world.discovery_environment();
            environment.home = std::nullopt;
            environment.path_directories = {alias};
            const DiscoveryReport report = discover_installation(environment);
            test_support::expect_true(report.selected.has_value(), "found through a PATH folder link");
            const InstallCandidate& found = report.candidates[*report.selected];
            test_support::expect_true(found.has_manifest && found.integrity == IntegrityState::Verified,
                "the link leads to the bundle and its manifest");
            test_support::expect_eq(found.root, std::filesystem::canonical(app), "the install root is the bundle");
        });
    }
}

// The bounded search of the download folders does not follow a link to a folder: a symbolic link, and on Windows a
// junction. The same package standing in the folder itself is found.
auto the_search_does_not_follow_links() -> void {
    auto link_number = 0;
    for (const test_links::LinkKind& kind : test_links::directory_links()) {
        test_links::scenario("a " + kind.name + " in Downloads", [&]() -> void {
            const World world;
            const Path elsewhere = world.dir.path() / ("elsewhere" + std::to_string(++link_number));
            make_package(elsewhere / "VidChopper", elsewhere / "VidChopper" / "vidchopper-install.json", true);
            std::filesystem::create_directories(world.home / "Downloads");
            kind.create(elsewhere, world.home / "Downloads" / "linked");
            test_support::expect_true(!discover_installation(world.discovery_environment()).selected.has_value(),
                "a package behind a link is not found by the search");
        });
    }
}

auto searches_known_places_only_when_needed() -> void {
    {
        const World world;
        make_package(world.home / "Downloads" / "VidChopper-1.4.0" / "VidChopper",
            world.home / "Downloads" / "VidChopper-1.4.0" / "VidChopper" / "vidchopper-install.json",
            true);
        const DiscoveryReport report = discover_installation(world.discovery_environment());
        test_support::expect_true(report.selected.has_value(), "a package extracted in Downloads is found");
        test_support::expect_eq(
            report.candidates[*report.selected].source, std::string {"package_search"}, "by the bounded search");
    }
    {
        const World world;
        make_package(world.home / "Downloads" / "a" / "b" / "c",
            world.home / "Downloads" / "a" / "b" / "c" / "vidchopper-install.json",
            true);
        test_support::expect_true(!discover_installation(world.discovery_environment()).selected.has_value(),
            "three levels down is outside the bounded search");
    }
    {
        const World world;
        make_package(world.home / ".local" / "bin", world.home / ".local" / "bin" / "m.json", false);
        write_file(world.home / "Downloads" / "ignored.txt", "x");
        const DiscoveryReport report = discover_installation(world.discovery_environment());
        for (const Path& searched : report.searched) {
            test_support::expect_true(
                searched.filename() != "Downloads", "the bounded search is skipped once an install is found");
        }
    }
    {
        const World world;
        const Path elsewhere = world.dir.path() / "build output";
        make_package(elsewhere, elsewhere / "vidchopper-install.json", false);
        auto environment = world.discovery_environment();
        environment.search_roots = {elsewhere};
        const DiscoveryReport report = discover_installation(environment);
        test_support::expect_true(report.selected.has_value(), "a folder the user named is used");
        test_support::expect_eq(
            report.candidates[*report.selected].source, std::string {"search_root"}, "as a search root");
    }
    {
        const World world;
        const Path registered = world.dir.path() / "somewhere" / "VidChopperMCP";
        make_package(registered.parent_path(), registered.parent_path() / "m.json", false);
        auto environment = world.discovery_environment();
        environment.registered_commands = {registered};
        const DiscoveryReport report = discover_installation(environment);
        test_support::expect_true(report.selected.has_value(), "the command a client already uses is a place to look");
        test_support::expect_eq(
            report.candidates[*report.selected].source, std::string {"client_registration"}, "by registration");
    }
}

auto reports_a_cli_only_install() -> void {
    const World world;
    acq_test::make_executable(world.home / ".local" / "bin" / "VidChopperCLI", "cli bytes");
    const DiscoveryReport report = discover_installation(world.discovery_environment());
    test_support::expect_true(!report.selected.has_value() && !report.candidates.empty(), "found but unusable");
    test_support::expect_true(
        acq_test::contains(report.next_step, "no MCP server"), "the next step says the MCP server is missing");
}

auto a_running_appimage_is_not_an_install() -> void {
    const World world;
    const Path mount = world.dir.path() / ".mount_VidChoAbCdEf";
    make_package(mount, mount / path_from_utf8(install_manifest_file_name), true);
    auto environment = world.discovery_environment();
    environment.running_executable = mount / "VidChopper";
    test_support::expect_true(
        discover_installation(environment).selected.has_value(), "an ordinary folder is an install when run from");
    environment.temporary_mount = mount;
    test_support::expect_true(
        discover_installation(environment).candidates.empty(), "a folder that disappears with the app is not");
    environment.temporary_mount = world.dir.path() / ".mount_VidCho";
    test_support::expect_true(discover_installation(environment).selected.has_value(),
        "a folder whose name only starts the same is a different folder");
}

auto names() -> void {
    test_support::expect_eq(
        mcp_executable_names(ConfigPlatform::Windows).front(), std::string {"VidChopperMCP.exe"}, "Windows MCP name");
    test_support::expect_eq(
        cli_executable_names(ConfigPlatform::MacOS).back(), std::string {"vidchopper"}, "the CLI alias");
}

} // namespace

auto main() -> int {
    nothing_installed();
    finds_a_verified_bundle();
    detects_tampering_and_skew();
    finds_standalone_installs();
    follows_aliases();
    the_search_does_not_follow_links();
    searches_known_places_only_when_needed();
    reports_a_cli_only_install();
    a_running_appimage_is_not_an_install();
    names();
    return test_links::exit_code();
}
