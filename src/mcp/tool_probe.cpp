#include "core/path_utils.hpp"
#include "mcp/inspection_tools.hpp"
#include "services/probe_service.hpp"
#include "services/tool_discovery.hpp"

#include <filesystem>
#include <format>
#include <string>
#include <system_error>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto maximum_listed_embedded_chapters = size_t {500};

} // namespace

auto make_probe_video_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            {"source",
                path_property_schema("Absolute path of one local video file. Example: /Users/me/Videos/event.mp4. "
                                     "URLs are rejected."),
                true},
        },
        "Example: {\"source\":\"/Users/me/Videos/event.mp4\"}");

    auto data = schema::object_type({
        {"source",
            schema::object_type({
                {"path", schema::string_type("The file that was probed.", 1, maximum_path_characters), true},
                {"size_bytes", schema::integer_type("File size in bytes.", 0, 9007199254740991), true},
                {"modified",
                    schema::string_type("Opaque modification stamp; it changes when the file changes.", 1, 32),
                    true},
            }),
            true},
        {"duration_ms", schema::integer_type("Duration in milliseconds.", 1, 9007199254740991), true},
        {"duration", schema::string_type("Duration as HH:MM:SS.mmm.", 1, 32), true},
        {"frame_rate", frame_rate_schema(), true},
        {"streams",
            schema::array_type(
                schema::object_type({
                    {"index", schema::integer_type("Stream index.", 0, 100000), true},
                    {"type", schema::string_type("video, audio, subtitle, data or attachment.", 0, 128), true},
                    {"codec", schema::string_type("Codec name such as h264 or aac.", 0, 128), true},
                    {"width", schema::integer_type("Picture width in pixels, video streams only.", 1, 1000000), false},
                    {"height",
                        schema::integer_type("Picture height in pixels, video streams only.", 1, 1000000),
                        false},
                }),
                maximum_probe_streams,
                "Every stream in the file."),
            true},
        {"embedded_chapter_count", schema::integer_type("Chapters stored inside the file.", 0, 1000000), true},
        {"embedded_chapters",
            schema::array_type(
                chapter_schema_for_output(true), maximum_listed_embedded_chapters, "The embedded chapters, in order."),
            true},
        {"embedded_chapters_truncated",
            schema::boolean_type("True when more embedded chapters exist than are listed."),
            true},
        {"ffprobe",
            schema::object_type({
                {"path", schema::string_type("ffprobe executable used.", 0, 4096), true},
                {"version", schema::string_type("ffprobe version.", 0, 64), true},
            }),
            true},
    });

    return ToolDefinition {
        .name = "probe_video",
        .description =
            "Read facts about one local video file: duration, frame rate, streams and any chapters stored inside the "
            "file. Use it before choosing chapters, and to see whether the video already has chapters "
            "(embedded_chapters). Changes nothing. "
            "Example arguments: {\"source\":\"/Users/me/Videos/event.mp4\"}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Probe video", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const PathArgument source_argument = existing_file_argument(arguments["source"], "source");
            if (source_argument.failure.has_value()) {
                return *source_argument.failure;
            }
            const Path& source = *source_argument.path;

            const BaseSettings base = load_base_settings(*context);
            const ProbedSource probe = probe_source(*context, base, source, stop_token);
            if (probe.failure.has_value()) {
                return *probe.failure;
            }
            const ProbeResult& probed = *probe.probe;
            const VideoMetadata& metadata = probed.metadata;
            const FileStamp stamp = stamp_of(source);
            auto data = Json::object();
            data["source"] = Json {{"path", path_to_utf8(source)},
                {"size_bytes", stamp.size_bytes},
                {"modified", std::to_string(stamp.modified_ticks)}};
            data["duration_ms"] = metadata.duration_ms;
            data["duration"] = timestamp_text(metadata.duration_ms);
            data["frame_rate"] = frame_rate_json(metadata.frame_rate);

            auto streams = Json::array();
            for (const StreamMetadata& stream : metadata.streams) {
                auto entry = Json {{"index", stream.index}, {"type", stream.codec_type}, {"codec", stream.codec_name}};
                if (stream.width > 0 && stream.height > 0) {
                    entry["width"] = stream.width;
                    entry["height"] = stream.height;
                }
                streams.push_back(std::move(entry));
            }
            data["streams"] = std::move(streams);

            auto chapters = Json::array();
            for (auto index = size_t {0};
                 index < metadata.embedded_chapters.size() && index < maximum_listed_embedded_chapters;
                 ++index) {
                chapters.push_back(chapter_detail_json(metadata.embedded_chapters[index], index));
            }
            data["embedded_chapter_count"] = metadata.embedded_chapters.size();
            data["embedded_chapters"] = std::move(chapters);
            data["embedded_chapters_truncated"] = metadata.embedded_chapters.size() > maximum_listed_embedded_chapters;
            data["ffprobe"] = Json {{"path", path_to_utf8(probed.tool.selected_path)},
                {"version", probed.tool.ok() ? format_tool_version(probed.tool.version) : std::string {}}};
            return tool_success(std::move(data));
        },
    };
}

} // namespace vidchopper::mcp
