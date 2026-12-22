#pragma once

#include "core/types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

enum class CliCommand : u8 {
    Chop = 0,
    Help = 1,
    Version = 2,
};

struct CliArguments {
    CliCommand command {CliCommand::Help};
    std::vector<Path> input_paths;
    std::vector<Path> config_paths;
    std::optional<Path> settings_path;
    std::optional<u8> crf;
    std::optional<u8> cq;
    std::optional<u8> threads;
    std::optional<Path> aggregate_json_path;
    std::optional<Path> aggregate_csv_path;
    std::optional<Path> output_directory;
    std::string preset;
    std::string execution_id;
    bool dry_run {false};
    bool portable_config {false};
    bool use_embedded_chapters {false};
    bool use_gui_config {false};
    bool stop_on_first_error {false};
    // Safe mode: the create-only policy of the shared engine. output_directory, execution_id and json_output are
    // accepted only together with it.
    bool non_destructive {false};
    bool json_output {false};

    [[nodiscard]] auto operator==(const CliArguments&) const -> bool = default;
};

struct CliParseResult {
    bool success {false};
    CliArguments arguments;
    std::string error_message;

    [[nodiscard]] auto ok() const noexcept -> bool;
    [[nodiscard]] auto operator==(const CliParseResult&) const -> bool = default;
};

[[nodiscard]] auto parse_cli_arguments(const std::vector<std::string>& tokens) -> CliParseResult;
[[nodiscard]] auto cli_usage() -> std::string;

// The program's file name on this platform, for text that tells a person what to type.
[[nodiscard]] auto cli_program_name() -> std::string_view;

} // namespace vidchopper
