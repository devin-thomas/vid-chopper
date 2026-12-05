#include "cli/cli_app.hpp"

#include "core/path_utils.hpp"
#include "core/process_arguments.hpp"

#include <cstddef>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using namespace vidchopper;

auto main(int argc, char* argv[]) -> int {
    const std::vector<std::string> process_arguments = utf8_process_arguments(argc, argv);
    auto arguments = std::vector<std::string> {};
    if (process_arguments.size() > 1) {
        arguments.assign(process_arguments.begin() + 1, process_arguments.end());
    }

    const auto request = CliRunRequest {
        .arguments = std::move(arguments),
        .executable_path = process_arguments.empty() ? Path {} : path_from_utf8(process_arguments.front()),
        .output = std::cout,
        .error_output = std::cerr,
    };

    return static_cast<int>(run_cli(request));
}
