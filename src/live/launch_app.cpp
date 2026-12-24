#include "live/launch_app.hpp"

#include "core/path_utils.hpp"

#include <format>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace vidchopper::live {

#ifdef _WIN32

namespace {

// The rules CommandLineToArgvW reads a command line by.
[[nodiscard]] auto quoted(const std::wstring& argument) -> std::wstring {
    auto result = std::wstring {L"\""};
    auto backslashes = size_t {0};
    for (const wchar_t letter : argument) {
        if (letter == L'\\') {
            ++backslashes;
            continue;
        }
        result.append(letter == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        backslashes = 0;
        result.push_back(letter);
    }
    result.append(backslashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

} // namespace

auto launch_app(const Path& app, const std::vector<std::string>& arguments) -> LaunchResult {
    std::wstring line = quoted(app.wstring());
    for (const std::string& argument : arguments) {
        line += L" " + quoted(path_from_utf8(argument).wstring());
    }
    const auto start = [&app, &line](const DWORD flags) -> bool {
        auto startup = STARTUPINFOW {};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_SHOWNOACTIVATE;
        auto process = PROCESS_INFORMATION {};
        auto writable = std::wstring {line};
        const std::wstring folder = app.parent_path().wstring();
        if (CreateProcessW(app.wstring().c_str(),
                writable.data(),
                nullptr,
                nullptr,
                FALSE,
                flags | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                nullptr,
                folder.c_str(),
                &startup,
                &process)
            == 0) {
            return false;
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return true;
    };
    // The server's own job ends every process in it with the server. The agent's job may not let anything out.
    if (start(CREATE_BREAKAWAY_FROM_JOB)) {
        return LaunchResult {.started = true};
    }
    if (GetLastError() == ERROR_ACCESS_DENIED && start(0)) {
        return LaunchResult {.started = true, .independent = false};
    }
    return LaunchResult {.error = std::format("Windows could not start the app (error {}).", GetLastError())};
}

#else

auto launch_app(const Path& app, const std::vector<std::string>& arguments) -> LaunchResult {
    auto words = std::vector<std::string> {};
#ifdef __APPLE__
    // An app in a bundle is opened the way the Finder does it, except that it stays in the background.
    for (Path folder = app.parent_path(); folder.has_relative_path(); folder = folder.parent_path()) {
        if (folder.extension() == ".app") {
            words = {"/usr/bin/open", "-g", "-n", "-a", path_to_utf8(folder), "--args"};
            break;
        }
    }
#endif
    if (words.empty()) {
        words.push_back(path_to_utf8(app));
    }
    words.insert(words.end(), arguments.begin(), arguments.end());
    auto pointers = std::vector<char*> {};
    for (std::string& word : words) {
        pointers.push_back(word.data());
    }
    pointers.push_back(nullptr);

    // Two forks and a session of its own: the app then belongs to nobody who could take it down.
    const pid_t child = ::fork();
    if (child < 0) {
        return LaunchResult {.error = std::format("The app could not be started: {}.", std::strerror(errno))};
    }
    if (child == 0) {
        ::setsid();
        if (::fork() != 0) {
            ::_exit(0);
        }
        const int nothing = ::open("/dev/null", O_RDWR);
        for (const int stream : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
            ::dup2(nothing, stream);
        }
        ::execv(pointers.front(), pointers.data());
        ::_exit(127);
    }
    auto status = int {0};
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    return LaunchResult {.started = true};
}

#endif

} // namespace vidchopper::live
