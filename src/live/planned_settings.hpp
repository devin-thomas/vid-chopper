#pragma once

#include "core/models.hpp"
#include "live/live_protocol.hpp"

// The settings that decide what the clips of a plan are, as a member of the window's output. The window then makes the
// clips that the agent was shown, whatever the person's own settings are.
namespace vidchopper::live {

[[nodiscard]] auto planned_settings_json(const ExportSettings& settings) -> Json;

// Changes `settings` only when every member is there and in range.
[[nodiscard]] auto apply_planned_settings(const Json& planned, ExportSettings& settings) -> bool;

} // namespace vidchopper::live
