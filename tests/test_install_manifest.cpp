#include "acquisition/install_manifest.hpp"
#include "acquisition/sha256.hpp"
#include "acquisition_test_support.hpp"
#include "test_links.hpp"

#include <filesystem>
#include <string>

using namespace vidchopper;
using acq_test::TempDir;
using test_process_support::write_file;

namespace {

struct Package {
    TempDir directory {"package"};
    Path mcp;
    Path cli;

    Package() {
        mcp = directory.path() / "bin" / path_from_utf8(acq_test::exe("VidChopperMCP"));
        cli = directory.path() / "bin" / path_from_utf8(acq_test::exe("VidChopperCLI"));
        acq_test::make_executable(mcp, "mcp bytes");
        acq_test::make_executable(cli, "cli bytes");
        std::filesystem::create_directories(directory.path() / "skills" / "vidchopper");
    }

    [[nodiscard]] auto manifest() const -> InstallManifest {
        return InstallManifest {.version = "1.4.0",
            .os = current_os_name(),
            .architecture = current_architecture_name(),
            .cli =
                ManifestComponent {.path = "bin/" + acq_test::exe("VidChopperCLI"), .sha256 = *sha256_hex_of_file(cli)},
            .mcp =
                ManifestComponent {.path = "bin/" + acq_test::exe("VidChopperMCP"), .sha256 = *sha256_hex_of_file(mcp)},
            .tool_contract_version = 1,
            .protocol_versions = {"2025-11-25"},
            .skills = {"skills/vidchopper"},
            .ffmpeg_requirement = "6.1 through 9.x"};
    }
};

auto paths() -> void {
    for (const char* const good : {"a", "bin/VidChopperMCP", "a/b/c.exe", "weird name/\xC3\xA9"}) {
        test_support::expect_true(!manifest_path_problem(good).has_value(), std::string {"accepted: "} + good);
    }
    for (const char* const bad : {"", "/etc/passwd", "C:/x", "a/../b", "..", "a\\b", "../x", "a/.."}) {
        test_support::expect_true(manifest_path_problem(bad).has_value(), std::string {"refused: "} + bad);
    }
    test_support::expect_eq(
        manifest_package_root(Path {"/p/VidChopper.app/Contents/Resources/vidchopper-install.json"}),
        Path {"/p/VidChopper.app/Contents"},
        "bundle root");
    test_support::expect_eq(
        manifest_package_root(Path {"/p/dist/vidchopper-install.json"}), Path {"/p/dist"}, "plain root");
}

auto round_trip_and_parse() -> void {
    const Package package;
    const InstallManifest manifest = package.manifest();
    const std::string text = install_manifest_json(manifest).dump(2);
    const ManifestParse parsed = parse_install_manifest(text);
    test_support::expect_true(parsed.manifest.has_value(), "parsed: " + parsed.error);
    test_support::expect_true(*parsed.manifest == manifest, "the manifest survives a round trip");

    test_support::expect_true(!parse_install_manifest("nope").manifest.has_value(), "not JSON");
    test_support::expect_true(
        !parse_install_manifest("{\"manifest_version\": 2}").manifest.has_value(), "unknown version");
    auto json = install_manifest_json(manifest);
    json["components"]["mcp"]["path"] = "../escape";
    test_support::expect_true(
        !parse_install_manifest(json.dump()).manifest.has_value(), "a path that leaves the package");
    json = install_manifest_json(manifest);
    json["components"]["mcp"]["sha256"] = "XYZ";
    test_support::expect_true(!parse_install_manifest(json.dump()).manifest.has_value(), "a malformed hash");
    json = install_manifest_json(manifest);
    json["product"] = "Other";
    test_support::expect_true(!parse_install_manifest(json.dump()).manifest.has_value(), "another product");
    json = install_manifest_json(manifest);
    json["components"] = acq_test::Json::object();
    test_support::expect_true(!parse_install_manifest(json.dump()).manifest.has_value(), "no components");
    json = install_manifest_json(manifest);
    json["skills"] = acq_test::Json::array({"/abs"});
    test_support::expect_true(!parse_install_manifest(json.dump()).manifest.has_value(), "an absolute skill path");
}

auto verification() -> void {
    const Package package;
    const Path manifest_path = package.directory.path() / path_from_utf8(install_manifest_file_name);
    const ManifestVerification good = verify_install_manifest(manifest_path, package.manifest());
    test_support::expect_true(good.ok && good.mcp.has_value() && good.cli.has_value(), "a matching package verifies");

    const InstallManifest recorded = package.manifest();
    write_file(package.mcp, "tampered");
    const ManifestVerification tampered = verify_install_manifest(manifest_path, recorded);
    test_support::expect_true(!tampered.ok && !tampered.problems.empty(), "a changed file fails");
    test_support::expect_true(acq_test::contains(tampered.problems.front(), "SHA-256"), "and the problem says why");

    const Package missing;
    const InstallManifest complete = missing.manifest();
    std::filesystem::remove(missing.cli);
    test_support::expect_true(
        !verify_install_manifest(missing.directory.path() / "m.json", complete).ok, "a missing file fails");

    // A link inside the package that leads outside it is not inside the package.
    test_links::scenario("a symbolic link to a file outside the package", []() -> void {
        const Package linked;
        // A folder of its own, so a run that stopped half way cannot leave a name behind that fails the next run.
        const acq_test::TempDir outside_folder {"outside file"};
        const Path outside = outside_folder.path() / "outside-target";
        write_file(outside, "mcp bytes");
        std::filesystem::remove(linked.mcp);
        test_links::file_symlink_kind().create(outside, linked.mcp);
        const ManifestVerification escaped =
            verify_install_manifest(linked.directory.path() / "m.json", linked.manifest());
        test_support::expect_true(!escaped.ok && acq_test::contains(escaped.problems.front(), "outside"),
            "a link out of the package is refused");
        std::filesystem::remove(outside);
    });

    // The same when a whole folder of the package is a link (a symbolic link, and on Windows a junction): the
    // programs and a skill folder are reached through it.
    auto folder_number = 0;
    for (const test_links::LinkKind& kind : test_links::directory_links()) {
        test_links::scenario("the package folders reached through a " + kind.name, [&]() -> void {
            const Package linked;
            // A folder of its own, so a run that stopped half way cannot leave a name behind that fails the next
            // run (a leftover "bin" there made the rename below fail with access denied).
            const acq_test::TempDir outside_folder {"outside folder " + std::to_string(++folder_number)};
            const Path outside = outside_folder.path();
            std::filesystem::create_directories(outside / "vidchopper");
            std::filesystem::rename(linked.directory.path() / "bin", outside / "bin");
            std::filesystem::remove_all(linked.directory.path() / "skills" / "vidchopper");
            kind.create(outside / "bin", linked.directory.path() / "bin");
            kind.create(outside / "vidchopper", linked.directory.path() / "skills" / "vidchopper");
            const ManifestVerification escaped =
                verify_install_manifest(linked.directory.path() / "m.json", linked.manifest());
            test_support::expect_true(!escaped.ok, "components reached through a folder link out are refused");
            test_support::expect_true(
                acq_test::contains(escaped.problems.front(), "outside"), "and the problem says why");
            test_support::expect_true(!escaped.cli.has_value() && !escaped.mcp.has_value(), "none is accepted");
            std::filesystem::remove_all(outside);
        });
    }

    const Package skill;
    auto manifest = skill.manifest();
    manifest.skills = {"skills/missing"};
    test_support::expect_true(
        !verify_install_manifest(skill.directory.path() / "m.json", manifest).ok, "a missing skill folder fails");
}

auto building() -> void {
    const Package package;
    const auto executor = [](const ProcessRequest& request) -> ProcessResult {
        test_support::expect_eq(request.arguments, std::vector<std::string> {"--describe"}, "build asks --describe");
        return ProcessResult {.state = ProcessExitState::Success, .standard_output = acq_test::fake_describe("1.4.0")};
    };
    const ManifestBuild build = build_install_manifest(ManifestInputs {.package_root = package.directory.path(),
                                                           .cli = "bin/" + acq_test::exe("VidChopperCLI"),
                                                           .mcp = "bin/" + acq_test::exe("VidChopperMCP"),
                                                           .skills = {"skills/vidchopper"}},
        executor);
    test_support::expect_true(build.manifest.has_value(), "built: " + build.error);
    test_support::expect_true(*build.manifest == package.manifest() || build.manifest->protocol_versions.size() == 3,
        "records what the binary reported");
    test_support::expect_eq(build.manifest->version, std::string {"1.4.0"}, "version comes from --describe");
    test_support::expect_eq(build.manifest->tool_contract_version, 1, "contract version comes from --describe");

    const ManifestBuild outside =
        build_install_manifest(ManifestInputs {.package_root = package.directory.path(), .mcp = "../x"}, executor);
    test_support::expect_true(!outside.manifest.has_value(), "a path outside the package is refused");
    const ManifestBuild empty =
        build_install_manifest(ManifestInputs {.package_root = package.directory.path()}, executor);
    test_support::expect_true(!empty.manifest.has_value(), "no components named");
    const ManifestBuild silent = build_install_manifest(
        ManifestInputs {.package_root = package.directory.path(), .mcp = "bin/" + acq_test::exe("VidChopperMCP")},
        [](const ProcessRequest&) -> ProcessResult {
            return ProcessResult {.state = ProcessExitState::Success, .standard_output = "not json"};
        });
    test_support::expect_true(!silent.manifest.has_value(), "a binary that does not describe itself");
}

} // namespace

auto main() -> int {
    paths();
    round_trip_and_parse();
    verification();
    building();
    return test_links::exit_code();
}
