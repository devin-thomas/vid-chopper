#include "acquisition/config_text.hpp"

#include <algorithm>
#include <cstddef>
#include <format>

namespace vidchopper {

namespace {

using OrderedJson = nlohmann::ordered_json;

// ---------------------------------------------------------------------------------------------------------------
// Shared helpers

[[nodiscard]] auto detect_line_ending(const std::string_view text) -> std::string {
    return text.find("\r\n") != std::string_view::npos ? std::string {"\r\n"} : std::string {"\n"};
}

[[nodiscard]] auto is_space(const char character) -> bool {
    return character == ' ' || character == '\t' || character == '\r' || character == '\n';
}

[[nodiscard]] auto line_start(const std::string_view text, const size_t position) -> size_t {
    const size_t newline = text.rfind('\n', position == 0 ? 0 : position - 1);
    if (position == 0 || newline == std::string_view::npos) {
        return 0;
    }
    return newline + 1;
}

[[nodiscard]] auto line_end(const std::string_view text, const size_t position) -> size_t {
    const size_t newline = text.find('\n', position);
    return newline == std::string_view::npos ? text.size() : newline;
}

// ---------------------------------------------------------------------------------------------------------------
// JSON scanner

// A document nested deeper than this is refused so a hostile file cannot exhaust the stack. Real client
// configuration is a few levels deep.
constexpr auto maximum_json_depth = size_t {256};

struct JsonMember {
    std::string key;
    size_t begin {0};
    size_t value_begin {0};
    size_t value_end {0};
    size_t comma {std::string_view::npos};
};

struct JsonObject {
    size_t open {0};
    size_t close {0};
    std::vector<JsonMember> members;
};

class JsonScanner final {
public:
    explicit JsonScanner(const std::string_view text)
        : text_ {text} {
    }

    [[nodiscard]] auto error() const -> const std::string& {
        return error_;
    }

    // Skips whitespace and comments.
    [[nodiscard]] auto skip_trivia(size_t position) -> size_t {
        while (position < text_.size()) {
            const char character = text_[position];
            if (is_space(character)) {
                ++position;
            } else if (character == '/' && position + 1 < text_.size() && text_[position + 1] == '/') {
                position = line_end(text_, position);
            } else if (character == '/' && position + 1 < text_.size() && text_[position + 1] == '*') {
                const size_t close = text_.find("*/", position + 2);
                if (close == std::string_view::npos) {
                    fail(position, "unterminated comment");
                    return text_.size();
                }
                position = close + 2;
            } else {
                break;
            }
        }
        return position;
    }

    [[nodiscard]] auto scan_object(const size_t open, const size_t depth) -> std::optional<JsonObject> {
        if (depth > maximum_json_depth) {
            fail(open, "nested too deeply");
            return std::nullopt;
        }
        auto object = JsonObject {.open = open};
        auto position = open + 1;
        while (true) {
            position = skip_trivia(position);
            if (!error_.empty()) {
                return std::nullopt;
            }
            if (position >= text_.size()) {
                fail(position, "unexpected end of the object");
                return std::nullopt;
            }
            if (text_[position] == '}') {
                object.close = position;
                return object;
            }
            if (text_[position] != '"') {
                fail(position, "expected a property name");
                return std::nullopt;
            }
            auto member = JsonMember {.begin = position};
            const std::optional<size_t> key_end = skip_string(position);
            if (!key_end.has_value()) {
                return std::nullopt;
            }
            const std::optional<OrderedJson> key = parse_token(text_.substr(position, *key_end - position), position);
            if (!key.has_value() || !key->is_string()) {
                return std::nullopt;
            }
            member.key = key->get<std::string>();
            position = skip_trivia(*key_end);
            if (position >= text_.size() || text_[position] != ':') {
                fail(position, "expected ':'");
                return std::nullopt;
            }
            position = skip_trivia(position + 1);
            member.value_begin = position;
            const std::optional<size_t> value_end = skip_value(position, depth + 1);
            if (!value_end.has_value()) {
                return std::nullopt;
            }
            member.value_end = *value_end;
            position = skip_trivia(*value_end);
            if (position < text_.size() && text_[position] == ',') {
                member.comma = position;
                ++position;
            } else if (position >= text_.size() || text_[position] != '}') {
                fail(position, "expected ',' or '}'");
                return std::nullopt;
            }
            object.members.push_back(std::move(member));
        }
    }

    [[nodiscard]] auto skip_value(size_t position, const size_t depth) -> std::optional<size_t> {
        if (position >= text_.size()) {
            fail(position, "a value is missing");
            return std::nullopt;
        }
        const char first = text_[position];
        if (first == '{') {
            const std::optional<JsonObject> object = scan_object(position, depth);
            return object.has_value() ? std::optional<size_t> {object->close + 1} : std::nullopt;
        }
        if (first == '[') {
            if (depth > maximum_json_depth) {
                fail(position, "nested too deeply");
                return std::nullopt;
            }
            ++position;
            while (true) {
                position = skip_trivia(position);
                if (!error_.empty()) {
                    return std::nullopt;
                }
                if (position >= text_.size()) {
                    fail(position, "unexpected end of the array");
                    return std::nullopt;
                }
                if (text_[position] == ']') {
                    return position + 1;
                }
                const std::optional<size_t> end = skip_value(position, depth + 1);
                if (!end.has_value()) {
                    return std::nullopt;
                }
                position = skip_trivia(*end);
                if (position < text_.size() && text_[position] == ',') {
                    ++position;
                } else if (position >= text_.size() || text_[position] != ']') {
                    fail(position, "expected ',' or ']'");
                    return std::nullopt;
                }
            }
        }
        if (first == '"') {
            return skip_string(position);
        }
        auto end = position;
        while (end < text_.size() && !is_space(text_[end]) && text_[end] != ',' && text_[end] != ']'
            && text_[end] != '}' && text_[end] != '/') {
            ++end;
        }
        if (end == position) {
            fail(position, "a value is missing");
            return std::nullopt;
        }
        if (!parse_token(text_.substr(position, end - position), position).has_value()) {
            return std::nullopt;
        }
        return end;
    }

    auto fail(const size_t position, const std::string_view message) -> void {
        if (error_.empty()) {
            error_ = std::format("{} at offset {}", message, position);
        }
    }

private:
    [[nodiscard]] auto skip_string(size_t position) -> std::optional<size_t> {
        ++position;
        while (position < text_.size()) {
            if (text_[position] == '\\') {
                position += 2;
            } else if (text_[position] == '"') {
                return position + 1;
            } else {
                ++position;
            }
        }
        fail(position, "unterminated string");
        return std::nullopt;
    }

    [[nodiscard]] auto parse_token(const std::string_view token, const size_t position) -> std::optional<OrderedJson> {
        OrderedJson value = OrderedJson::parse(token.begin(), token.end(), nullptr, false);
        if (value.is_discarded()) {
            fail(position, "invalid value");
            return std::nullopt;
        }
        return value;
    }

    std::string_view text_;
    std::string error_;
};

struct JsonDocument {
    bool valid {false};
    std::string error;
    // No root object: the text is empty or whitespace.
    bool empty {false};
    std::vector<JsonObject> chain;
    // How many names of the requested path were found (chain.size() - 1).
    size_t reached {0};
    bool not_object {false};
};

[[nodiscard]] auto leading_bytes(const std::string_view text) -> size_t {
    return text.starts_with("\xEF\xBB\xBF") ? size_t {3} : size_t {0};
}

[[nodiscard]] auto find_last_member(const JsonObject& object, const std::string_view key) -> const JsonMember* {
    const JsonMember* found = nullptr;
    for (const JsonMember& member : object.members) {
        if (member.key == key) {
            found = &member;
        }
    }
    return found;
}

[[nodiscard]] auto read_document(const std::string_view text, const std::vector<std::string>& path) -> JsonDocument {
    auto document = JsonDocument {};
    auto scanner = JsonScanner {text};
    size_t position = scanner.skip_trivia(leading_bytes(text));
    if (!scanner.error().empty()) {
        document.error = scanner.error();
        return document;
    }
    if (position >= text.size()) {
        document.valid = true;
        document.empty = true;
        return document;
    }
    if (text[position] != '{') {
        document.error = std::format("the document is not a JSON object (offset {})", position);
        return document;
    }
    std::optional<JsonObject> root = scanner.scan_object(position, 0);
    if (!root.has_value()) {
        document.error = scanner.error();
        return document;
    }
    const size_t after = scanner.skip_trivia(root->close + 1);
    if (!scanner.error().empty() || after != text.size()) {
        document.error = scanner.error().empty()
            ? std::format("unexpected content after the root object (offset {})", after)
            : scanner.error();
        return document;
    }
    document.chain.push_back(std::move(*root));
    for (const std::string& name : path) {
        const JsonMember* member = find_last_member(document.chain.back(), name);
        if (member == nullptr) {
            break;
        }
        if (text[member->value_begin] != '{') {
            document.not_object = true;
            break;
        }
        std::optional<JsonObject> nested = scanner.scan_object(member->value_begin, 1);
        if (!nested.has_value()) {
            document.error = scanner.error();
            return document;
        }
        document.chain.push_back(std::move(*nested));
        ++document.reached;
    }
    document.valid = true;
    return document;
}

[[nodiscard]] auto detect_indent_unit(const std::string_view text) -> std::string {
    auto narrowest = size_t {0};
    auto position = size_t {0};
    auto examined = size_t {0};
    while (position < text.size() && examined < 64) {
        auto cursor = position;
        while (cursor < text.size() && (text[cursor] == ' ' || text[cursor] == '\t')) {
            ++cursor;
        }
        if (cursor > position && cursor < text.size() && text[cursor] != '\n' && text[cursor] != '\r') {
            if (text[position] == '\t') {
                return "\t";
            }
            const size_t width = cursor - position;
            narrowest = narrowest == 0 || width < narrowest ? width : narrowest;
        }
        position = line_end(text, position) + 1;
        ++examined;
    }
    return std::string(narrowest == 0 ? size_t {2} : narrowest, ' ');
}

[[nodiscard]] auto leading_whitespace(const std::string_view text, const size_t position) -> std::string {
    const size_t begin = line_start(text, position);
    auto end = begin;
    while (end < text.size() && (text[end] == ' ' || text[end] == '\t')) {
        ++end;
    }
    return std::string {text.substr(begin, end - begin)};
}

[[nodiscard]] auto only_whitespace_before(const std::string_view text, const size_t position) -> bool {
    for (auto index = line_start(text, position); index < position; ++index) {
        if (text[index] != ' ' && text[index] != '\t') {
            return false;
        }
    }
    return true;
}

[[nodiscard]] auto dump_value(const OrderedJson& value, const std::string& unit) -> std::string {
    const auto handler = nlohmann::json::error_handler_t::replace;
    return unit == "\t" ? value.dump(1, '\t', false, handler)
                        : value.dump(static_cast<int>(unit.size()), ' ', false, handler);
}

[[nodiscard]] auto indented_member(const std::string_view key,
    const OrderedJson& value,
    const std::string& indent,
    const std::string& unit,
    const std::string& eol) -> std::string {
    auto dumped = dump_value(value, unit);
    auto text = std::string {};
    text.reserve(dumped.size() + indent.size() + 16);
    for (const char character : dumped) {
        text.push_back(character);
        if (character == '\n') {
            text += indent;
        }
    }
    if (eol != "\n") {
        auto converted = std::string {};
        for (const char character : text) {
            if (character == '\n') {
                converted += eol;
            } else {
                converted.push_back(character);
            }
        }
        text = std::move(converted);
    }
    return OrderedJson(std::string {key}).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + ": " + text;
}

// Moves an insertion point past a trailing // comment on the same line, so the comment stays with its member.
[[nodiscard]] auto after_line_comment(const std::string_view text, const size_t position) -> size_t {
    auto cursor = position;
    while (cursor < text.size() && (text[cursor] == ' ' || text[cursor] == '\t')) {
        ++cursor;
    }
    if (cursor + 1 < text.size() && text[cursor] == '/' && text[cursor + 1] == '/') {
        auto end = line_end(text, cursor);
        if (end > cursor && text[end - 1] == '\r') {
            --end;
        }
        return end;
    }
    return position;
}

// The same text without the commas that sit before a closing bracket, which the strict parser refuses.
[[nodiscard]] auto without_trailing_commas(const std::string_view text) -> std::string {
    auto result = std::string {};
    result.reserve(text.size());
    auto scanner = JsonScanner {text};
    for (auto position = size_t {0}; position < text.size();) {
        const char character = text[position];
        if (character == '"') {
            auto end = position + 1;
            while (end < text.size() && text[end] != '"') {
                end += text[end] == '\\' ? 2 : 1;
            }
            end = end < text.size() ? end + 1 : text.size();
            result.append(text.substr(position, end - position));
            position = end;
        } else if (character == ',') {
            const size_t next = scanner.skip_trivia(position + 1);
            const bool trailing = next < text.size() && (text[next] == '}' || text[next] == ']');
            if (!trailing) {
                result.push_back(character);
            }
            ++position;
        } else {
            result.push_back(character);
            ++position;
        }
    }
    return result;
}

} // namespace

auto parse_json_tolerant(const std::string_view text) -> std::optional<nlohmann::json> {
    auto scanner = JsonScanner {text};
    const size_t begin = scanner.skip_trivia(leading_bytes(text));
    const std::optional<size_t> end = scanner.skip_value(begin, 0);
    if (!end.has_value()) {
        return std::nullopt;
    }
    const size_t after = scanner.skip_trivia(*end);
    if (!scanner.error().empty() || after != text.size()) {
        return std::nullopt;
    }
    nlohmann::json value =
        nlohmann::json::parse(without_trailing_commas(text.substr(begin, *end - begin)), nullptr, false, true);
    if (value.is_discarded()) {
        return std::nullopt;
    }
    return value;
}

auto json_lookup_member(const std::string_view text,
    const std::vector<std::string>& parent_path,
    const std::string_view key) -> JsonMemberLookup {
    const JsonDocument document = read_document(text, parent_path);
    auto lookup = JsonMemberLookup {};
    if (!document.valid) {
        lookup.error = document.error;
        return lookup;
    }
    lookup.valid = true;
    if (document.empty) {
        return lookup;
    }
    lookup.parent_not_object = document.not_object;
    lookup.parent_exists = document.reached == parent_path.size() && !document.not_object;
    if (!lookup.parent_exists) {
        return lookup;
    }
    const JsonMember* member = find_last_member(document.chain.back(), key);
    if (member != nullptr) {
        lookup.member_exists = true;
        lookup.value_text = std::string {text.substr(member->value_begin, member->value_end - member->value_begin)};
    }
    return lookup;
}

auto json_insert_member(const std::string_view text,
    const std::vector<std::string>& parent_path,
    const std::string_view key,
    const nlohmann::ordered_json& value) -> TextEditResult {
    const JsonDocument document = read_document(text, parent_path);
    if (!document.valid) {
        return TextEditResult {.error = "The file is not valid JSON: " + document.error + "."};
    }
    if (document.not_object) {
        return TextEditResult {.error = "A name on the path to the servers exists but is not an object."};
    }
    const std::string eol = detect_line_ending(text);
    const std::string unit = detect_indent_unit(text);

    // What is missing below the deepest existing object, wrapped around the member.
    auto wrapped_key = std::string {key};
    auto wrapped_value = value;
    if (document.empty || document.reached < parent_path.size()) {
        for (auto index = parent_path.size(); index > document.reached; --index) {
            auto wrapper = OrderedJson::object();
            wrapper[wrapped_key] = std::move(wrapped_value);
            wrapped_value = std::move(wrapper);
            wrapped_key = parent_path[index - 1];
        }
    } else if (find_last_member(document.chain.back(), key) != nullptr) {
        return TextEditResult {.error = "The member already exists."};
    }

    if (document.empty) {
        auto root = OrderedJson::object();
        root[wrapped_key] = std::move(wrapped_value);
        auto rendered = dump_value(root, unit);
        if (eol != "\n") {
            auto converted = std::string {};
            for (const char character : rendered) {
                if (character == '\n') {
                    converted += eol;
                } else {
                    converted.push_back(character);
                }
            }
            rendered = std::move(converted);
        }
        return TextEditResult {.ok = true, .text = std::string {text.substr(0, leading_bytes(text))} + rendered + eol};
    }

    const JsonObject& target = document.chain.back();
    // An empty object in a document that is written over several lines is expanded like the rest of it.
    const bool multi_line = text.substr(target.open, target.close - target.open).find('\n') != std::string_view::npos
        || (target.members.empty() && text.find('\n') != std::string_view::npos);
    auto result = std::string {text};
    if (!multi_line) {
        const auto member = OrderedJson(wrapped_key).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)
            + ": " + wrapped_value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        if (target.members.empty()) {
            result.insert(target.open + 1, member);
        } else {
            const JsonMember& last = target.members.back();
            result.insert(last.comma == std::string_view::npos ? last.value_end : last.comma + 1,
                (last.comma == std::string_view::npos ? std::string {", "} : std::string {" "}) + member);
        }
        return TextEditResult {.ok = true, .text = std::move(result)};
    }

    const std::string object_indent = leading_whitespace(text, target.open);
    auto member_indent = object_indent + unit;
    if (!target.members.empty() && only_whitespace_before(text, target.members.front().begin)) {
        member_indent = leading_whitespace(text, target.members.front().begin);
    }
    const std::string member = indented_member(wrapped_key, wrapped_value, member_indent, unit, eol);
    if (target.members.empty()) {
        const std::string_view inner = text.substr(target.open + 1, target.close - target.open - 1);
        const bool blank = std::ranges::all_of(inner, [](const char character) -> bool { return is_space(character); });
        if (blank) {
            result.replace(target.open + 1, inner.size(), eol + member_indent + member + eol + object_indent);
        } else {
            result.insert(target.open + 1, eol + member_indent + member);
        }
        return TextEditResult {.ok = true, .text = std::move(result)};
    }
    const JsonMember& last = target.members.back();
    if (last.comma == std::string_view::npos) {
        const size_t position = after_line_comment(text, last.value_end);
        // The comma goes right after the value, before a trailing comment.
        result.insert(position, eol + member_indent + member);
        result.insert(last.value_end, ",");
    } else {
        const size_t position = after_line_comment(text, last.comma + 1);
        result.insert(position, eol + member_indent + member + ",");
    }
    return TextEditResult {.ok = true, .text = std::move(result)};
}

auto json_remove_member(const std::string_view text,
    const std::vector<std::string>& parent_path,
    const std::string_view key) -> TextEditResult {
    const JsonDocument document = read_document(text, parent_path);
    if (!document.valid) {
        return TextEditResult {.error = "The file is not valid JSON: " + document.error + "."};
    }
    if (document.empty || document.not_object || document.reached < parent_path.size()) {
        return TextEditResult {.error = "The member does not exist."};
    }
    const JsonObject& target = document.chain.back();
    auto index = std::optional<size_t> {};
    for (auto position = size_t {0}; position < target.members.size(); ++position) {
        if (target.members[position].key == key) {
            index = position;
        }
    }
    if (!index.has_value()) {
        return TextEditResult {.error = "The member does not exist."};
    }
    const JsonMember& member = target.members[*index];
    const bool is_last = *index + 1 == target.members.size();
    auto result = std::string {text};

    // A last member without a comma leaves the one before it with a comma that would now dangle.
    auto dangling_comma = std::optional<size_t> {};
    if (is_last && member.comma == std::string_view::npos && *index > 0
        && target.members[*index - 1].comma != std::string_view::npos) {
        dangling_comma = target.members[*index - 1].comma;
    }

    const size_t member_end = member.comma == std::string_view::npos ? member.value_end : member.comma + 1;
    const size_t comment_end = after_line_comment(text, member_end);
    const bool own_line = only_whitespace_before(text, member.begin)
        && std::ranges::all_of(text.substr(comment_end, line_end(text, comment_end) - comment_end),
            [](const char character) -> bool { return is_space(character); });
    if (own_line) {
        const size_t begin = line_start(text, member.begin);
        const size_t newline_end = line_end(text, comment_end) + 1;
        const size_t end = newline_end < text.size() ? newline_end : text.size();
        result.erase(begin, end - begin);
        if (dangling_comma.has_value()) {
            result.erase(*dangling_comma, 1);
        }
        return TextEditResult {.ok = true, .text = std::move(result)};
    }
    if (dangling_comma.has_value()) {
        result.erase(*dangling_comma, member.value_end - *dangling_comma);
    } else {
        auto end = member_end;
        while (end < text.size() && (text[end] == ' ' || text[end] == '\t')) {
            ++end;
        }
        result.erase(member.begin, end - member.begin);
    }
    return TextEditResult {.ok = true, .text = std::move(result)};
}

} // namespace vidchopper
