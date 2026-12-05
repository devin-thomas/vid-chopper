#include "acquisition/agent_command.hpp"
#include "acquisition_test_support.hpp"

#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

using namespace vidchopper;
using acq_test::contains;
using acq_test::Json;
using acq_test::World;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

struct Run {
    AgentExitCode code {AgentExitCode::Success};
    Json json;
    std::string error_text;
    std::string raw;
};

[[nodiscard]] auto run(World& world, std::vector<std::string> arguments) -> Run {
    arguments.insert(arguments.begin(), "agent");
    auto output = std::ostringstream {};
    auto errors = std::ostringstream {};
    auto result = Run {};
    result.code = run_agent_command(arguments,
        AgentCommandContext {.discovery = world.discovery_environment(),
            .clients = world.client_environment(),
            .output = output,
            .error_output = errors});
    result.raw = output.str();
    result.json = Json::parse(result.raw, nullptr, false);
    test_support::expect_true(!result.json.is_discarded(), "standard output is one JSON document: " + result.raw);
    result.error_text = errors.str();
    return result;
}

auto install_bundle(const World& world) -> Path {
    const Path app = world.home / "Applications" / "VidChopper.app";
    acq_test::make_executable(app / "Contents" / "MacOS" / "VidChopperMCP", "mcp bytes");
    acq_test::make_executable(app / "Contents" / "MacOS" / "VidChopperCLI", "cli bytes");
    return app / "Contents" / "MacOS" / "VidChopperMCP";
}

auto usage_errors() -> void {
    World world;
    test_support::expect_true(
        is_agent_command({"agent", "status"}) && !is_agent_command({"chop"}) && !is_agent_command({}),
        "the group is selected by its first word");
    // Only the bare word selects the group, so an input folder that happens to be named agent stays reachable by any
    // spelling that is not the bare word: with a folder, an extension, or after chop.
    for (const std::vector<std::string>& arguments :
        std::vector<std::vector<std::string>> {{"./agent", "chapters.json"},
            {".\agent", "chapters.json"},
            {"/videos/agent", "chapters.json"},
            {"C:\videos\agent", "chapters.json"},
            {"agent.mp4", "chapters.json"},
            {"Agent", "chapters.json"},
            {"chop", "agent", "chapters.json"}}) {
        test_support::expect_true(!is_agent_command(arguments),
            "an input path that is not the bare word `agent` is a file: " + arguments.front());
    }
    for (const std::vector<std::string>& arguments : std::vector<std::vector<std::string>> {{},
             {"nonsense"},
             {"register"},
             {"register", "--client", "vscode"},
             {"status", "--bogus"},
             {"manifest"},
             {"register", "--client"},
             {"register", "--client", "codex", "--scope", "project"}}) {
        const Run result = run(world, arguments);
        test_support::expect_true(result.code == AgentExitCode::NotDone && !result.json["ok"].get<bool>(), "refused");
        test_support::expect_eq(
            result.json["error"]["code"].get<std::string>(), std::string {"INVALID_ARGUMENT"}, "code");
        test_support::expect_true(contains(result.error_text, "agent status"), "usage goes to standard error");
    }
    const Run scope = run(world, {"register", "--client", "codex", "--scope", "local"});
    test_support::expect_true(
        contains(scope.json["error"]["message"].get<std::string>(), "per-user tool"), "the scope refusal says why");
    const Run user_scope = run(world, {"register", "--client", "codex", "--scope", "user", "--dry-run"});
    test_support::expect_true(user_scope.json["error"]["code"] != "INVALID_ARGUMENT", "--scope user is accepted");
}

auto status_reports_everything() -> void {
    World world;
    const Path mcp = install_bundle(world);
    world.add_fake_client("claude");
    write_file(world.desktop_json(), "{}");
    const Run result = run(world, {"status"});
    test_support::expect_true(result.code == AgentExitCode::Success && result.json["ok"].get<bool>(), "ok");
    const Json& data = result.json["data"];
    test_support::expect_true(data["installation"]["found"].get<bool>(), "install found");
    test_support::expect_eq(
        data["installation"]["selected"]["version"].get<std::string>(), std::string {"1.4.0"}, "version");
    test_support::expect_eq(
        data["installation"]["selected"]["mcp"]["path"].get<std::string>(), path_to_utf8(mcp), "path of the server");
    test_support::expect_true(
        data["media_tools"]["ready"].get<bool>() && data["media_tools"]["ffmpeg"]["version"] == "7.1.2",
        "FFmpeg state");
    test_support::expect_eq(data["clients"].size(), size_t {3}, "three clients");
    test_support::expect_eq(data["clients"][0]["name"].get<std::string>(), std::string {"claude-code"}, "first client");
    test_support::expect_true(data["clients"][0]["installed"].get<bool>() && data["clients"][1]["installed"].get<bool>()
            && !data["clients"][2]["installed"].get<bool>(),
        "which clients exist");
    test_support::expect_eq(
        data["clients"][0]["entry"].get<std::string>(), std::string {"absent"}, "not registered yet");
    test_support::expect_true(contains(data["next_step"].get<std::string>(), "agent register --client claude-code"),
        "the next step names the command");
    test_support::expect_true(world.commands().empty(), "status runs no client command that changes anything");
    test_support::expect_true(!std::filesystem::exists(world.claude_json()), "and writes nothing");
}

auto status_without_an_install() -> void {
    World world;
    const Run result = run(world, {"status"});
    test_support::expect_true(result.code == AgentExitCode::Success, "status itself succeeds");
    test_support::expect_true(!result.json["data"]["installation"]["found"].get<bool>(), "nothing found");
    test_support::expect_true(
        contains(result.json["data"]["next_step"].get<std::string>(), "No VidChopper install"), "and says what to do");
}

auto register_dry_run_then_real() -> void {
    World world;
    const Path mcp = install_bundle(world);
    write_file(world.desktop_json(), "{\n  \"mcpServers\": {}\n}\n");

    const Run preview = run(world, {"register", "--client", "claude-desktop", "--dry-run"});
    test_support::expect_true(preview.code == AgentExitCode::Success, "dry run: " + preview.raw);
    test_support::expect_eq(
        preview.json["data"]["outcome"].get<std::string>(), std::string {"would_register"}, "outcome");
    test_support::expect_true(contains(preview.json["data"]["diff"].get<std::string>(), "+    \"vidchopper\": {"),
        "the diff is in the output: " + preview.raw);
    test_support::expect_eq(
        read_file(world.desktop_json()), std::string {"{\n  \"mcpServers\": {}\n}\n"}, "nothing written");

    const Run done = run(world, {"register", "--client", "claude-desktop"});
    test_support::expect_true(done.code == AgentExitCode::Success, "register: " + done.raw);
    const Json& data = done.json["data"];
    test_support::expect_eq(data["outcome"].get<std::string>(), std::string {"registered"}, "outcome");
    test_support::expect_eq(data["scope"].get<std::string>(), std::string {"user"}, "scope");
    test_support::expect_true(data["restart_required"].get<bool>(), "restart");
    test_support::expect_true(data["verification"]["ok"].get<bool>() && data["verification"]["tools"].size() == 4,
        "the verified handshake and tool list are in the result");
    test_support::expect_eq(data["entry"]["command"].get<std::string>(), path_to_utf8(mcp), "entry");
    test_support::expect_true(done.json["warnings"].is_array(), "the envelope has warnings");

    const Run again = run(world, {"register", "--client", "claude-desktop"});
    test_support::expect_true(again.code == AgentExitCode::Success && again.json["data"]["outcome"] == "unchanged",
        "unchanged the second time");

    // The status now sees the registration, and a different install of VidChopper is not mistaken for it.
    const Run status = run(world, {"status"});
    test_support::expect_eq(
        status.json["data"]["clients"][1]["entry"].get<std::string>(), std::string {"identical"}, "status sees it");

    const Run removed = run(world, {"unregister", "--client", "claude-desktop"});
    test_support::expect_true(
        removed.code == AgentExitCode::Success && removed.json["data"]["outcome"] == "removed", "removed");
    test_support::expect_eq(
        read_file(world.desktop_json()), std::string {"{\n  \"mcpServers\": {\n  }\n}\n"}, "only the entry went");
}

auto failures_and_exit_codes() -> void {
    {
        World world;
        const Run result = run(world, {"register", "--client", "claude-desktop"});
        test_support::expect_true(
            result.code == AgentExitCode::NotDone && result.json["error"]["code"] == "INSTALL_NOT_FOUND",
            "no install: not done");
        test_support::expect_true(
            contains(result.json["error"]["next_step"].get<std::string>(), "No VidChopper install"),
            "with a next step");
    }
    {
        World world;
        install_bundle(world);
        const Run result = run(world, {"register", "--client", "codex"});
        test_support::expect_true(
            result.code == AgentExitCode::NotDone && result.json["error"]["code"] == "CLIENT_NOT_INSTALLED",
            "no client: not done");
    }
    {
        World world;
        install_bundle(world);
        write_file(world.desktop_json(), "{\"mcpServers\": {\"vidchopper\": {\"command\": \"/other\"}}}");
        const Run result = run(world, {"register", "--client", "claude-desktop"});
        test_support::expect_true(
            result.code == AgentExitCode::NotDone && result.json["error"]["code"] == "ENTRY_CONFLICT",
            "conflict: not done");
        test_support::expect_true(result.json["error"]["details"]["client"]["existing"]["command"] == "/other",
            "the existing entry is in the details");
    }
    {
        World world;
        install_bundle(world);
        write_file(world.desktop_json(), "{}");
        world.handshake_works = false;
        const Run result = run(world, {"register", "--client", "claude-desktop"});
        test_support::expect_true(
            result.code == AgentExitCode::Failed && result.json["error"]["code"] == "SERVER_UNVERIFIED",
            "a broken server is a failure, not a refusal");
        test_support::expect_eq(read_file(world.desktop_json()), std::string {"{}"}, "and nothing is written");
    }
}

auto prints_a_manifest() -> void {
    World world;
    const Path root = world.dir.path() / "pkg";
    acq_test::make_executable(root / "bin" / "VidChopperMCP", "mcp bytes");
    const Run result = run(world, {"manifest", "--root", path_to_utf8(root), "--mcp", "bin/VidChopperMCP"});
    test_support::expect_true(result.code == AgentExitCode::Success, "manifest: " + result.raw);
    test_support::expect_eq(result.json["manifest_version"].get<int>(), 1, "manifest version");
    test_support::expect_eq(result.json["components"]["mcp"]["path"].get<std::string>(),
        std::string {"bin/VidChopperMCP"},
        "relative path");
    test_support::expect_eq(
        result.json["components"]["mcp"]["sha256"].get<std::string>().size(), size_t {64}, "has a hash");
    test_support::expect_eq(
        result.json["version"].get<std::string>(), std::string {"1.4.0"}, "version from --describe");
    const Run bad = run(world, {"manifest", "--root", path_to_utf8(root), "--mcp", "../x"});
    test_support::expect_true(bad.code == AgentExitCode::NotDone && bad.json["error"]["code"] == "MANIFEST_INVALID",
        "a path outside the package");
}

} // namespace

auto main() -> int {
    usage_errors();
    status_reports_everything();
    status_without_an_install();
    register_dry_run_then_real();
    failures_and_exit_codes();
    prints_a_manifest();
    return 0;
}
