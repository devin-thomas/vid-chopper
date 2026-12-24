#pragma once

#include "core/chapter_history.hpp"
#include "core/types.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What an agent's program and an open window say to each other: one JSON request, one JSON reply.
//
//   {"live": 1, "caller": {"id": "...", "name": "Claude Code"}, "method": "edit", "params": {...}}
//   {"ok": true, "data": {...}}  or  {"ok": false, "error": {"code", "message", "retryable", "details"}}
namespace vidchopper::live {

using Json = nlohmann::json;

// Goes up when a request or reply changes so that an older program would misread it.
inline constexpr auto protocol_version = 1;

namespace code {

inline constexpr auto invalid_request = std::string_view {"INVALID_ARGUMENT"};
inline constexpr auto version_mismatch = std::string_view {"VERSION_MISMATCH"};
inline constexpr auto no_video = std::string_view {"NO_VIDEO"};
// The chapters changed after the revision the request names.
inline constexpr auto conflict = std::string_view {"EDIT_CONFLICT"};
inline constexpr auto invalid_edit = std::string_view {"INVALID_EDIT"};
inline constexpr auto nothing_to_undo = std::string_view {"NOTHING_TO_UNDO"};
inline constexpr auto exporting = std::string_view {"EXPORTING"};
inline constexpr auto unsaved_changes = std::string_view {"UNSAVED_CHANGES"};
inline constexpr auto person_busy = std::string_view {"PERSON_BUSY"};
inline constexpr auto window_busy = std::string_view {"WINDOW_BUSY"};
inline constexpr auto stopped = std::string_view {"AGENTS_STOPPED"};
inline constexpr auto open_failed = std::string_view {"PROBE_FAILED"};
inline constexpr auto too_many_waiting = std::string_view {"QUEUE_FULL"};

} // namespace code

struct Failure {
    std::string code;
    std::string message;
    bool retryable {false};
    Json details;
};

[[nodiscard]] auto success_reply(Json data) -> std::string;
[[nodiscard]] auto failure_reply(const Failure& failure) -> std::string;
// A JSON line that is always valid UTF-8.
[[nodiscard]] auto to_line(const Json& value) -> std::string;

[[nodiscard]] auto chapter_id_text(ChapterId id) -> std::string;
[[nodiscard]] auto parse_chapter_id(std::string_view text) -> std::optional<ChapterId>;

struct ParsedOperations {
    std::vector<ChapterOperation> operations;
    // For each operation, the place in the request it came from.
    std::vector<size_t> sources;
    std::string error;
};

// The operations of an edit request:
//   {"op":"rename","id":"c3","name":"Demo"}
//   {"op":"move","id":"c3","start":"00:01:00.000","end":"00:02:00.000"}   one of the two is enough
//   {"op":"split","at":"00:01:30.000","name":"Second half"}               the name is optional
//   {"op":"remove","id":"c3"}
//   {"op":"add","name":"Outro","start":"...","end":"..."}
//   {"op":"replace","chapters":[{"name":"...","start":"...","end":"..."}]}
[[nodiscard]] auto parse_operations(const Json& operations) -> ParsedOperations;

[[nodiscard]] auto chapter_json(const ChapterSegment& chapter, ChapterId id) -> Json;

} // namespace vidchopper::live
