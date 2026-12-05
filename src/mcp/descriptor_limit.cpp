#include "mcp/descriptor_limit.hpp"

#ifndef _WIN32
#include <climits>
#include <sys/resource.h>
#endif

namespace vidchopper::mcp {

#ifdef _WIN32

auto raise_descriptor_limit() -> unsigned long {
    return 0;
}

#else

auto raise_descriptor_limit() -> unsigned long {
    auto limit = rlimit {};
    if (getrlimit(RLIMIT_NOFILE, &limit) != 0) {
        return 0;
    }
    auto target = limit.rlim_max;
#ifdef __APPLE__
    // The kernel refuses a soft limit above OPEN_MAX even when the hard limit is unlimited.
    if (target > static_cast<rlim_t>(OPEN_MAX)) {
        target = static_cast<rlim_t>(OPEN_MAX);
    }
#endif
    if (limit.rlim_cur < target) {
        auto raised = limit;
        raised.rlim_cur = target;
        if (setrlimit(RLIMIT_NOFILE, &raised) == 0) {
            return static_cast<unsigned long>(raised.rlim_cur);
        }
    }
    return static_cast<unsigned long>(limit.rlim_cur);
}

#endif

} // namespace vidchopper::mcp
