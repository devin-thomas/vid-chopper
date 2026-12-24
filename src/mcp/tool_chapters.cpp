#include "core/chapter_plan.hpp"
#include "core/path_utils.hpp"
#include "mcp/inspection_tools.hpp"
#include "mcp/window_tools.hpp"
#include "request/chapter_config.hpp"
#include "request/chapter_source_selection.hpp"
#include "services/create_only_export.hpp"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace vidchopper::mcp {

namespace {

// Used when no Source is given: chapters are then checked for structure and order but not against a duration.
constexpr auto unbounded_duration_ms = u64 {9007199254740991};

[[nodiscard]] auto format_name(const ChapterFileFormat format) -> std::string {
    return format == ChapterFileFormat::Json ? "json" : "yaml";
}

[[nodiscard]] auto settings_differences_json(const ExportSettings& file_settings, const ExportSettings& base) -> Json {
    auto document = Json::object();
    auto output = Json::object();
    if (file_settings.output_folder_pattern != base.output_folder_pattern) {
        output["folder"] = file_settings.output_folder_pattern;
    }
    if (file_settings.naming_pattern != base.naming_pattern) {
        output["namingPattern"] = file_settings.naming_pattern;
    }
    if (!output.empty()) {
        document["output"] = std::move(output);
    }
    auto encoder = Json::object();
    if (file_settings.x264_crf != base.x264_crf) {
        encoder["crf"] = file_settings.x264_crf;
    }
    if (file_settings.nvenc_cq != base.nvenc_cq) {
        encoder["cq"] = file_settings.nvenc_cq;
    }
    if (file_settings.x264_preset != base.x264_preset && file_settings.x264_preset == file_settings.nvenc_preset) {
        encoder["preset"] = file_settings.x264_preset;
    }
    if (file_settings.ffmpeg_threads != base.ffmpeg_threads) {
        encoder["threads"] = file_settings.ffmpeg_threads;
    }
    if (!encoder.empty()) {
        document["encoder"] = std::move(encoder);
    }
    return document;
}

[[nodiscard]] auto chapter_file_document(const ChapterConfig& config, const ExportSettings& base) -> Json {
    Json document = settings_differences_json(config.settings, base);
    auto chapters = Json::array();
    for (const ChapterSegment& chapter : config.chapters) {
        chapters.push_back(chapter_json(chapter));
    }
    document["version"] = 1;
    document["chapters"] = std::move(chapters);
    return document;
}

[[nodiscard]] auto chapter_file_output_schema() -> Json {
    auto properties = std::vector<schema::Property> {
        {"version", schema::integer_type("ChapterFile schema version, always 1.", 1, 1), true},
        {"chapters",
            schema::array_type(chapter_schema_for_output(false), maximum_chapters, "The chapters, in time order."),
            true},
        {"output",
            schema::object_type({
                {"folder", schema::string_type("Output folder name.", 0, 1024), false},
                {"namingPattern", schema::string_type("Output file naming pattern.", 0, 1024), false},
            }),
            false},
        {"encoder",
            schema::object_type({
                {"crf", schema::integer_type("x264 CRF.", 0, 51), false},
                {"cq", schema::integer_type("NVENC CQ.", 0, 51), false},
                {"preset", schema::string_type("Encoder preset.", 0, 64), false},
                {"threads", schema::integer_type("FFmpeg threads.", 0, 255), false},
            }),
            false},
    };
    return schema::object_type(properties,
        "The ChapterFile content. Only output and encoder values that differ from the stored settings are listed. "
        "Pass chapters (and output/encoder) to save_chapter_file, or as an inline chapter_source.");
}

[[nodiscard]] auto yaml_text(const Json& document) -> std::string {
    const auto quoted = [](const Json& value) -> std::string {
        return value.dump(-1, ' ', false, Json::error_handler_t::replace);
    };
    auto text = std::string {"version: 1\n"};
    if (document.contains("output")) {
        text += "output:\n";
        for (const auto& [key, value] : document["output"].items()) {
            text += std::format("  {}: {}\n", key, quoted(value));
        }
    }
    if (document.contains("encoder")) {
        text += "encoder:\n";
        for (const auto& [key, value] : document["encoder"].items()) {
            text += std::format("  {}: {}\n", key, quoted(value));
        }
    }
    text += "chapters:\n";
    for (const Json& chapter : document["chapters"]) {
        text += std::format("  - name: {}\n", quoted(chapter["name"]));
        text += std::format("    start: {}\n", quoted(chapter["start"]));
        text += std::format("    end: {}\n", quoted(chapter["end"]));
        if (chapter.contains("outputName")) {
            text += std::format("    outputName: {}\n", quoted(chapter["outputName"]));
        }
    }
    return text;
}

[[nodiscard]] auto document_text(const Json& document, const ChapterFileFormat format) -> std::string {
    if (format == ChapterFileFormat::Yaml) {
        return yaml_text(document);
    }
    return document.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
}

[[nodiscard]] auto first_diagnostic_text(const RequestDiagnostics& diagnostics) -> std::string {
    return diagnostics.entries.empty() ? std::string {"The ChapterFile is not valid."}
                                       : diagnostics.entries.front().message;
}

} // namespace

auto make_read_chapter_file_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            {"path",
                path_property_schema("Absolute path of an existing ChapterFile ending in .json, .yaml or .yml."),
                true},
            {"source",
                path_property_schema("Optional absolute path of the video these chapters are for. When given, chapter "
                                     "times are also checked against its duration."),
                false},
        },
        "Example: {\"path\":\"/Users/me/Videos/event.chapters.json\",\"source\":\"/Users/me/Videos/event.mp4\"}");

    auto data = schema::object_type({
        {"path", schema::string_type("The ChapterFile that was read.", 1, maximum_path_characters), true},
        {"format", schema::enum_type({"json", "yaml"}, "File format."), true},
        {"valid", schema::boolean_type("True when the file is a valid ChapterFile."), true},
        {"duration_checked",
            schema::boolean_type("True when the chapters were checked against a video duration."),
            true},
        {"source_duration_ms", schema::integer_type("Duration used for the check.", 0, 9007199254740991), false},
        {"chapter_count",
            schema::integer_type("Chapters in the file; 0 when the file is not valid.", 0, 1000000),
            true},
        {"chapter_file", chapter_file_output_schema(), false},
        {"errors", diagnostics_schema(), true},
    });

    return ToolDefinition {
        .name = "read_chapter_file",
        .description =
            "Read and check a ChapterFile (.json, .yaml, .yml) that already exists. Returns its chapters and whether "
            "it is valid. Pass source as well to also check that the chapters fit inside the video. A bad file is "
            "reported with valid false and a list of errors, not as a tool failure. Changes nothing. "
            "Example arguments: {\"path\":\"/Users/me/Videos/event.chapters.json\"}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Read chapter file", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const PathArgument file_argument = existing_file_argument(arguments["path"], "path");
            if (file_argument.failure.has_value()) {
                return *file_argument.failure;
            }
            const Path& path = *file_argument.path;
            const std::optional<ChapterFileFormat> format = chapter_file_format_for_path(path);
            if (!format.has_value()) {
                return tool_failure(error_code::invalid_argument,
                    "path must end in .json, .yaml or .yml.",
                    true,
                    "Pass a ChapterFile path with one of those extensions.");
            }
            if (const std::optional<std::string> problem = chapter_file_problem(path); problem.has_value()) {
                return tool_failure(
                    error_code::invalid_chapter_source, *problem, true, "Pass a smaller regular ChapterFile.");
            }

            const BaseSettings base = load_base_settings(*context);
            auto duration_ms = unbounded_duration_ms;
            auto duration_checked = false;
            if (arguments.contains("source")) {
                const PathArgument source_argument = existing_file_argument(arguments["source"], "source");
                if (source_argument.failure.has_value()) {
                    return *source_argument.failure;
                }
                const ProbedSource probe = probe_source(*context, base, *source_argument.path, stop_token);
                if (probe.failure.has_value()) {
                    return *probe.failure;
                }
                duration_ms = probe.probe->metadata.duration_ms;
                duration_checked = true;
            }

            const ChapterConfigLoadResult loaded = load_chapter_config(path, duration_ms, base.settings);
            auto data = Json::object();
            data["path"] = path_to_utf8(path);
            data["format"] = format_name(*format);
            data["valid"] = loaded.ok();
            data["duration_checked"] = duration_checked;
            if (duration_checked) {
                data["source_duration_ms"] = duration_ms;
            }
            data["chapter_count"] = loaded.ok() ? loaded.config.chapters.size() : size_t {0};
            if (loaded.ok()) {
                data["chapter_file"] = chapter_file_document(loaded.config, base.settings);
            }
            data["errors"] = diagnostics_json(loaded.diagnostics);
            return tool_success(std::move(data));
        },
    };
}

auto make_generate_chapters_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            {"source",
                path_property_schema("Absolute path of the local video to split. Example: /Users/me/Videos/event.mp4"),
                true},
            {"count",
                schema::integer_type("How many equal-length chapters to make, 1 to 255. Each chapter must be at least "
                                     "1 second long; a larger count is reduced. Example: 6",
                    1,
                    static_cast<i64>(maximum_chapters)),
                true},
        },
        "Example: {\"source\":\"/Users/me/Videos/event.mp4\",\"count\":6}");

    auto data = schema::object_type({
        {"source_duration_ms", schema::integer_type("Duration of the video.", 1, 9007199254740991), true},
        {"requested_count", schema::integer_type("The count that was asked for.", 1, 255), true},
        {"chapter_count", schema::integer_type("Chapters actually made.", 1, 255), true},
        {"chapters",
            schema::array_type(chapter_schema_for_output(false),
                maximum_chapters,
                "Equal-length chapters named 'Chapter 1', 'Chapter 2' and so on. Use them as chapter_source.chapters "
                "with kind 'inline', or pass them to save_chapter_file."),
            true},
    });

    return ToolDefinition {
        .name = "generate_chapters",
        .description =
            "Split a video into N chapters of equal length. Use it when the user wants an even split and gave no "
            "chapter times. Returns the chapters; put them in chapter_source.chapters with kind 'inline' for "
            "validate_chapters or plan_export. Nothing is written. "
            "Example arguments: {\"source\":\"/Users/me/Videos/event.mp4\",\"count\":6}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Generate even chapters", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const PathArgument source_argument = existing_file_argument(arguments["source"], "source");
            if (source_argument.failure.has_value()) {
                return *source_argument.failure;
            }
            const BaseSettings base = load_base_settings(*context);
            const ProbedSource probe = probe_source(*context, base, *source_argument.path, stop_token);
            if (probe.failure.has_value()) {
                return *probe.failure;
            }

            const u64 duration_ms = probe.probe->metadata.duration_ms;
            const auto requested = static_cast<u8>(arguments["count"].get<i64>());
            const std::vector<ChapterSegment> chapters = build_default_chapters(duration_ms, requested);
            if (chapters.empty()) {
                return tool_failure(error_code::invalid_argument,
                    std::format("The video is {} ms long; at least 1 second is needed to make a chapter.", duration_ms),
                    false,
                    "Choose a longer video.");
            }
            const ValidationResult validation = validate_chapters(chapters, duration_ms, base.settings);
            if (!validation.ok()) {
                return tool_failure(
                    error_code::invalid_argument, validation.issues.front().message, true, "Choose a smaller count.");
            }

            auto warnings = std::vector<std::string> {};
            if (chapters.size() < requested) {
                warnings.push_back(std::format(
                    "Only {} chapters were made: each chapter must be at least 1 second long.", chapters.size()));
            }
            auto listed = Json::array();
            for (const ChapterSegment& chapter : chapters) {
                listed.push_back(chapter_json(chapter));
            }
            auto data = Json::object();
            data["source_duration_ms"] = duration_ms;
            data["requested_count"] = requested;
            data["chapter_count"] = chapters.size();
            data["chapters"] = std::move(listed);
            return tool_success(std::move(data), std::move(warnings));
        },
    };
}

auto make_validate_chapters_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            {"source",
                path_property_schema(
                    "Absolute path of the local video the chapters are for. Example: /Users/me/Videos/event.mp4"),
                true},
            {"chapter_source", chapter_source_schema(), true},
        },
        "Example: {\"source\":\"/Users/me/Videos/event.mp4\",\"chapter_source\":{\"kind\":\"embedded\"}}");

    auto data = schema::object_type({
        {"valid", schema::boolean_type("True when the chapters can be exported from this video."), true},
        {"chapter_source_kind",
            schema::enum_type({"inline", "file", "embedded", "window"}, "Which kind of chapter source was checked."),
            true},
        {"source_duration_ms", schema::integer_type("Duration of the video.", 1, 9007199254740991), true},
        {"chapter_count", schema::integer_type("Chapters checked; 0 when they could not be read.", 0, 1000000), true},
        {"chapters",
            schema::array_type(chapter_schema_for_output(true),
                1000000,
                "The chapters as VidChopper reads them. Empty when they could not be read."),
            true},
        {"errors", diagnostics_schema(), true},
    });

    return ToolDefinition {
        .name = "validate_chapters",
        .description =
            "Check chapters against a video without exporting anything. chapter_source is one of: inline chapters "
            "({\"kind\":\"inline\",\"chapters\":[...]}), a ChapterFile path ({\"kind\":\"file\",\"path\":...}) or the "
            "chapters stored in the video ({\"kind\":\"embedded\"}). Returns valid true or false with a list of "
            "errors. Changes nothing. "
            "Example arguments: {\"source\":\"/Users/me/Videos/event.mp4\",\"chapter_source\":{\"kind\":\"embedded\"}}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Validate chapters", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const PathArgument source_argument = existing_file_argument(arguments["source"], "source");
            if (source_argument.failure.has_value()) {
                return *source_argument.failure;
            }
            const BaseSettings base = load_base_settings(*context);
            const ProbedSource probe = probe_source(*context, base, *source_argument.path, stop_token);
            if (probe.failure.has_value()) {
                return *probe.failure;
            }
            const VideoMetadata& metadata = probe.probe->metadata;
            Json chapter_source = arguments["chapter_source"];
            const auto given_kind = chapter_source["kind"].get<std::string>();
            auto warnings = std::vector<std::string> {};
            if (std::optional<ToolOutcome> failure =
                    resolve_window_chapters(*context, arguments["source"], chapter_source, warnings, stop_token);
                failure.has_value()) {
                return *failure;
            }
            const auto kind = chapter_source["kind"].get<std::string>();

            auto diagnostics = RequestDiagnostics {};
            auto chapters = std::vector<ChapterSegment> {};
            auto valid = false;
            if (kind == "embedded") {
                if (metadata.embedded_chapters.empty()) {
                    add_diagnostic(diagnostics,
                        RequestDiagnostic {.code = RequestErrorCode::EmbeddedChaptersMissing,
                            .message = std::string {no_embedded_chapters_message()}},
                        DiagnosticBounds {});
                } else {
                    chapters = metadata.embedded_chapters;
                    const ValidationResult validation =
                        validate_chapters(chapters, metadata.duration_ms, base.settings);
                    for (const ValidationIssue& issue : validation.issues) {
                        add_diagnostic(diagnostics,
                            RequestDiagnostic {.code = RequestErrorCode::InvalidChapterSource,
                                .message = std::format("chapters[{}]: {}", issue.chapter_index, issue.message),
                                .chapter_index = issue.chapter_index},
                            DiagnosticBounds {});
                    }
                    valid = validation.ok();
                }
            } else {
                ChapterConfigLoadResult loaded;
                if (kind == "inline") {
                    const std::string document = chapter_document_json(chapter_source).dump();
                    loaded = parse_chapter_config(
                        document, ChapterFileFormat::Json, "inline chapters", metadata.duration_ms, base.settings);
                } else {
                    const PathArgument file_argument =
                        existing_file_argument(chapter_source["path"], "chapter_source.path");
                    if (file_argument.failure.has_value()) {
                        return *file_argument.failure;
                    }
                    if (const std::optional<std::string> problem = chapter_file_problem(*file_argument.path);
                        problem.has_value()) {
                        return tool_failure(
                            error_code::invalid_chapter_source, *problem, true, "Pass a smaller regular ChapterFile.");
                    }
                    loaded = load_chapter_config(*file_argument.path, metadata.duration_ms, base.settings);
                }
                valid = loaded.ok();
                diagnostics = loaded.diagnostics;
                if (loaded.ok()) {
                    chapters = loaded.config.chapters;
                }
            }

            auto listed = Json::array();
            for (auto index = size_t {0}; index < chapters.size(); ++index) {
                listed.push_back(chapter_detail_json(chapters[index], index));
            }
            auto data = Json::object();
            data["valid"] = valid;
            data["chapter_source_kind"] = given_kind;
            data["source_duration_ms"] = metadata.duration_ms;
            data["chapter_count"] = chapters.size();
            data["chapters"] = std::move(listed);
            data["errors"] = diagnostics_json(diagnostics);
            return tool_success(std::move(data), std::move(warnings));
        },
    };
}

auto make_save_chapter_file_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto properties = std::vector<schema::Property> {
        {"path",
            path_property_schema("Absolute path of the NEW ChapterFile to create, ending in .json, .yaml or .yml. "
                                 "Example: /Users/me/Videos/event.chapters.json"),
            true},
        {"source",
            path_property_schema("Optional absolute path of the video these chapters are for. When given, chapter "
                                 "times are checked against its duration."),
            false},
        {"format",
            schema::enum_type(
                {"json", "yaml"}, "Optional. Normally inferred from the file extension; if given it must match it."),
            false},
    };
    for (schema::Property& property : chapter_file_properties()) {
        properties.push_back(std::move(property));
    }
    auto input = schema::object_type(properties,
        "Example: {\"path\":\"/Users/me/Videos/event.chapters.json\",\"chapters\":[{\"name\":\"Intro\",\"start\":"
        "\"00:00:00.000\",\"end\":\"00:01:00.000\"}]}");

    auto data = schema::object_type({
        {"path", schema::string_type("The file that was created.", 1, maximum_path_characters), true},
        {"format", schema::enum_type({"json", "yaml"}, "Format written."), true},
        {"bytes", schema::integer_type("Size of the file.", 0, 1073741824), true},
        {"chapter_count", schema::integer_type("Chapters written.", 1, 255), true},
        {"schema_version", schema::integer_type("ChapterFile schema version written.", 1, 1), true},
        {"duration_checked",
            schema::boolean_type("True when the chapters were checked against a video duration."),
            true},
    });

    return ToolDefinition {
        .name = "save_chapter_file",
        .description =
            "Write chapters to a NEW ChapterFile (.json, .yaml or .yml). If anything already exists at the path the "
            "call fails with OUTPUT_COLLISION and nothing is changed; it never overwrites, so choose a different "
            "path, unless the user named that exact path (then report it). Use it only when the user wants the chapters kept or shared. Missing folders are created. "
            "Example arguments: {\"path\":\"/Users/me/Videos/event.chapters.json\",\"chapters\":[{\"name\":\"Intro\","
            "\"start\":\"00:00:00.000\",\"end\":\"00:01:00.000\"}]}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations =
            ToolAnnotations {
                .title = "Save chapter file", .read_only = false, .destructive = false, .idempotent = false},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const PathArgument path_arg = path_argument(arguments["path"], "path");
            if (path_arg.failure.has_value()) {
                return *path_arg.failure;
            }
            const Path& path = *path_arg.path;
            const std::optional<ChapterFileFormat> format = chapter_file_format_for_path(path);
            if (!format.has_value()) {
                return tool_failure(error_code::invalid_argument,
                    "path must end in .json, .yaml or .yml.",
                    true,
                    "Choose a file name with one of those extensions.");
            }
            if (arguments.contains("format") && arguments["format"].get<std::string>() != format_name(*format)) {
                return tool_failure(error_code::invalid_argument,
                    std::format("format '{}' does not match the extension of {}.",
                        arguments["format"].get<std::string>(),
                        path_to_utf8(path)),
                    true,
                    "Drop format, or change the file extension to match.");
            }

            const BaseSettings base = load_base_settings(*context);
            auto duration_ms = unbounded_duration_ms;
            auto duration_checked = false;
            if (arguments.contains("source")) {
                const PathArgument source_argument = existing_file_argument(arguments["source"], "source");
                if (source_argument.failure.has_value()) {
                    return *source_argument.failure;
                }
                const ProbedSource probe = probe_source(*context, base, *source_argument.path, stop_token);
                if (probe.failure.has_value()) {
                    return *probe.failure;
                }
                duration_ms = probe.probe->metadata.duration_ms;
                duration_checked = true;
            }

            // The text is validated by the same parser that reads ChapterFiles, so what is written always loads.
            const Json document = chapter_document_json(arguments);
            const std::string text = document_text(document, *format);
            const ChapterConfigLoadResult checked =
                parse_chapter_config(text, *format, path_to_utf8(path), duration_ms, base.settings);
            if (!checked.ok()) {
                auto details = Json::object();
                details["diagnostics"] = diagnostics_json(checked.diagnostics);
                return tool_failure(error_code::invalid_chapter_source,
                    first_diagnostic_text(checked.diagnostics),
                    true,
                    "Fix the chapters and call again. Nothing was written.",
                    std::move(details));
            }

            // The shared create-only primitive reserves the path, creates missing folders, writes an exclusively
            // created temporary file beside it and publishes that with a no-replace operation.
            const ArtifactOutcome created = write_chapter_file_create_only(path, text);
            switch (created.state) {
            case ArtifactState::Created:
                break;
            case ArtifactState::Collision: {
                const CollisionReason reason =
                    created.collision.has_value() ? created.collision->reason : CollisionReason::TargetExists;
                if (reason == CollisionReason::ParentNotDirectory) {
                    return tool_failure(error_code::invalid_argument,
                        std::format("The folder for {} does not exist or is not a folder.", path_to_utf8(path)),
                        true,
                        "Choose a path whose parent is a folder.");
                }
                if (reason == CollisionReason::Inaccessible) {
                    return tool_failure(error_code::permission_denied,
                        std::format("No permission to create {}: {}", path_to_utf8(path), created.detail),
                        false,
                        "Choose a path in a folder you can write to.");
                }
                auto collision = Json::object();
                collision["path"] = path_to_utf8(path);
                collision["reason"] = std::string {collision_reason_name(reason)};
                auto details = Json::object();
                details["collisions"] = Json::array({std::move(collision)});
                return tool_failure(error_code::output_collision,
                    std::format("{} already exists or is in use; it was not changed.", path_to_utf8(path)),
                    true,
                    "Choose a different path, for example add a suffix to the file name. Do not delete the existing "
                    "file.",
                    std::move(details));
            }
            case ArtifactState::Failed:
            case ArtifactState::NotCreated:
                return tool_failure(error_code::internal_error,
                    std::format("Could not write {}: {}", path_to_utf8(path), created.detail),
                    false,
                    "Check free disk space and permissions, or try a different path.");
            }

            note_chapters_saved(*context, checked.config.chapters, stop_token);
            auto data = Json::object();
            data["path"] = path_to_utf8(path);
            data["format"] = format_name(*format);
            data["bytes"] = text.size();
            data["chapter_count"] = checked.config.chapters.size();
            data["schema_version"] = 1;
            data["duration_checked"] = duration_checked;
            return tool_success(std::move(data));
        },
    };
}

} // namespace vidchopper::mcp
