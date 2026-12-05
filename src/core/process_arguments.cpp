#include "core/process_arguments.hpp"

#include "core/path_utils.hpp"

#ifdef _WIN32
#include <Windows.h>
#include <shellapi.h>
#endif

namespace vidchopper {

auto utf8_process_arguments(const int argc, char** const argv) -> std::vector<std::string> {
    auto arguments = std::vector<std::string> {};
#ifdef _WIN32
    static_cast<void>(argc);
    static_cast<void>(argv);
    auto count = 0;
    wchar_t** const wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide != nullptr) {
        for (auto index = 0; index < count; ++index) {
            arguments.push_back(path_to_utf8(Path {wide[index]}));
        }
        LocalFree(wide);
    }
#else
    for (auto index = 0; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
#endif
    return arguments;
}

} // namespace vidchopper
