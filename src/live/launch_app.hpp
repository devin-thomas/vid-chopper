#pragma once

#include "core/types.hpp"

#include <string>
#include <vector>

namespace vidchopper::live {

struct LaunchResult {
    bool started {false};
    // False when the window may close together with the agent that opened it.
    bool independent {true};
    std::string error;
};

// Starts the desktop app on its own: it keeps running when the agent's program ends, and it does not take the
// keyboard. `app` is the app's program, also inside an .app bundle.
[[nodiscard]] auto launch_app(const Path& app, const std::vector<std::string>& arguments) -> LaunchResult;

} // namespace vidchopper::live
