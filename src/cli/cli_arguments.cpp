#include "cli/cli_arguments.hpp"

#include "core/path_utils.hpp"

#include <charconv>
#include <cstddef>
#include <limits>
#include <string_view>
#include <system_error>
#include <utility>

namespace vidchopper {

namespace {

using TokenList = std::vector<std::string>;

constexpr auto command_chop = std::string_view {"chop"};
constexpr auto flag_help = std::string_view {"--help"};
constexpr auto short_flag_help = std::string_view {"-h"};
constexpr auto flag_version = std::string_view {"--version"};
constexpr auto flag_dry_run = std::string_view {"--dry-run"};
constexpr auto flag_config = std::string_view {"--config"};
constexpr auto flag_config_path = std::string_view {"--config-path"};
constexpr auto flag_portable = std::string_view {"--portable"};
constexpr auto flag_embedded = std::string_view {"--embedded"};
constexpr auto flag_use_gui_config = std::string_view {"--use-gui-config"};
constexpr auto flag_stop_on_first_error = std::string_view {"--stop-on-first-error"};
constexpr auto flag_crf = std::string_view {"--crf"};
constexpr auto flag_cq = std::string_view {"--cq"};
constexpr auto flag_preset = std::string_view {"--preset"};
constexpr auto flag_threads = std::string_view {"--threads"};
constexpr auto flag_aggregate_json = std::string_view {"--aggregate-json"};
constexpr auto flag_aggregate_csv = std::string_view {"--aggregate-csv"};

[[nodiscard]] auto success(CliArguments arguments) -> CliParseResult {
    return CliParseResult {
        .success = true,
        .arguments = std::move(arguments),
    };
}

[[nodiscard]] auto failure(std::string message) -> CliParseResult {
    return CliParseResult {
        .error_message = std::move(message),
    };
}

[[nodiscard]] auto parse_unsigned_value(const std::string_view text) -> std::optional<u16> {
    if (text.empty()) {
        return std::nullopt;
    }

    auto value = u32 {0};
    const char* const first = text.data();
    const char* const last = text.data() + text.size();
    const std::from_chars_result result = std::from_chars(first, last, value);
    if (result.ec != std::errc {} || result.ptr != last || value > std::numeric_limits<u16>::max()) {
        return std::nullopt;
    }

    return static_cast<u16>(value);
}

[[nodiscard]] auto parse_u8_value(const std::string_view text, const u8 maximum) -> std::optional<u8> {
    const std::optional<u16> parsed = parse_unsigned_value(text);
    if (!parsed.has_value() || *parsed > maximum) {
        return std::nullopt;
    }

    return static_cast<u8>(*parsed);
}

[[nodiscard]] auto is_flag(const std::string_view token) -> bool {
    return token.starts_with('-');
}

[[nodiscard]] auto next_value(const TokenList& tokens, const size_t index) -> std::optional<std::string_view> {
    const auto next_index = size_t {index + 1};
    if (next_index >= tokens.size() || is_flag(tokens[next_index])) {
        return std::nullopt;
    }

    return std::string_view {tokens[next_index]};
}

[[nodiscard]] auto append_positional(CliArguments& arguments, const Path& path) -> bool {
    if (arguments.input_paths.empty()) {
        arguments.input_paths.emplace_back(path);
        return true;
    }

    if (arguments.config_paths.empty()) {
        arguments.config_paths.emplace_back(path);
        return true;
    }

    return false;
}

} // namespace

auto CliParseResult::ok() const noexcept -> bool {
    return success;
}

auto parse_cli_arguments(const std::vector<std::string>& tokens) -> CliParseResult {
    auto arguments = CliArguments {};

    if (tokens.empty()) {
        return success(arguments);
    }

    auto index = size_t {0};
    const auto first_token = std::string_view {tokens[index]};
    if (first_token == flag_help || first_token == short_flag_help) {
        return success(arguments);
    }
    if (first_token == flag_version) {
        arguments.command = CliCommand::Version;
        return success(arguments);
    }

    if (first_token == command_chop) {
        arguments.command = CliCommand::Chop;
        ++index;
    } else {
        arguments.command = CliCommand::Chop;
    }

    for (; index < tokens.size(); ++index) {
        const auto token = std::string_view {tokens[index]};

        if (token == flag_help || token == short_flag_help) {
            arguments.command = CliCommand::Help;
            return success(arguments);
        }

        if (token == flag_dry_run) {
            arguments.dry_run = true;
            continue;
        }

        if (token == flag_portable) {
            arguments.portable_config = true;
            continue;
        }

        if (token == flag_config || token == flag_config_path) {
            const std::optional<std::string_view> value = next_value(tokens, index);
            if (!value.has_value()) {
                return failure("Missing value for " + std::string {token} + ".");
            }

            arguments.settings_path = path_from_utf8(*value);
            ++index;
            continue;
        }

        if (token == flag_embedded) {
            arguments.use_embedded_chapters = true;
            continue;
        }

        if (token == flag_use_gui_config) {
            arguments.use_gui_config = true;
            continue;
        }

        if (token == flag_stop_on_first_error) {
            arguments.stop_on_first_error = true;
            continue;
        }

        if (token == flag_crf || token == flag_cq || token == flag_threads || token == flag_preset
            || token == flag_aggregate_json || token == flag_aggregate_csv) {
            const std::optional<std::string_view> value = next_value(tokens, index);
            if (!value.has_value()) {
                return failure("Missing value for " + std::string {token} + ".");
            }

            if (token == flag_preset) {
                arguments.preset = std::string {*value};
                ++index;
                continue;
            }

            if (token == flag_aggregate_json) {
                arguments.aggregate_json_path = path_from_utf8(*value);
                ++index;
                continue;
            }

            if (token == flag_aggregate_csv) {
                arguments.aggregate_csv_path = path_from_utf8(*value);
                ++index;
                continue;
            }

            const u8 maximum = token == flag_threads ? std::numeric_limits<u8>::max() : u8 {51};
            const std::optional<u8> parsed = parse_u8_value(*value, maximum);
            if (!parsed.has_value()) {
                return failure("Invalid numeric value for " + std::string {token} + ".");
            }

            if (token == flag_crf) {
                arguments.crf = *parsed;
            } else if (token == flag_cq) {
                arguments.cq = *parsed;
            } else {
                arguments.threads = *parsed;
            }

            ++index;
            continue;
        }

        if (is_flag(token)) {
            return failure("Unknown option: " + std::string {token});
        }

        if (!append_positional(arguments, path_from_utf8(token))) {
            return failure("Too many positional arguments. Expected an input video and one chapter config.");
        }
    }

    if (arguments.use_embedded_chapters && !arguments.config_paths.empty()) {
        return failure("Choose exactly one chapter source: a chapter config or --embedded.");
    }

    return success(std::move(arguments));
}

auto cli_usage() -> std::string {
    return "Usage:\n"
           "  VidChopperCLI.exe <input-video> <chapters.json|chapters.yaml> [options]\n"
           "  VidChopperCLI.exe <input-video> --embedded [options]\n"
           "  VidChopperCLI.exe chop <input-video> <chapters.json|chapters.yaml> [options]\n"
           "\n"
           "Phase 1 options:\n"
           "  --embedded             Explicitly use chapters embedded in each input video.\n"
           "  --dry-run              Print the planned work without exporting.\n"
           "  --config <path>        Use this file as the sole CLI settings store.\n"
           "  --config-path <path>   Alias for --config.\n"
           "  --portable             Use the deterministic settings sidecar beside the executable.\n"
           "  --crf <0-51>           Override x264 CRF for this run.\n"
           "  --cq <0-51>            Override NVENC CQ for this run.\n"
           "  --preset <name>        Override encoder preset for this run.\n"
           "  --threads <0-255>      Override ffmpeg thread count for this run.\n"
           "  --aggregate-json <path> Write one aggregate JSON manifest after the batch.\n"
           "  --aggregate-csv <path>  Write one aggregate CSV manifest after the batch.\n"
           "  --stop-on-first-error  Stop batch execution after the first failed item.\n"
           "  --use-gui-config       Explicitly read VidChopper.ini in addition to VidChopperCLI.ini.\n"
           "  --version              Show the VidChopper CLI version.\n"
           "  -h, --help             Show this help text.\n"
           "\n"
           "Connecting an AI agent:\n"
           "  VidChopperCLI.exe agent status|register|unregister|manifest\n"
           "                         Find this install and add its MCP server to Claude Code, Claude Desktop or\n"
           "                         Codex. Prints JSON; see docs/agent-connection.md.\n"
           "\n"
           "Configuration note:\n"
           "  CLI preferences live in VidChopperCLI.ini. GUI settings are never read unless\n"
           "  --use-gui-config is passed. Use --config or --portable for an explicit store.\n";
}

} // namespace vidchopper
