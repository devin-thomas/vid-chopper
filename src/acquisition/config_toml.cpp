#include "acquisition/config_text.hpp"

#include <algorithm>
#include <cstddef>
#include <cctype>
#include <cstdint>
#include <format>

namespace vidchopper {

namespace {

[[nodiscard]] auto detect_line_ending(const std::string_view text) -> std::string {
    return text.find("\r\n") != std::string_view::npos ? std::string {"\r\n"} : std::string {"\n"};
}

[[nodiscard]] auto is_blank(const std::string_view text) -> bool {
    return std::ranges::all_of(text, [](const char character) -> bool {
        return character == ' ' || character == '\t' || character == '\r' || character == '\n';
    });
}

enum class StringState : u8 {
    None = 0,
    Basic = 1,
    Literal = 2,
    MultiBasic = 3,
    MultiLiteral = 4,
};

// One physical line and what the scanner knew when the line began.
struct TomlLine {
    size_t begin {0};
    size_t end {0};
    std::string_view content;
    // The line starts a statement or header (it is not inside a multi-line string or an unfinished array).
    bool starts_statement {false};
};

[[nodiscard]] auto split_lines(
    const std::string_view text, bool* ended_inside_value = nullptr) -> std::vector<TomlLine> {
    auto lines = std::vector<TomlLine> {};
    auto state = StringState {StringState::None};
    auto depth = size_t {0};
    size_t begin = 0;
    while (begin < text.size()) {
        size_t end = text.find('\n', begin);
        end = end == std::string_view::npos ? text.size() : end + 1;
        auto line = TomlLine {.begin = begin, .end = end, .content = text.substr(begin, end - begin)};
        line.starts_statement = state == StringState::None && depth == 0;
        for (auto index = size_t {0}; index < line.content.size(); ++index) {
            const char character = line.content[index];
            const std::string_view rest = line.content.substr(index);
            if (state == StringState::MultiBasic) {
                if (character == '\\') {
                    ++index;
                } else if (rest.starts_with("\"\"\"")) {
                    state = StringState::None;
                    index += 2;
                }
            } else if (state == StringState::MultiLiteral) {
                if (rest.starts_with("'''")) {
                    state = StringState::None;
                    index += 2;
                }
            } else if (state == StringState::Basic) {
                if (character == '\\') {
                    ++index;
                } else if (character == '"') {
                    state = StringState::None;
                }
            } else if (state == StringState::Literal) {
                if (character == '\'') {
                    state = StringState::None;
                }
            } else if (character == '#') {
                break;
            } else if (rest.starts_with("\"\"\"")) {
                state = StringState::MultiBasic;
                index += 2;
            } else if (rest.starts_with("'''")) {
                state = StringState::MultiLiteral;
                index += 2;
            } else if (character == '"') {
                state = StringState::Basic;
            } else if (character == '\'') {
                state = StringState::Literal;
            } else if (line.starts_statement && index == 0 && character == '[') {
                // A header's brackets are balanced on its own line; nothing to track.
            } else if (character == '[' || character == '{') {
                ++depth;
            } else if ((character == ']' || character == '}') && depth > 0) {
                --depth;
            }
        }
        // A single-line string never continues onto the next line.
        if (state == StringState::Basic || state == StringState::Literal) {
            state = StringState::None;
        }
        lines.push_back(line);
        begin = end;
    }
    if (ended_inside_value != nullptr) {
        *ended_inside_value = state != StringState::None || depth != 0;
    }
    return lines;
}

// Keys: bare (A-Za-z0-9_-) or quoted, separated by dots. Returns the parts and the offset just past the key.
struct KeyParse {
    std::vector<std::string> parts;
    size_t end {0};
    bool ok {false};
};

[[nodiscard]] auto skip_inline_space(const std::string_view text, size_t position) -> size_t {
    while (position < text.size() && (text[position] == ' ' || text[position] == '\t')) {
        ++position;
    }
    return position;
}

[[nodiscard]] auto parse_basic_string(const std::string_view text, size_t& position) -> std::optional<std::string>;
[[nodiscard]] auto parse_literal_string(const std::string_view text, size_t& position) -> std::optional<std::string>;

[[nodiscard]] auto parse_key(const std::string_view text, size_t position) -> KeyParse {
    auto result = KeyParse {};
    while (true) {
        position = skip_inline_space(text, position);
        if (position >= text.size()) {
            return result;
        }
        if (text[position] == '"') {
            const std::optional<std::string> part = parse_basic_string(text, position);
            if (!part.has_value()) {
                return result;
            }
            result.parts.push_back(*part);
        } else if (text[position] == '\'') {
            const std::optional<std::string> part = parse_literal_string(text, position);
            if (!part.has_value()) {
                return result;
            }
            result.parts.push_back(*part);
        } else {
            const size_t begin = position;
            while (position < text.size()
                && (std::isalnum(static_cast<unsigned char>(text[position])) != 0 || text[position] == '_'
                    || text[position] == '-')) {
                ++position;
            }
            if (position == begin) {
                return result;
            }
            result.parts.emplace_back(text.substr(begin, position - begin));
        }
        position = skip_inline_space(text, position);
        if (position < text.size() && text[position] == '.') {
            ++position;
            continue;
        }
        result.end = position;
        result.ok = true;
        return result;
    }
}

auto append_utf8(std::string& output, const std::uint32_t code_point) -> void {
    if (code_point < 0x80) {
        output.push_back(static_cast<char>(code_point));
    } else if (code_point < 0x800) {
        output.push_back(static_cast<char>(0xC0 | (code_point >> 6)));
        output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    } else if (code_point < 0x10000) {
        output.push_back(static_cast<char>(0xE0 | (code_point >> 12)));
        output.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    } else {
        output.push_back(static_cast<char>(0xF0 | (code_point >> 18)));
        output.push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
}

[[nodiscard]] auto parse_basic_string(const std::string_view text, size_t& position) -> std::optional<std::string> {
    auto value = std::string {};
    ++position;
    while (position < text.size()) {
        const char character = text[position];
        if (character == '"') {
            ++position;
            return value;
        }
        if (character == '\n') {
            return std::nullopt;
        }
        if (character != '\\') {
            value.push_back(character);
            ++position;
            continue;
        }
        if (position + 1 >= text.size()) {
            return std::nullopt;
        }
        const char escape = text[position + 1];
        position += 2;
        const std::string_view simple_escapes = "btnfr\"\\";
        const std::string_view simple_values = "\b\t\n\f\r\"\\";
        if (const size_t found = simple_escapes.find(escape); found != std::string_view::npos) {
            value.push_back(simple_values[found]);
        } else if (escape == 'u' || escape == 'U') {
            const size_t digits = escape == 'u' ? size_t {4} : size_t {8};
            if (position + digits > text.size()) {
                return std::nullopt;
            }
            auto code_point = std::uint32_t {0};
            for (auto index = size_t {0}; index < digits; ++index) {
                const char digit = text[position + index];
                code_point <<= 4;
                if (digit >= '0' && digit <= '9') {
                    code_point |= static_cast<std::uint32_t>(digit - '0');
                } else if (digit >= 'a' && digit <= 'f') {
                    code_point |= static_cast<std::uint32_t>(digit - 'a' + 10);
                } else if (digit >= 'A' && digit <= 'F') {
                    code_point |= static_cast<std::uint32_t>(digit - 'A' + 10);
                } else {
                    return std::nullopt;
                }
            }
            position += digits;
            append_utf8(value, code_point);
        } else {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

[[nodiscard]] auto parse_literal_string(const std::string_view text, size_t& position) -> std::optional<std::string> {
    const size_t close = text.find('\'', position + 1);
    if (close == std::string_view::npos
        || text.substr(position, close - position).find('\n') != std::string_view::npos) {
        return std::nullopt;
    }
    auto value = std::string {text.substr(position + 1, close - position - 1)};
    position = close + 1;
    return value;
}

// An array of strings, possibly over several lines, with comments between the elements.
[[nodiscard]] auto parse_string_array(
    const std::string_view text, size_t position) -> std::optional<std::vector<std::string>> {
    auto values = std::vector<std::string> {};
    position = skip_inline_space(text, position);
    if (position >= text.size() || text[position] != '[') {
        return std::nullopt;
    }
    ++position;
    while (position < text.size()) {
        const char character = text[position];
        if (character == ' ' || character == '\t' || character == '\r' || character == '\n' || character == ',') {
            ++position;
        } else if (character == '#') {
            const size_t newline = text.find('\n', position);
            position = newline == std::string_view::npos ? text.size() : newline + 1;
        } else if (character == ']') {
            return values;
        } else if (character == '"') {
            std::optional<std::string> value = parse_basic_string(text, position);
            if (!value.has_value()) {
                return std::nullopt;
            }
            values.push_back(std::move(*value));
        } else if (character == '\'') {
            std::optional<std::string> value = parse_literal_string(text, position);
            if (!value.has_value()) {
                return std::nullopt;
            }
            values.push_back(std::move(*value));
        } else {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

struct TomlStatement {
    bool is_header {false};
    // Header path, or the key path of a `key = value` line.
    std::vector<std::string> path;
    size_t value_offset {0};
};

[[nodiscard]] auto parse_statement(const std::string_view line) -> std::optional<TomlStatement> {
    const size_t first = skip_inline_space(line, 0);
    if (first >= line.size() || line[first] == '#' || line[first] == '\r' || line[first] == '\n') {
        return std::nullopt;
    }
    auto statement = TomlStatement {};
    if (line[first] == '[') {
        statement.is_header = true;
        const bool array_table = first + 1 < line.size() && line[first + 1] == '[';
        const KeyParse key = parse_key(line, first + (array_table ? 2 : 1));
        if (key.ok) {
            statement.path = key.parts;
        }
        return statement;
    }
    const KeyParse key = parse_key(line, first);
    if (!key.ok) {
        return std::nullopt;
    }
    const size_t equals = skip_inline_space(line, key.end);
    if (equals >= line.size() || line[equals] != '=') {
        return std::nullopt;
    }
    statement.path = key.parts;
    statement.value_offset = equals + 1;
    return statement;
}

struct EntryRange {
    size_t begin {0};
    size_t end {0};
};

struct TomlScan {
    TomlServerLookup lookup;
    std::vector<EntryRange> ranges;
};

[[nodiscard]] auto scan_toml(const std::string_view text, const std::string_view name) -> TomlScan {
    auto scan = TomlScan {};
    const std::vector<TomlLine> lines = split_lines(text, &scan.lookup.malformed);
    auto table = std::vector<std::string> {};
    auto in_entry_range = false;
    auto in_entry_table = false;
    auto last_content_end = size_t {0};
    for (const TomlLine& line : lines) {
        if (!line.starts_statement) {
            if (in_entry_range && !is_blank(line.content)) {
                last_content_end = line.end;
            }
            continue;
        }
        const std::optional<TomlStatement> statement = parse_statement(line.content);
        if (!statement.has_value()) {
            continue;
        }
        if (statement->is_header) {
            if (in_entry_range) {
                scan.ranges.back().end = last_content_end;
                in_entry_range = false;
            }
            table = statement->path;
            in_entry_table = table.size() >= 2 && table[0] == "mcp_servers" && table[1] == name;
            if (in_entry_table) {
                scan.lookup.found = true;
                scan.ranges.push_back(EntryRange {.begin = line.begin, .end = line.end});
                in_entry_range = true;
            }
            last_content_end = line.end;
            continue;
        }
        auto full = table;
        full.insert(full.end(), statement->path.begin(), statement->path.end());
        if (in_entry_table && table.size() == 2 && statement->path.size() == 1) {
            const std::string_view value_text = line.content.substr(statement->value_offset);
            if (statement->path[0] == "command") {
                size_t position = skip_inline_space(value_text, 0);
                std::optional<std::string> command;
                if (position < value_text.size() && value_text[position] == '"') {
                    command = parse_basic_string(value_text, position);
                } else if (position < value_text.size() && value_text[position] == '\'') {
                    command = parse_literal_string(value_text, position);
                }
                if (command.has_value()) {
                    scan.lookup.command = std::move(*command);
                    scan.lookup.has_command = true;
                }
            } else if (statement->path[0] == "args") {
                const std::string_view rest = text.substr(line.begin + statement->value_offset);
                std::optional<std::vector<std::string>> args = parse_string_array(rest, 0);
                if (args.has_value()) {
                    scan.lookup.args = std::move(*args);
                }
            }
        } else if (!in_entry_table && full.size() >= 2 && full[0] == "mcp_servers" && full[1] == name) {
            scan.lookup.unsupported_shape = true;
        } else if (!in_entry_table && full.size() == 1 && full[0] == "mcp_servers"
            && line.content.find(name) != std::string_view::npos) {
            scan.lookup.unsupported_shape = true;
        }
        if (in_entry_range && !is_blank(line.content)) {
            last_content_end = line.end;
        }
    }
    if (in_entry_range) {
        scan.ranges.back().end = last_content_end;
    }
    return scan;
}

} // namespace

auto toml_string(const std::string_view value) -> std::string {
    const bool plain = std::ranges::none_of(value, [](const char character) -> bool {
        return character == '\'' || character == '\n' || character == '\r'
            || (static_cast<unsigned char>(character) < 0x20 && character != '\t') || character == 0x7F;
    });
    if (plain) {
        return "'" + std::string {value} + "'";
    }
    auto text = std::string {"\""};
    for (const char character : value) {
        if (character == '"') {
            text += "\\\"";
        } else if (character == '\\') {
            text += "\\\\";
        } else if (character == '\n') {
            text += "\\n";
        } else if (character == '\r') {
            text += "\\r";
        } else if (character == '\t') {
            text += "\\t";
        } else if (static_cast<unsigned char>(character) < 0x20 || character == 0x7F) {
            text += std::format("\\u{:04X}", static_cast<unsigned>(static_cast<unsigned char>(character)));
        } else {
            text.push_back(character);
        }
    }
    text.push_back('"');
    return text;
}

auto toml_lookup_server(const std::string_view text, const std::string_view name) -> TomlServerLookup {
    return scan_toml(text, name).lookup;
}

auto toml_append_server(const std::string_view text,
    const std::string_view name,
    const std::string_view command,
    const std::vector<std::string>& args) -> TextEditResult {
    const std::string eol = detect_line_ending(text);
    auto result = std::string {text};
    if (!result.empty() && result.back() != '\n') {
        result += eol;
    }
    const bool separated = result.empty() || result.ends_with("\n\n") || result.ends_with("\r\n\r\n");
    if (!separated) {
        result += eol;
    }
    result += "[mcp_servers."
        + (name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")
                    == std::string_view::npos
                ? std::string {name}
                : toml_string(name))
        + "]" + eol;
    result += "command = " + toml_string(command) + eol;
    result += "args = [";
    for (auto index = size_t {0}; index < args.size(); ++index) {
        result += (index == 0 ? "" : ", ") + toml_string(args[index]);
    }
    result += "]" + eol;
    return TextEditResult {.ok = true, .text = std::move(result)};
}

auto toml_remove_server(const std::string_view text, const std::string_view name) -> TextEditResult {
    const TomlScan scan = scan_toml(text, name);
    if (!scan.lookup.found || scan.lookup.unsupported_shape) {
        return TextEditResult {.error = "The entry is not a plain [mcp_servers.<name>] table."};
    }
    auto result = std::string {text};
    // Back to front so earlier offsets stay valid.
    for (auto index = scan.ranges.size(); index > 0; --index) {
        const EntryRange& range = scan.ranges[index - 1];
        // Also remove the blank lines that separated this table from the next one.
        auto end = range.end;
        while (end < result.size()) {
            const size_t newline = result.find('\n', end);
            const size_t next = newline == std::string::npos ? result.size() : newline + 1;
            if (!is_blank(std::string_view {result}.substr(end, next - end))) {
                break;
            }
            end = next;
        }
        auto begin = range.begin;
        // The block ended the file: drop the one blank line that separated it from what came before.
        if (end >= result.size() && begin >= 2) {
            const std::string_view before = std::string_view {result}.substr(0, begin);
            if (before.ends_with("\n\n") || before.ends_with("\r\n\r\n")) {
                begin -= before.ends_with("\r\n\r\n") ? size_t {2} : size_t {1};
            }
        }
        result.erase(begin, end - begin);
    }
    return TextEditResult {.ok = true, .text = std::move(result)};
}

auto unified_diff(const std::string_view before,
    const std::string_view after,
    const std::string_view before_label,
    const std::string_view after_label) -> std::string {
    if (before == after) {
        return {};
    }
    const auto split = [](const std::string_view text) -> std::vector<std::string_view> {
        auto lines = std::vector<std::string_view> {};
        size_t begin = 0;
        while (begin < text.size()) {
            const size_t newline = text.find('\n', begin);
            const size_t end = newline == std::string_view::npos ? text.size() : newline + 1;
            lines.push_back(text.substr(begin, end - begin));
            begin = end;
        }
        return lines;
    };
    const std::vector<std::string_view> old_lines = split(before);
    const std::vector<std::string_view> new_lines = split(after);
    auto prefix = size_t {0};
    while (prefix < old_lines.size() && prefix < new_lines.size() && old_lines[prefix] == new_lines[prefix]) {
        ++prefix;
    }
    auto suffix = size_t {0};
    while (suffix < old_lines.size() - prefix && suffix < new_lines.size() - prefix
        && old_lines[old_lines.size() - 1 - suffix] == new_lines[new_lines.size() - 1 - suffix]) {
        ++suffix;
    }
    constexpr auto context = size_t {3};
    const size_t lead = prefix < context ? prefix : context;
    const size_t trail = suffix < context ? suffix : context;
    const size_t first = prefix - lead;
    const size_t removed = old_lines.size() - prefix - suffix;
    const size_t added = new_lines.size() - prefix - suffix;
    const size_t old_count = lead + removed + trail;
    const size_t new_count = lead + added + trail;
    const auto start = [](const size_t index, const size_t count) -> size_t { return count == 0 ? index : index + 1; };

    auto text = std::format("--- {}\n+++ {}\n@@ -{},{} +{},{} @@\n",
        before_label,
        after_label,
        start(first, old_count),
        old_count,
        start(first, new_count),
        new_count);
    const auto emit = [&text](const char marker, const std::string_view line) -> void {
        text.push_back(marker);
        text += line;
        if (line.empty() || line.back() != '\n') {
            text += "\n\\ No newline at end of file\n";
        }
    };
    for (auto index = first; index < prefix; ++index) {
        emit(' ', old_lines[index]);
    }
    for (auto index = prefix; index < prefix + removed; ++index) {
        emit('-', old_lines[index]);
    }
    for (auto index = prefix; index < prefix + added; ++index) {
        emit('+', new_lines[index]);
    }
    for (auto index = old_lines.size() - suffix; index < old_lines.size() - suffix + trail; ++index) {
        emit(' ', old_lines[index]);
    }
    return text;
}

} // namespace vidchopper
