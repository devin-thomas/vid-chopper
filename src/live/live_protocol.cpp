#include "live/live_protocol.hpp"

#include "core/timecode.hpp"

#include <charconv>
#include <format>
#include <system_error>
#include <utility>

namespace vidchopper::live {

namespace {

constexpr auto maximum_operations = size_t {1000};
constexpr auto maximum_name_bytes = size_t {1024};

struct FieldError final {
    std::string message;
};

[[nodiscard]] auto text_field(const Json& object, const char* const name) -> std::string {
    const auto found = object.find(name);
    if (found == object.end() || !found->is_string()) {
        throw FieldError {std::format("'{}' must be text.", name)};
    }
    auto text = found->get<std::string>();
    if (text.size() > maximum_name_bytes) {
        throw FieldError {std::format("'{}' is too long.", name)};
    }
    return text;
}

[[nodiscard]] auto time_field(const Json& object, const char* const name) -> u64 {
    const std::optional<u64> time = parse_millisecond_timecode(text_field(object, name));
    if (!time.has_value()) {
        throw FieldError {std::format("'{}' must be a time such as 00:01:15.500.", name)};
    }
    return *time;
}

[[nodiscard]] auto id_field(const Json& object) -> ChapterId {
    const std::optional<ChapterId> id = parse_chapter_id(text_field(object, "id"));
    if (!id.has_value()) {
        throw FieldError {"'id' must be a chapter id such as c3."};
    }
    return *id;
}

[[nodiscard]] auto chapter_from(const Json& object) -> ChapterSegment {
    if (!object.is_object()) {
        throw FieldError {"A chapter must be an object with name, start and end."};
    }
    auto chapter = ChapterSegment {
        .name = text_field(object, "name"),
        .start_ms = time_field(object, "start"),
        .end_ms = time_field(object, "end"),
    };
    if (object.contains("output_name")) {
        chapter.output_name = text_field(object, "output_name");
    }
    return chapter;
}

auto append_operation(const Json& item, std::vector<ChapterOperation>& operations) -> void {
    if (!item.is_object()) {
        throw FieldError {"An operation must be an object."};
    }
    const std::string kind = text_field(item, "op");
    if (kind == "rename") {
        operations.emplace_back(RenameChapter {.id = id_field(item), .name = text_field(item, "name")});
    } else if (kind == "move") {
        const ChapterId id = id_field(item);
        const bool has_start = item.contains("start");
        const bool has_end = item.contains("end");
        if (!has_start && !has_end) {
            throw FieldError {"'move' needs 'start', 'end' or both."};
        }
        if (has_start) {
            operations.emplace_back(
                MoveChapterEdge {.id = id, .edge = ChapterEdge::Start, .milliseconds = time_field(item, "start")});
        }
        if (has_end) {
            operations.emplace_back(
                MoveChapterEdge {.id = id, .edge = ChapterEdge::End, .milliseconds = time_field(item, "end")});
        }
    } else if (kind == "split") {
        operations.emplace_back(SplitChapter {
            .milliseconds = time_field(item, "at"),
            .name = item.contains("name") ? text_field(item, "name") : std::string {},
        });
    } else if (kind == "remove") {
        operations.emplace_back(RemoveChapter {.id = id_field(item)});
    } else if (kind == "add") {
        operations.emplace_back(AddChapter {.chapter = chapter_from(item)});
    } else if (kind == "replace") {
        const auto chapters = item.find("chapters");
        if (chapters == item.end() || !chapters->is_array()) {
            throw FieldError {"'replace' needs a list of chapters."};
        }
        auto replacement = ReplaceChapters {};
        for (const Json& chapter : *chapters) {
            replacement.chapters.push_back(chapter_from(chapter));
        }
        operations.emplace_back(std::move(replacement));
    } else {
        throw FieldError {"'op' must be rename, move, split, remove, add or replace."};
    }
}

} // namespace

auto to_line(const Json& value) -> std::string {
    return value.dump(-1, ' ', false, Json::error_handler_t::replace);
}

auto success_reply(Json data) -> std::string {
    auto reply = Json::object();
    reply["ok"] = true;
    reply["data"] = std::move(data);
    return to_line(reply);
}

auto failure_reply(const Failure& failure) -> std::string {
    auto error = Json {{"code", failure.code}, {"message", failure.message}, {"retryable", failure.retryable}};
    if (!failure.details.is_null()) {
        error["details"] = failure.details;
    }
    auto reply = Json::object();
    reply["ok"] = false;
    reply["error"] = std::move(error);
    return to_line(reply);
}

auto chapter_id_text(const ChapterId id) -> std::string {
    return std::format("c{}", id);
}

auto parse_chapter_id(const std::string_view text) -> std::optional<ChapterId> {
    if (text.size() < 2 || text.front() != 'c') {
        return std::nullopt;
    }
    auto id = ChapterId {0};
    const char* const last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data() + 1, last, id);
    return error == std::errc {} && end == last && id > 0 ? std::optional<ChapterId> {id} : std::nullopt;
}

auto parse_operations(const Json& operations) -> ParsedOperations {
    auto result = ParsedOperations {};
    if (!operations.is_array() || operations.empty() || operations.size() > maximum_operations) {
        result.error = std::format("'operations' must be a list of 1 to {} operations.", maximum_operations);
        return result;
    }
    for (auto index = size_t {0}; index < operations.size(); ++index) {
        try {
            append_operation(operations[index], result.operations);
        } catch (const FieldError& error) {
            result.error = std::format("Operation {}: {}", index + 1, error.message);
            return result;
        }
        result.sources.resize(result.operations.size(), index);
    }
    return result;
}

auto chapter_json(const ChapterSegment& chapter, const ChapterId id) -> Json {
    auto json = Json {
        {"id", chapter_id_text(id)},
        {"name", chapter.name},
        {"start", format_millisecond_timecode(chapter.start_ms)},
        {"end", format_millisecond_timecode(chapter.end_ms)},
    };
    if (!chapter.output_name.empty()) {
        json["output_name"] = chapter.output_name;
    }
    return json;
}

} // namespace vidchopper::live
