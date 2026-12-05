#pragma once

#include "core/config_paths.hpp"
#include "core/path_utils.hpp"

namespace test_support {

// The program an end-to-end test starts: the one this build produced or, when the environment variable is set, the
// copy it names. The packaged-candidate qualification points VIDCHOPPER_PACKAGED_MCP and VIDCHOPPER_PACKAGED_CLI at the
// executables of an extracted release package, so the exact packaged bytes are the programs under test.
[[nodiscard]] inline auto executable_under_test(
    const char* const built, const char* const variable) -> vidchopper::Path {
    if (const auto override_path = vidchopper::environment_path(variable); override_path.has_value()) {
        return *override_path;
    }
    return vidchopper::path_from_utf8(built);
}

} // namespace test_support
