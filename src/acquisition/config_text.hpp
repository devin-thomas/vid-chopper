#pragma once

#include "core/types.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

// Text-level editing of the client configuration files VidChopper registers itself in. Every edit is a splice of
// the original text, so comments, key order, indentation, line endings and everything else a user or a client
// wrote survive byte for byte. Nothing here touches the disk.

struct TextEditResult {
    bool ok {false};
    std::string text;
    std::string error;
};

// ---- JSON (strict JSON, plus the // and /* */ comments and trailing commas that editors such as VS Code write).

struct JsonMemberLookup {
    // False when the document is not parseable; `error` then says where.
    bool valid {false};
    std::string error;
    // The objects named by the path exist.
    bool parent_exists {false};
    // The path names something that exists but is not an object.
    bool parent_not_object {false};
    bool member_exists {false};
    // The member's value exactly as written (comments inside it included).
    std::string value_text;
};

// Looks up `key` inside the object reached by following `parent_path` from the document's root object. An empty
// or whitespace-only document is valid and has no members. With duplicate keys the last one wins, as in
// JSON.parse.
[[nodiscard]] auto json_lookup_member(
    std::string_view text, const std::vector<std::string>& parent_path, std::string_view key) -> JsonMemberLookup;

// Adds `"key": value` to the object at `parent_path`, creating the objects along the path (or the whole document
// when it is empty) as needed. Fails when the member already exists or the document is not editable.
[[nodiscard]] auto json_insert_member(std::string_view text,
    const std::vector<std::string>& parent_path,
    std::string_view key,
    const nlohmann::ordered_json& value) -> TextEditResult;

// Removes the member and the separator that belonged to it. Fails when it does not exist.
[[nodiscard]] auto json_remove_member(
    std::string_view text, const std::vector<std::string>& parent_path, std::string_view key) -> TextEditResult;

// Parses a member value as it is written, allowing comments and trailing commas.
[[nodiscard]] auto parse_json_tolerant(std::string_view text) -> std::optional<nlohmann::json>;

// ---- TOML (Codex config.toml): the [mcp_servers.<name>] table and its sub-tables.

struct TomlServerLookup {
    bool found {false};
    // The entry is written in a form this editor does not rewrite (dotted keys outside a table, an inline table,
    // or an entry split over unrelated tables). It is then never edited; the caller reports it.
    bool unsupported_shape {false};
    std::string command;
    std::vector<std::string> args;
    bool has_command {false};
    // The file ends inside a multi-line string or an unclosed array or inline table, so it is not valid TOML and
    // a table appended to it would not be read as one.
    bool malformed {false};
};

[[nodiscard]] auto toml_lookup_server(std::string_view text, std::string_view name) -> TomlServerLookup;

// Appends a [mcp_servers.<name>] table at the end of the file.
[[nodiscard]] auto toml_append_server(std::string_view text,
    std::string_view name,
    std::string_view command,
    const std::vector<std::string>& args) -> TextEditResult;

// Removes the [mcp_servers.<name>] table and its sub-tables, and nothing else.
[[nodiscard]] auto toml_remove_server(std::string_view text, std::string_view name) -> TextEditResult;

// The TOML text of one string value: a literal string when it can be, otherwise a basic string with escapes.
[[nodiscard]] auto toml_string(std::string_view value) -> std::string;

// ---- Preview

// A unified diff of two texts that differ in one contiguous region, with three lines of context. Empty when the
// texts are equal.
[[nodiscard]] auto unified_diff(std::string_view before,
    std::string_view after,
    std::string_view before_label,
    std::string_view after_label) -> std::string;

} // namespace vidchopper
