#pragma once

namespace vidchopper::mcp {

// Output reservations hold one open lock file per path an export will create, for the whole run, so a batch of a
// few thousand clips needs a few thousand descriptors. The default soft limit (256 on macOS) would refuse such a
// batch as "inaccessible: too many open files". This raises the soft limit to what the system allows (capped at
// OPEN_MAX on macOS); it does nothing on Windows, which has no such limit. Returns the soft limit in effect, or 0
// when it is not known.
auto raise_descriptor_limit() -> unsigned long;

} // namespace vidchopper::mcp
