#include "core/path_utils.hpp"
#include "mcp/app.hpp"
#include "mcp/inspection_tools.hpp"
#include "mcp/log.hpp"
#include "mcp/server.hpp"
#include "mcp/stdio_channel.hpp"

#include <cstddef>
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
                      "  --help                 Print this help and exit.\n"};

struct Options {
    bool show_version {false};
    bool show_describe {false};
    bool show_help {false};
    ConfigPathOptions config;
    LogLevel log_level {LogLevel::Info};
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
    auto arguments = std::vector<std::string> {};
    arguments.reserve(static_cast<size_t>(argc > 1 ? argc - 1 : 0));
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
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

    const auto limits = ServerLimits {};
    auto context = std::make_shared<ToolContext>();
    context->executable_path = argc > 0 ? path_from_utf8(argv[0]) : Path {};
    context->config_options = options.config;
    context->product_version = version;
    context->limits = ReportedLimits {
        .maximum_message_bytes = limits.maximum_line_bytes,
        .concurrent_tool_calls = limits.worker_count,
        .pending_tool_calls = limits.maximum_pending_calls,
    };
    auto registry = ToolRegistry {};
    register_inspection_tools(registry, context);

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

    auto reader = LineReader {[&channel](char* const buffer, const size_t capacity) -> std::ptrdiff_t {
                                  return channel->read_chunk(buffer, capacity);
                              },
        limits.maximum_line_bytes};
    auto writer = LineWriter {[&channel](const std::string_view bytes) -> bool { return channel->write_bytes(bytes); }};
    auto server = Server {registry, make_server_identity(version), limits, logger};
    return server.serve(reader, writer);
}
