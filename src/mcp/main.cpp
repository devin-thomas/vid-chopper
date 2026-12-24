#include "acquisition/agent_command.hpp"
#include "acquisition/install_discovery.hpp"
#include "core/path_utils.hpp"
#include "core/process_arguments.hpp"
#include "mcp/app.hpp"
#include "mcp/inspection_tools.hpp"
#include "mcp/log.hpp"
#include "mcp/run_registry.hpp"
#include "mcp/run_tools.hpp"
#include "mcp/server.hpp"
#include "mcp/shutdown_signals.hpp"
#include "mcp/stdio_channel.hpp"
#include "mcp/window_tools.hpp"
#include "services/child_containment.hpp"

#include <charconv>
#include <cstddef>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace vidchopper;
using namespace vidchopper::mcp;

namespace {

constexpr auto usage_text =
    std::string_view {"Usage: VidChopperMCP [options]\n"
                      "\n"
                      "Runs the VidChopper MCP server over stdio: one JSON-RPC message per line on stdin and stdout.\n"
                      "Diagnostics go to stderr.\n"
                      "\n"
                      "Options:\n"
                      "  --version              Print the version and exit.\n"
                      "  --describe             Print a JSON descriptor of the server and its tools, then exit.\n"
                      "  --config <path>        Read CLI settings from this file instead of the native location.\n"
                      "  --config-path <path>   Alias for --config.\n"
                      "  --portable             Read CLI settings from the sidecar beside the executable.\n"
                      "  --log-level <level>    quiet, error, info (default) or debug.\n"
                      "  --help                 Print this help and exit.\n"
                      "\n"
                      "Agent setup (starts no server; run `VidChopperMCP agent` for the subcommands):\n"
                      "  agent status           Report the install, FFmpeg and each agent client as JSON.\n"
                      "  agent register         Add this server to Claude Code, Claude Desktop or Codex.\n"};

struct Options {
    bool show_version {false};
    bool show_describe {false};
    bool show_help {false};
    ConfigPathOptions config;
    LogLevel log_level {LogLevel::Info};
    size_t max_concurrent_exports {mcp::default_active_runs};
    std::string error;
};

[[nodiscard]] auto parse_options(const std::vector<std::string>& arguments) -> Options {
    auto options = Options {};
    for (auto index = size_t {0}; index < arguments.size(); ++index) {
        const std::string& argument = arguments[index];
        const auto value_after = [&]() -> std::optional<std::string> {
            if (index + 1 >= arguments.size()) {
                options.error = argument + " needs a value.";
                return std::nullopt;
            }
            ++index;
            return arguments[index];
        };

        if (argument == "--version") {
            options.show_version = true;
        } else if (argument == "--describe") {
            options.show_describe = true;
        } else if (argument == "--help" || argument == "-h") {
            options.show_help = true;
        } else if (argument == "--portable") {
            options.config.portable = true;
        } else if (argument == "--config" || argument == "--config-path") {
            if (const std::optional<std::string> value = value_after(); value.has_value()) {
                options.config.explicit_path = path_from_utf8(*value);
            }
        } else if (argument == "--max-concurrent-exports") {
            if (const std::optional<std::string> value = value_after(); value.has_value()) {
                auto parsed = size_t {0};
                const auto [end, code] = std::from_chars(value->data(), value->data() + value->size(), parsed);
                if (code != std::errc {} || end != value->data() + value->size() || parsed < minimum_active_runs
                    || parsed > maximum_active_runs) {
                    options.error = std::format("--max-concurrent-exports must be a whole number from {} to {}.",
                        minimum_active_runs,
                        maximum_active_runs);
                } else {
                    options.max_concurrent_exports = parsed;
                }
            }
        } else if (argument == "--log-level") {
            if (const std::optional<std::string> value = value_after(); value.has_value()) {
                const std::optional<LogLevel> level = parse_log_level(*value);
                if (level.has_value()) {
                    options.log_level = *level;
                } else {
                    options.error = "--log-level must be quiet, error, info or debug.";
                }
            }
        } else {
            options.error = "Unknown option: " + argument;
        }
        if (!options.error.empty()) {
            break;
        }
    }
    if (options.error.empty() && options.config.explicit_path.has_value() && options.config.portable) {
        options.error = "--config and --portable cannot be combined.";
    }
    return options;
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    const std::vector<std::string> process_arguments = utf8_process_arguments(argc, argv);
    auto arguments = std::vector<std::string> {};
    if (process_arguments.size() > 1) {
        arguments.assign(process_arguments.begin() + 1, process_arguments.end());
    }
    const Path program = process_arguments.empty() ? Path {} : path_from_utf8(process_arguments.front());

    // `VidChopperMCP agent ...` discovers the installation and registers it with agent clients; it starts no server.
    if (is_agent_command(arguments)) {
        const Path executable = program;
        return static_cast<int>(run_agent_command(arguments,
            AgentCommandContext {.discovery = current_discovery_environment(executable),
                .clients = current_client_environment(),
                .output = std::cout,
                .error_output = std::cerr}));
    }

    const Options options = parse_options(arguments);
    if (!options.error.empty()) {
        std::cerr << options.error << "\n\n" << usage_text;
        return 2;
    }
    if (options.show_help) {
        std::cout << usage_text;
        return 0;
    }

    const auto version = std::string {VIDCHOPPER_DISPLAY_VERSION};
    if (options.show_version) {
        std::cout << "VidChopperMCP " << version << "\n";
        return 0;
    }

    // Before any thread exists: the POSIX guardian that keeps ffmpeg from outliving a killed server is forked here.
    // A tool listing (--describe) starts no process and needs none.
    const ContainmentStatus containment = options.show_describe ? ContainmentStatus {} : install_child_containment();

    const auto limits = ServerLimits {};
    auto context = std::make_shared<ToolContext>();
    context->executable_path = program;
    context->config_options = options.config;
    context->product_version = version;
    context->limits = ReportedLimits {
        .maximum_message_bytes = limits.maximum_line_bytes,
        .concurrent_tool_calls = limits.worker_count,
        .pending_tool_calls = limits.maximum_pending_calls,
    };
    context->runs =
        std::make_shared<RunRegistry>(RunLimits {.active = options.max_concurrent_exports}, context->process_executor);
    context->find_app = [program]() -> std::optional<Path> { return find_desktop_app(program); };
    auto registry = ToolRegistry {};
    register_all_tools(registry, context);

    if (options.show_describe) {
        std::cout << describe_server(registry, version).dump(2) << "\n";
        return 0;
    }

    std::optional<ProtocolChannel> channel = ProtocolChannel::open_isolated();
    if (!channel.has_value()) {
        std::cerr << "vidchopper-mcp: could not open standard input and output.\n";
        return 1;
    }
    auto logger = Logger {options.log_level, stderr_sink()};
    logger.log(LogLevel::Info, "vidchopper-mcp " + version + " ready on stdio.");
    logger.log(LogLevel::Info,
        std::format("vidchopper-mcp: child containment {}: {}",
            containment_method_name(containment.method),
            containment.detail.empty() ? std::string {"not active"} : containment.detail));
    // A termination request cancels every run and reaps ffmpeg before the process ends. Input ending does the same
    // below, after the server loop returns.
    if (!watch_for_shutdown_signals([runs = context->runs]() -> void { runs->shutdown(); })) {
        logger.log(LogLevel::Error, "vidchopper-mcp: could not watch for termination signals.");
    }

    auto reader = LineReader {[&channel](char* const buffer, const size_t capacity) -> std::ptrdiff_t {
                                  return channel->read_chunk(buffer, capacity);
                              },
        limits.maximum_line_bytes};
    auto writer = LineWriter {[&channel](const std::string_view bytes) -> bool { return channel->write_bytes(bytes); }};
    auto server = Server {registry, make_server_identity(version), limits, logger};
    server.set_input_closed_handler([runs = context->runs]() -> void { runs->shutdown(); });
    server.set_client_handler([windows = context->windows](const std::string& client) -> void {
        windows->set_name(agent_display_name(client));
    });
    const int exit_code = server.serve(reader, writer);
    // End of input: stop accepting exports, cancel what is queued or running, and wait until every ffmpeg process
    // has been stopped and reaped. Clips that were already finished stay where they are.
    context->runs->shutdown();
    logger.log(LogLevel::Info, "vidchopper-mcp: all exports stopped.");
    return exit_code;
}
