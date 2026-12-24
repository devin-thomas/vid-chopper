// End to end: the real VidChopperMCP and VidChopperCLI executables run the `agent` commands against a throwaway
// home folder. Discovery, the real stdio handshake and the Claude Desktop configuration edit are all real; only
// the home folder and the client's configuration folder are fake.
#include "acquisition_test_support.hpp"
#include "packaged_executables.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef VIDCHOPPER_MCP_EXECUTABLE
#error "VIDCHOPPER_MCP_EXECUTABLE must name the VidChopperMCP executable"
#endif
#ifndef VIDCHOPPER_CLI_EXECUTABLE
#error "VIDCHOPPER_CLI_EXECUTABLE must name the VidChopperCLI executable"
#endif

using namespace vidchopper;
using acq_test::contains;
using acq_test::Json;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

auto set_home(const Path& home, const Path& roaming) -> void {
#ifdef _WIN32
    // The wide variants keep the non-ASCII characters of the throwaway folder names.
    _wputenv_s(L"USERPROFILE", home.c_str());
    _wputenv_s(L"APPDATA", roaming.c_str());
    _wputenv_s(L"LOCALAPPDATA", (home / "AppData" / "Local").c_str());
#else
    setenv("HOME", path_to_utf8(home).c_str(), 1);
    // On Linux this variable wins over HOME, and some machines set it.
    unsetenv("XDG_CONFIG_HOME");
    static_cast<void>(roaming);
#endif
}

[[nodiscard]] auto desktop_config(const Path& home, const Path& roaming) -> Path {
#if defined(_WIN32)
    static_cast<void>(home);
    return roaming / "Claude" / "claude_desktop_config.json";
#elif defined(__APPLE__)
    static_cast<void>(roaming);
    return home / "Library" / "Application Support" / "Claude" / "claude_desktop_config.json";
#else
    static_cast<void>(roaming);
    return home / ".config" / "Claude" / "claude_desktop_config.json";
#endif
}

struct Output {
    ProcessResult process;
    Json json;
};

[[nodiscard]] auto run(const Path& executable, std::vector<std::string> arguments) -> Output {
    auto output = Output {};
    auto described = std::string {};
    for (const std::string& argument : arguments) {
        described += " " + argument;
    }
    output.process = run_process(ProcessRequest {.executable = executable,
        .arguments = std::move(arguments),
        .timeout = std::chrono::seconds {60},
        .stdout_limit_bytes = 4 * 1024 * 1024});
    output.json = Json::parse(output.process.standard_output, nullptr, false);
    test_support::expect_true(!output.json.is_discarded(),
        "standard output is one JSON document: " + output.process.standard_output + output.process.standard_error + " ("
            + path_to_utf8(executable) + described + ", exit code " + std::to_string(output.process.exit_code) + ")");
    return output;
}

} // namespace

auto main() -> int {
    const Path mcp = test_support::executable_under_test(VIDCHOPPER_MCP_EXECUTABLE, "VIDCHOPPER_PACKAGED_MCP");
    const Path cli = test_support::executable_under_test(VIDCHOPPER_CLI_EXECUTABLE, "VIDCHOPPER_PACKAGED_CLI");
    acq_test::TempDir directory {"e2e"};
    const Path home = directory.path() / "home";
    const Path roaming = home / "AppData" / "Roaming";
    std::filesystem::create_directories(home);
    set_home(home, roaming);
    const Path config = desktop_config(home, roaming);
    const std::string original = "{\n  \"globalShortcut\": \"Ctrl+Space\"\n}\n";
    write_file(config, original);

    // The real server describes itself, and the CLI finds it from its own folder.
    const Output status = run(cli, {"agent", "status"});
    test_support::expect_eq(status.process.exit_code, 0, "status exits 0");
    const Json& data = status.json["data"];
    test_support::expect_true(data["installation"]["found"].get<bool>(),
        "the build folder is found from the running executable: " + status.process.standard_output);
    const Json& selected = data["installation"]["selected"];
    test_support::expect_true(
        selected["usable"].get<bool>() && selected["mcp"]["found"].get<bool>() && selected["cli"]["found"].get<bool>(),
        "both executables are usable");
    test_support::expect_eq(selected["found_by"].get<std::string>(),
        std::string {"running_executable"},
        "found beside the running executable");
    test_support::expect_eq(
        selected["version"].get<std::string>(), std::string {VIDCHOPPER_DISPLAY_VERSION}, "the version both report");
    test_support::expect_true(!data["next_step"].get<std::string>().empty(), "the next step is stated");

    // The same command through the MCP executable.
    const Output via_mcp = run(mcp, {"agent", "status"});
    test_support::expect_true(
        via_mcp.json["data"]["installation"]["found"].get<bool>(), "VidChopperMCP agent status finds the install too");

    // A dry run shows the exact diff and changes nothing.
    const Output preview = run(mcp, {"agent", "register", "--client", "claude-desktop", "--dry-run"});
    test_support::expect_eq(preview.process.exit_code, 0, "dry run exits 0: " + preview.process.standard_output);
    test_support::expect_eq(
        preview.json["data"]["outcome"].get<std::string>(), std::string {"would_register"}, "would register");
    test_support::expect_true(
        contains(preview.json["data"]["diff"].get<std::string>(), "\"vidchopper\""), "with a diff");
    test_support::expect_eq(read_file(config), original, "nothing written");

    // The real registration: the real server starts, completes the handshake and lists its tools.
    const Output done = run(cli, {"agent", "register", "--client", "claude-desktop"});
    test_support::expect_eq(done.process.exit_code, 0, "register exits 0: " + done.process.standard_output);
    const Json& registered = done.json["data"];
    test_support::expect_eq(registered["outcome"].get<std::string>(), std::string {"registered"}, "registered");
    test_support::expect_true(registered["verification"]["ok"].get<bool>(), "the handshake was verified");
    test_support::expect_eq(
        registered["verification"]["server"].get<std::string>(), std::string {"vidchopper-mcp"}, "server name");
    const auto& tools = registered["verification"]["tools"];
    test_support::expect_true(tools.size() >= 7 && std::ranges::find(tools, "get_capabilities") != tools.end(),
        "the tool list includes get_capabilities");
    const Json written = Json::parse(read_file(config));
    test_support::expect_eq(
        written["globalShortcut"].get<std::string>(), std::string {"Ctrl+Space"}, "the other setting is intact");
    test_support::expect_true(written["mcpServers"].contains("vidchopper"), "the entry exists");
    const Path registered_command = path_from_utf8(written["mcpServers"]["vidchopper"]["command"].get<std::string>());
    test_support::expect_true(
        std::filesystem::equivalent(registered_command, mcp), "and starts the server that was verified");

    const Output again = run(cli, {"agent", "register", "--client", "claude-desktop"});
    test_support::expect_eq(again.json["data"]["outcome"].get<std::string>(), std::string {"unchanged"}, "idempotent");

    const Output removed = run(cli, {"agent", "unregister", "--client", "claude-desktop"});
    test_support::expect_eq(removed.json["data"]["outcome"].get<std::string>(), std::string {"removed"}, "removed");
    test_support::expect_true(
        !Json::parse(read_file(config))["mcpServers"].contains("vidchopper"), "the entry is gone");
    test_support::expect_eq(Json::parse(read_file(config))["globalShortcut"].get<std::string>(),
        std::string {"Ctrl+Space"},
        "and the rest is still there");

    // A manifest generated for the build folder is read back and verified by discovery.
    const Path package = directory.path() / "package";
    std::filesystem::create_directories(package);
    std::filesystem::copy_file(mcp, package / mcp.filename());
    std::filesystem::copy_file(cli, package / cli.filename());
#ifdef _WIN32
    // The executables load their runtime libraries from their own folder, as the release package ships them.
    for (const auto& entry : std::filesystem::directory_iterator {cli.parent_path()}) {
        if (entry.path().extension() == ".dll") {
            std::filesystem::copy_file(entry.path(), package / entry.path().filename());
        }
    }
#else
    std::filesystem::permissions(
        package / mcp.filename(), std::filesystem::perms::owner_all, std::filesystem::perm_options::add);
    std::filesystem::permissions(
        package / cli.filename(), std::filesystem::perms::owner_all, std::filesystem::perm_options::add);
#endif
    const Output manifest = run(cli,
        {"agent",
            "manifest",
            "--root",
            path_to_utf8(package),
            "--mcp",
            path_to_utf8(mcp.filename()),
            "--cli",
            path_to_utf8(cli.filename())});
    test_support::expect_eq(manifest.process.exit_code, 0, "manifest exits 0");
    write_file(package / "vidchopper-install.json", manifest.json.dump(2));
    const Output verified = run(package / mcp.filename(), {"agent", "status"});
    const Json& installed = verified.json["data"]["installation"]["selected"];
    test_support::expect_eq(
        installed["integrity"].get<std::string>(), std::string {"verified"}, "the generated manifest verifies");
    // Changing a byte of the server makes it fail the check and stops it from being used.
    {
        auto stream = std::ofstream {package / mcp.filename(), std::ios::binary | std::ios::app};
        stream << "x";
    }
    const Output tampered = run(package / cli.filename(), {"agent", "status", "--search", path_to_utf8(package)});
    test_support::expect_true(!tampered.json["data"]["installation"]["found"].get<bool>()
            || tampered.json["data"]["installation"]["selected"]["root"]
                != path_to_utf8(std::filesystem::canonical(package)),
        "a modified install is not selected");
    return 0;
}
