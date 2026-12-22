#pragma once

#include "core/path_utils.hpp"
#include "core/types.hpp"
#include "test_support.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#else
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// Helpers for tests that start copies of their own executable as separate processes.
namespace test_process_support {

using vidchopper::Path;

[[nodiscard]] inline auto executable_path() -> Path {
#ifdef _WIN32
    auto buffer = std::wstring(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    return Path {buffer};
#elif defined(__APPLE__)
    auto size = uint32_t {0};
    static_cast<void>(_NSGetExecutablePath(nullptr, &size));
    auto buffer = std::vector<char>(size);
    const int status = _NSGetExecutablePath(buffer.data(), &size);
    test_support::expect_eq(status, 0, "test executable path should be available");
    return Path {buffer.data()};
#else
    auto buffer = std::array<char, 4096> {};
    const ssize_t length = ::readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
    test_support::expect_true(length > 0, "test executable path should be available");
    buffer[static_cast<size_t>(length)] = '\0';
    return Path {buffer.data()};
#endif
}

[[nodiscard]] inline auto read_file(const Path& path) -> std::string {
    auto stream = std::ifstream {path, std::ios::binary};
    auto content = std::ostringstream {};
    content << stream.rdbuf();
    return content.str();
}

inline auto write_file(const Path& path, const std::string& content) -> void {
    std::filesystem::create_directories(path.parent_path());
    auto stream = std::ofstream {path, std::ios::binary | std::ios::trunc};
    stream << content;
}

// Waits until the file has content: a file another process is writing exists before its text does.
[[nodiscard]] inline auto wait_for_file(const Path& path, const std::chrono::milliseconds limit) -> bool {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline) {
        auto error = std::error_code {};
        if (std::filesystem::exists(path, error) && std::filesystem::file_size(path, error) > 0 && !error) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }
    return false;
}

// Names (not paths) in a directory, sorted, for "nothing else was left behind" checks.
[[nodiscard]] inline auto list_names(const Path& directory) -> std::vector<std::string> {
    auto names = std::vector<std::string> {};
    auto error = std::error_code {};
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        names.push_back(vidchopper::path_to_utf8(entry.path().filename()));
    }
    std::sort(names.begin(), names.end());
    return names;
}

} // namespace test_process_support
