#pragma once

#include <string>
#include <vector>

namespace vidchopper {

// The process's own arguments as UTF-8 text, program name first. On Windows main() receives them in the active code
// page, and a name outside that page arrives damaged (and is not valid UTF-8), so the process's wide command line is
// parsed and converted instead. Elsewhere the arguments already are bytes, taken as they are.
[[nodiscard]] auto utf8_process_arguments(int argc, char** argv) -> std::vector<std::string>;

} // namespace vidchopper
