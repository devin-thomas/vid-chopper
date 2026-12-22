#pragma once

#include "acquisition/client_registration.hpp"
#include "acquisition/config_text.hpp"
#include "acquisition/install_discovery.hpp"
#include "core/path_utils.hpp"
#include "services/process_runner.hpp"
#include "test_process_support.hpp"
#include "test_support.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// A fake machine for the acquisition tests: a throwaway home folder, fake agent clients that behave like the
// real command lines (they edit the files the real ones edit) and a fake VidChopper MCP server. The fakes are
// process executors, so nothing outside the temporary folder is touched.
namespace acq_test {

using namespace vidchopper;
using test_process_support::read_file;
using test_process_support::write_file;
using Json = nlohmann::json;

class TempDir final {
public:
    explicit TempDir(const std::string_view label) {
        static std::atomic<std::uint64_t> counter {0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        // The folder name has a space and a non-ASCII character, as real home folders can.
        path_ = std::filesystem::temp_directory_path()
            / path_from_utf8(std::format("vidchopper acq {} {} {} \xC3\xA9", label, stamp, counter++));
        std::filesystem::create_directories(path_);
        auto error = std::error_code {};
        path_ = std::filesystem::canonical(path_, error);
    }
    TempDir(const TempDir&) = delete;
    auto operator=(const TempDir&) -> TempDir& = delete;
    ~TempDir() {
        auto error = std::error_code {};
        std::filesystem::remove_all(path_, error);
    }
    [[nodiscard]] auto path() const -> const Path& {
        return path_;
    }

private:
    Path path_;
};

[[nodiscard]] inline auto contains(const std::string_view text, const std::string_view needle) -> bool {
    return text.find(needle) != std::string_view::npos;
}

inline auto make_executable(const Path& path, const std::string& content = "#!/bin/sh\n") -> void {
    write_file(path, content);
#ifndef _WIN32
    std::filesystem::permissions(path, std::filesystem::perms::owner_all, std::filesystem::perm_options::add);
#endif
}

[[nodiscard]] inline auto exe(const std::string& stem) -> std::string {
#ifdef _WIN32
    return stem + ".exe";
#else
    return stem;
#endif
}

// Every file under a folder with its bytes, so a test can prove that nothing changed or nothing was left behind.
[[nodiscard]] inline auto snapshot(const Path& root) -> std::vector<std::string> {
    auto entries = std::vector<std::string> {};
    auto error = std::error_code {};
    for (const auto& entry : std::filesystem::recursive_directory_iterator {root, error}) {
        entries.push_back(path_to_utf8(entry.path().lexically_relative(root))
            + (entry.is_regular_file(error) ? " = " + read_file(entry.path()) : std::string {" /"}));
    }
    std::ranges::sort(entries);
    return entries;
}

[[nodiscard]] inline auto names_in(const Path& directory) -> std::vector<std::string> {
    return test_process_support::list_names(directory);
}

inline const auto fake_tools =
    std::vector<std::string> {"get_capabilities", "probe_video", "plan_export", "start_export"};

[[nodiscard]] inline auto fake_describe(const std::string& version) -> std::string {
    auto tools = Json::array();
    for (const std::string& name : fake_tools) {
        tools.push_back(Json {{"name", name}});
    }
    return Json {{"name", "vidchopper-mcp"},
        {"product", "VidChopper"},
        {"version", version},
        {"transport", "stdio"},
        {"protocol", {{"current", "2026-07-28"}, {"handshake", {"2025-11-25", "2025-06-18"}}}},
        {"tool_contract_version", 1},
        {"requires", {{"ffmpeg", "6.1 through 9.x"}}},
        {"tools", tools}}
        .dump();
}

// What the fakes do, and what they were asked to do.
struct World {
    TempDir dir {"world"};
    Path home;
    ConfigPlatform platform {ConfigPlatform::MacOS};
    std::string version {"1.4.0"};
    // Fake MCP server.
    bool handshake_works {true};
    std::string server_name {"vidchopper-mcp"};
    // Fake client command lines.
    bool client_command_fails {false};
    bool client_command_clobbers {false};
    std::shared_ptr<std::vector<std::string>> log {std::make_shared<std::vector<std::string>>()};
    std::shared_ptr<std::mutex> lock {std::make_shared<std::mutex>()};

    World() {
        home = dir.path() / "home";
        std::filesystem::create_directories(home);
        make_executable(bin() / path_from_utf8(exe("ffmpeg")));
        make_executable(bin() / path_from_utf8(exe("ffprobe")));
    }

    [[nodiscard]] auto bin() const -> Path {
        return dir.path() / "bin";
    }

    [[nodiscard]] auto commands() const -> std::vector<std::string> {
        const std::lock_guard<std::mutex> guard {*lock};
        auto lines = std::vector<std::string> {};
        for (const std::string& line : *log) {
            // Tool and version probes are noise for the tests that count client commands.
            if (!contains(line, "--version") && !contains(line, "--describe") && !contains(line, "-version")
                && !contains(line, "plutil") && !contains(line, "mcp list") && !line.starts_with("VidChopperMCP")) {
                lines.push_back(line);
            }
        }
        return lines;
    }

    // The fake machine's platform names its programs, wherever the test runs.
    auto add_fake_client(const std::string& stem) const -> void {
        make_executable(bin() / path_from_utf8(platform == ConfigPlatform::Windows ? stem + ".exe" : stem));
    }

    [[nodiscard]] auto claude_json() const -> Path {
        return home / ".claude.json";
    }

    [[nodiscard]] auto codex_toml() const -> Path {
        return home / ".codex" / "config.toml";
    }

    // Windows %APPDATA% and %LOCALAPPDATA% of the fake machine; they are only given to the code under test when the
    // fake machine is a Windows one.
    [[nodiscard]] auto roaming_app_data() const -> Path {
        return home / "AppData" / "Roaming";
    }

    [[nodiscard]] auto local_app_data() const -> Path {
        return home / "AppData" / "Local";
    }

    [[nodiscard]] auto desktop_json() const -> Path {
        if (platform == ConfigPlatform::Windows) {
            return roaming_app_data() / "Claude" / "claude_desktop_config.json";
        }
        if (platform == ConfigPlatform::Linux) {
            return home / ".config" / "Claude" / "claude_desktop_config.json";
        }
        return home / "Library" / "Application Support" / "Claude" / "claude_desktop_config.json";
    }

    [[nodiscard]] auto mcp_path() const -> Path {
        return dir.path() / "install" / path_from_utf8(exe("VidChopperMCP"));
    }

    auto install_mcp() const -> Path {
        make_executable(mcp_path());
        return mcp_path();
    }

    // The packaged macOS layout that install discovery finds without being told where it is.
    auto install_bundle() const -> Path {
        const Path app = home / "Applications" / "VidChopper.app" / "Contents" / "MacOS";
        make_executable(app / "VidChopperCLI", "cli bytes");
        make_executable(app / "VidChopperMCP", "mcp bytes");
        return app / "VidChopperMCP";
    }

    // The standard install of the fake machine's platform, as install discovery finds it without being told where it
    // is: the app bundle on a Mac, the extracted ZIP folder under %LOCALAPPDATA%\Programs on Windows, and what the
    // archive's install.sh puts in ~/.local/bin on Linux.
    auto install_package() const -> Path {
        if (platform == ConfigPlatform::MacOS) {
            return install_bundle();
        }
        if (platform == ConfigPlatform::Linux) {
            const Path folder = home / ".local" / "bin";
            make_executable(folder / "vidchopper", "cli bytes");
            make_executable(folder / "vidchopper-mcp", "mcp bytes");
            return folder / "vidchopper-mcp";
        }
        const Path folder = local_app_data() / "Programs" / "VidChopper";
        make_executable(folder / "VidChopperCLI.exe", "cli bytes");
        make_executable(folder / "VidChopperMCP.exe", "mcp bytes");
        make_executable(folder / "VidChopper.exe", "gui bytes");
        return folder / "VidChopperMCP.exe";
    }

    // Claude Desktop counts as installed once it has created its configuration folder.
    auto add_claude_desktop() const -> void {
        std::filesystem::create_directories(desktop_json().parent_path());
    }

    [[nodiscard]] auto descriptor() const -> McpDescriptor {
        return *parse_mcp_descriptor(fake_describe(version));
    }

    [[nodiscard]] auto client_environment() const -> ClientEnvironment {
        auto environment = ClientEnvironment {};
        environment.platform = platform;
        environment.home = home;
        if (platform == ConfigPlatform::Windows) {
            environment.roaming_app_data = roaming_app_data();
            environment.local_app_data = local_app_data();
        }
        environment.path_directories = {bin()};
        environment.application_directories = {home / "Applications"};
        environment.executor = executor();
        environment.client_version = version;
        return environment;
    }

    [[nodiscard]] auto discovery_environment() const -> DiscoveryEnvironment {
        auto environment = DiscoveryEnvironment {};
        environment.platform = platform;
        environment.home = home;
        if (platform == ConfigPlatform::Windows) {
            environment.local_app_data = local_app_data();
        }
        environment.path_directories = {bin()};
        environment.application_directories = {home / "Applications"};
        environment.media_tool_path = path_to_utf8(bin());
        environment.executor = executor();
        return environment;
    }

    [[nodiscard]] auto executor() const -> ProcessExecutor {
        const World* self = this;
        return [self](const ProcessRequest& request) -> ProcessResult { return self->run(request); };
    }

private:
    [[nodiscard]] auto run(const ProcessRequest& request) const -> ProcessResult {
        auto name = path_to_utf8(request.executable.filename());
        // The fake machine is a Mac. When the test runs on Windows a program name may still carry ".exe".
        if (name.ends_with(".exe")) {
            name.resize(name.size() - 4);
        }
        auto line = name;
        for (const std::string& argument : request.arguments) {
            line += " " + argument;
        }
        {
            const std::lock_guard<std::mutex> guard {*lock};
            log->push_back(line);
        }
        const auto success = [](std::string out, std::string err = {}) -> ProcessResult {
            return ProcessResult {.state = ProcessExitState::Success,
                .standard_output = std::move(out),
                .standard_error = std::move(err)};
        };
        const auto failure = [](std::string err) -> ProcessResult {
            return ProcessResult {
                .state = ProcessExitState::NonzeroExit, .exit_code = 1, .standard_error = std::move(err)};
        };
        const auto& args = request.arguments;
        if (name == "ffmpeg" || name == "ffprobe") {
            return success({}, name.substr(0, name.find('.')) + " version 7.1.2");
        }
        if (name == "VidChopperMCP" || name == "vidchopper-mcp") {
            return run_mcp(request, args);
        }
        if (name == "VidChopperCLI" || name == "vidchopper") {
            return args == std::vector<std::string> {"--version"} ? success("VidChopperCLI " + version + "\n")
                                                                  : failure("unsupported");
        }
        if (name == "claude") {
            return run_claude(args, success, failure);
        }
        if (name == "codex") {
            return run_codex(args, success, failure);
        }
        if (name == "plutil") {
            return success("1.2.3\n");
        }
        return failure("unknown fake executable " + name);
    }

    [[nodiscard]] auto run_mcp(
        const ProcessRequest& request, const std::vector<std::string>& args) const -> ProcessResult {
        if (args == std::vector<std::string> {"--version"}) {
            return ProcessResult {
                .state = ProcessExitState::Success, .standard_output = "VidChopperMCP " + version + "\n"};
        }
        if (args == std::vector<std::string> {"--describe"}) {
            return ProcessResult {.state = ProcessExitState::Success, .standard_output = fake_describe(version)};
        }
        if (!args.empty() || request.standard_input_file.empty()) {
            return ProcessResult {.state = ProcessExitState::NonzeroExit, .exit_code = 2};
        }
        if (!handshake_works) {
            return ProcessResult {.state = ProcessExitState::NonzeroExit, .exit_code = 1, .standard_error = "boom"};
        }
        const std::string input = read_file(request.standard_input_file);
        auto output = std::string {};
        if (contains(input, "\"method\":\"initialize\"")) {
            output += Json {{"jsonrpc", "2.0"},
                          {"id", 1},
                          {"result",
                              {{"protocolVersion", "2025-11-25"},
                                  {"capabilities", {{"tools", Json::object()}}},
                                  {"serverInfo", {{"name", server_name}, {"version", version}}}}}}
                          .dump()
                + "\n";
        }
        if (contains(input, "\"method\":\"tools/list\"")) {
            auto tools = Json::array();
            for (const std::string& tool : fake_tools) {
                tools.push_back(Json {{"name", tool}});
            }
            output += Json {{"jsonrpc", "2.0"}, {"id", 2}, {"result", {{"tools", tools}}}}.dump() + "\n";
        }
        return ProcessResult {.state = ProcessExitState::Success, .standard_output = output};
    }

    template <typename Success, typename Failure>
    [[nodiscard]] auto run_claude(
        const std::vector<std::string>& args, const Success& success, const Failure& failure) const -> ProcessResult {
        if (args == std::vector<std::string> {"--version"}) {
            return success("2.1.323 (Claude Code)\n");
        }
        if (client_command_fails) {
            return failure("claude: simulated failure");
        }
        auto document = Json::object();
        if (std::filesystem::exists(claude_json())) {
            document = Json::parse(read_file(claude_json()));
        }
        if (args.size() >= 7 && args[0] == "mcp" && args[1] == "add" && args[2] == "--scope" && args[3] == "user"
            && args[5] == "--") {
            if (document.contains("mcpServers") && document["mcpServers"].contains(args[4])) {
                return failure("MCP server " + args[4] + " already exists in user config");
            }
            auto launch =
                Json {{"type", "stdio"}, {"command", args[6]}, {"args", Json::array()}, {"env", Json::object()}};
            for (auto index = size_t {7}; index < args.size(); ++index) {
                launch["args"].push_back(args[index]);
            }
            document["mcpServers"][args[4]] = launch;
            if (client_command_clobbers && document["mcpServers"].contains("other")) {
                document["mcpServers"].erase("other");
            }
            write_file(claude_json(), document.dump(2));
            return success("Added stdio MCP server\n");
        }
        if (args.size() == 5 && args[0] == "mcp" && args[1] == "remove" && args[2] == "--scope" && args[3] == "user") {
            if (!document.contains("mcpServers") || !document["mcpServers"].contains(args[4])) {
                return failure("No MCP server found");
            }
            document["mcpServers"].erase(args[4]);
            write_file(claude_json(), document.dump(2));
            return success("Removed\n");
        }
        return failure("claude: unexpected arguments");
    }

    template <typename Success, typename Failure>
    [[nodiscard]] auto run_codex(
        const std::vector<std::string>& args, const Success& success, const Failure& failure) const -> ProcessResult {
        if (args == std::vector<std::string> {"--version"}) {
            return success("codex-cli 0.171.0\n");
        }
        if (client_command_fails) {
            return failure("codex: simulated failure");
        }
        const std::string text = std::filesystem::exists(codex_toml()) ? read_file(codex_toml()) : std::string {};
        if (args.size() >= 5 && args[0] == "mcp" && args[1] == "add" && args[3] == "--") {
            // The real command rewrites the file and drops inline comments; the fake does the same.
            auto cleaned = std::string {};
            auto stream = std::istringstream {text};
            auto row = std::string {};
            while (std::getline(stream, row)) {
                const auto hash = row.find("  #");
                cleaned += (hash == std::string::npos ? row : row.substr(0, hash)) + "\n";
            }
            const auto appended =
                toml_append_server(cleaned, args[2], args[4], std::vector<std::string> {args.begin() + 5, args.end()});
            write_file(codex_toml(), appended.text);
            return success("Added global MCP server\n");
        }
        if (args.size() == 3 && args[0] == "mcp" && args[1] == "remove") {
            const auto removed = toml_remove_server(text, args[2]);
            if (!removed.ok) {
                return failure("No MCP server named");
            }
            write_file(codex_toml(), removed.text);
            return success("Removed global MCP server\n");
        }
        if (args == std::vector<std::string> {"mcp", "list", "--json"}) {
            auto servers = Json::array();
            auto stream = std::istringstream {text};
            auto row = std::string {};
            while (std::getline(stream, row)) {
                if (row.starts_with("[mcp_servers.") && row.find(".", 13) == std::string::npos) {
                    servers.push_back(Json {{"name", row.substr(13, row.find(']') - 13)}});
                }
            }
            return success("WARNING: fake\n" + servers.dump());
        }
        return failure("codex: unexpected arguments");
    }
};

} // namespace acq_test
