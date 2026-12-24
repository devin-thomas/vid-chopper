#include "mcp/tool_context.hpp"

#include "core/config_paths.hpp"
#include "core/encoder_model.hpp"
#include "core/path_utils.hpp"
#include "core/timecode.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <system_error>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto maximum_diagnostics_listed = size_t {64};

[[nodiscard]] auto overwrite_mode_name(const OverwriteMode mode) -> std::string {
    switch (mode) {
    case OverwriteMode::Ask:
        return "ask";
    case OverwriteMode::Overwrite:
        return "overwrite";
    case OverwriteMode::Skip:
        return "skip";
    }
    return "unknown";
}

[[nodiscard]] auto container_name(const ContainerMode mode) -> std::string {
    switch (mode) {
    case ContainerMode::Source:
        return "source";
    case ContainerMode::Mp4:
        return "mp4";
    case ContainerMode::Mkv:
        return "mkv";
    }
    return "unknown";
}

[[nodiscard]] auto timestamp_schema(std::string description) -> Json {
    auto definition = Json::object();
    definition["type"] = Json::array({"string", "integer"});
    definition["minimum"] = 0;
    definition["maxLength"] = 32;
    definition["description"] = std::move(description);
    return definition;
}

[[nodiscard]] auto preset_schema() -> Json {
    // Main's CLI passes any preset text to FFmpeg as one argument, with no shell involved (control characters are
    // refused by settings resolution), so the schema adds no pattern of its own.
    return schema::string_type(
        "Encoder preset name for this call, for example 'slow' (x264) or 'p5' (NVENC).", 1, maximum_request_bytes);
}

[[nodiscard]] auto looks_like_scheme(const std::string_view text) -> bool {
    const size_t colon = text.find(':');
    if (colon == std::string_view::npos || colon < 2) {
        return false;
    }
    if (std::isalpha(static_cast<unsigned char>(text.front())) == 0) {
        return false;
    }
    return std::ranges::all_of(text.substr(0, colon), [](const char character) -> bool {
        return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '+' || character == '.'
            || character == '-';
    });
}

[[nodiscard]] auto u8_from_json(const Json& value) -> u8 {
    return static_cast<u8>(value.get<i64>());
}

} // namespace

auto load_base_settings(const ToolContext& context) -> BaseSettings {
    auto base = BaseSettings {};
    const SettingsResolution resolution = resolve_settings(SettingsResolutionRequest {
        .executable_path = context.executable_path,
        .use_gui_config = false,
        .config_options = context.config_options,
    });
    if (resolution.ok()) {
        base.paths = resolution.paths;
        base.settings = resolution.loaded.export_settings;
        base.loaded_cli_settings = resolution.loaded.loaded_cli_settings;
    } else {
        base.problem = "The CLI settings location could not be resolved (" + resolution.paths.error_message
            + "); built-in defaults are in use.";
        base.settings.overwrite_mode = OverwriteMode::Overwrite;
        base.settings.stop_on_first_error = false;
    }
    base.inherited_overwrite_mode = base.settings.overwrite_mode;
    // Skip is the neutral value: it never asks, never prompts and never builds a command that overwrites.
    base.settings.overwrite_mode = OverwriteMode::Skip;
    return base;
}

auto policy_json(const BaseSettings& base) -> Json {
    auto policy = Json::object();
    policy["mode"] = "create_only";
    policy["overwrite"] = "never";
    policy["source_edits"] = false;
    policy["inherited_overwrite_preference"] = overwrite_mode_name(base.inherited_overwrite_mode);
    policy["inherited_preference_neutralized"] = base.inherited_overwrite_mode != OverwriteMode::Skip;
    return policy;
}

auto policy_schema() -> Json {
    return schema::object_type(
        {
            {"mode", schema::const_type("create_only"), true},
            {"overwrite", schema::const_type("never"), true},
            {"source_edits", schema::boolean_type("Always false: no tool edits a source video."), true},
            {"inherited_overwrite_preference",
                schema::enum_type({"ask", "overwrite", "skip", "unknown"},
                    "The overwrite preference found in the CLI settings; it is never copied into a command."),
                true},
            {"inherited_preference_neutralized",
                schema::boolean_type("True when the stored preference allowed overwriting and was ignored."),
                true},
        },
        "The fixed non-destructive policy and what it overrode.");
}

auto effective_settings_json(const ExportSettings& settings) -> Json {
    auto json = Json::object();
    json["encoder"] = std::string {encoder_kind_name(settings.encoder_kind)};
    json["crf"] = settings.x264_crf;
    json["cq"] = settings.nvenc_cq;
    json["x264_preset"] = settings.x264_preset;
    json["nvenc_preset"] = settings.nvenc_preset;
    json["threads"] = settings.ffmpeg_threads;
    json["verify"] = settings.verify_output_durations;
    json["stop_on_first_error"] = settings.stop_on_first_error;
    json["container"] = container_name(settings.container_mode);
    json["audio"] = settings.audio_mode == AudioMode::Aac ? "aac" : "copy";
    json["seek"] = settings.seek_mode == SeekMode::Fast ? "fast" : "accurate";
    json["naming_pattern"] = settings.naming_pattern;
    json["output_folder_pattern"] = settings.output_folder_pattern;
    json["write_json_manifest"] = settings.write_json_manifest;
    json["write_csv_manifest"] = settings.write_csv_manifest;
    return json;
}

auto effective_settings_schema() -> Json {
    return schema::object_type(
        {
            {"encoder",
                schema::enum_type({"auto", "x264", "hevc_nvenc", "hevc_videotoolbox"}, "Requested video encoder."),
                true},
            {"crf", schema::integer_type("x264 constant rate factor.", 0, 51), true},
            {"cq", schema::integer_type("HEVC NVENC constant quantizer.", 0, 51), true},
            {"x264_preset", schema::string_type("x264 preset.", 0, 64), true},
            {"nvenc_preset", schema::string_type("NVENC preset.", 0, 64), true},
            {"threads", schema::integer_type("FFmpeg thread count; 0 means the FFmpeg default.", 0, 255), true},
            {"verify", schema::boolean_type("Whether output durations are verified after export."), true},
            {"stop_on_first_error", schema::boolean_type("Whether a failed segment stops the run."), true},
            {"container", schema::enum_type({"source", "mp4", "mkv"}, "Output container."), true},
            {"audio", schema::enum_type({"copy", "aac"}, "Audio handling."), true},
            {"seek", schema::enum_type({"accurate", "fast"}, "Seek mode."), true},
            {"naming_pattern", schema::string_type("Output file naming pattern.", 0, 256), true},
            {"output_folder_pattern", schema::string_type("Default output folder pattern.", 0, 256), true},
            {"write_json_manifest", schema::boolean_type("Whether a JSON manifest is written."), true},
            {"write_csv_manifest", schema::boolean_type("Whether a CSV manifest is written."), true},
        },
        "The settings in force after stored settings, ChapterFile values and call overrides.");
}

auto local_path_problem(const std::string_view text) -> std::optional<std::string> {
    if (text.empty()) {
        return "must not be empty.";
    }
    const bool has_control = std::ranges::any_of(text, [](const char character) -> bool {
        const auto code = static_cast<unsigned char>(character);
        return code < 0x20 || code == 0x7F;
    });
    if (has_control) {
        return "must not contain control characters.";
    }
    if (text.find("://") != std::string_view::npos || looks_like_scheme(text)) {
        return "must be a local file path, not a URL or protocol address.";
    }
    if (text.front() == '~') {
        return "starts with '~', which is not expanded: paths are not shell-expanded and must be absolute.";
    }
    if (!path_from_utf8(text).is_absolute()) {
        return "must be an absolute path (for example /Users/me/Videos/event.mp4 or C:\\Videos\\event.mp4).";
    }
    return std::nullopt;
}

auto home_relative_suggestion(
    const std::string_view text, const std::optional<Path>& home) -> std::optional<std::string> {
    if (!home.has_value() || text.empty() || text.front() != '~') {
        return std::nullopt;
    }
    if (text.size() > 1 && text[1] != '/' && text[1] != '\\') {
        return std::nullopt; // ~name/... names another user's home, which the server cannot work out.
    }
    std::string_view rest = text.substr((std::min<size_t>)(text.size(), 2));
    while (!rest.empty() && (rest.front() == '/' || rest.front() == '\\')) {
        rest.remove_prefix(1);
    }
    // One component at a time, so a '/' typed after "~" becomes the platform's separator instead of staying beside the
    // backslashes of a Windows home directory.
    Path resolved = *home;
    for (const Path& part : path_from_utf8(rest)) {
        resolved /= part;
    }
    return path_to_utf8(resolved);
}

auto parse_local_path(const Json& value) -> std::optional<Path> {
    if (!value.is_string() || local_path_problem(value.get_ref<const std::string&>()).has_value()) {
        return std::nullopt;
    }
    Path path = path_from_utf8(value.get_ref<const std::string&>()).lexically_normal();
    if (!path.has_filename() && path.has_relative_path()) {
        path = path.parent_path();
    }
    return path;
}

auto path_argument(const Json& value, const std::string_view field) -> PathArgument {
    if (const std::optional<std::string> problem = local_path_problem(value.get_ref<const std::string&>());
        problem.has_value()) {
        auto details = Json::object();
        details["field"] = std::string {field};
        auto hint = std::string {
            "Give an absolute local file path. Optional fields can be left out instead of being filled with a placeholder."};
        if (const std::optional<std::string> suggestion = home_relative_suggestion(
                value.get_ref<const std::string&>(), current_config_environment().home_directory);
            suggestion.has_value()) {
            details["suggestion"] = *suggestion;
            hint = std::format("Paths are not shell-expanded. Did you mean {}?", *suggestion);
        }
        return PathArgument {.failure = tool_failure(error_code::invalid_argument,
                                 std::format("{} {}", field, *problem),
                                 true,
                                 std::move(hint),
                                 std::move(details))};
    }
    return PathArgument {.path = parse_local_path(value)};
}

auto existing_file_argument(const Json& value, const std::string_view field) -> PathArgument {
    PathArgument argument = path_argument(value, field);
    if (!argument.path.has_value()) {
        return argument;
    }
    auto error = std::error_code {};
    if (!std::filesystem::is_regular_file(*argument.path, error) || error) {
        auto details = Json::object();
        details["path"] = path_to_utf8(*argument.path);
        return PathArgument {
            .failure = tool_failure(error_code::source_not_found,
                std::format("{} is not an existing regular file: {}", field, path_to_utf8(*argument.path)),
                true,
                "Check the path. It must name a file, not a directory or a URL. Optional fields can be left out instead of being filled with a placeholder.",
                std::move(details))};
    }
    return argument;
}

auto path_property_schema(std::string description) -> Json {
    return schema::string_type(std::move(description), 1, maximum_path_characters);
}

auto chapter_schema() -> Json {
    return schema::object_type(
        {
            {"name",
                schema::string_type("Chapter title, also used in the output file name.", 1, maximum_request_bytes),
                true},
            {"start",
                timestamp_schema(
                    "Start time: 'HH:MM:SS.mmm', 'MM:SS' or integer milliseconds. Example: \"00:01:15.500\"."),
                true},
            {"end", timestamp_schema("End time, after start. Same formats as start. Example: \"00:02:30.000\"."), true},
            {"outputName",
                schema::string_type(
                    "Optional output file name override (without extension).", 1, maximum_request_bytes),
                false},
        },
        "One chapter. Chapters must be in order, must not overlap and must each be at least 1 second long.");
}

auto chapter_file_properties() -> std::vector<schema::Property> {
    return {
        {"chapters", schema::array_type(chapter_schema(), maximum_chapters, "The chapters, in time order.", 1), true},
        {"output",
            schema::object_type(
                {
                    {"folder",
                        schema::string_type(
                            "Output folder NAME created beside the source, '%source%' is the source file name. Not a path.",
                            1,
                            maximum_request_bytes),
                        false},
                    {"namingPattern",
                        schema::string_type(
                            "Output file naming pattern, for example '%index% - %name%'.", 1, maximum_request_bytes),
                        false},
                },
                "Optional output naming."),
            false},
        {"encoder",
            schema::object_type(
                {
                    {"crf", schema::integer_type("x264 CRF, 0 to 51.", 0, 51), false},
                    {"cq", schema::integer_type("NVENC CQ, 0 to 51.", 0, 51), false},
                    {"preset", preset_schema(), false},
                    {"threads",
                        schema::integer_type("FFmpeg threads, 0 to 255; 0 is the FFmpeg default.", 0, 255),
                        false},
                },
                "Optional encoder overrides."),
            false},
    };
}

auto chapter_source_schema() -> Json {
    auto inline_properties = std::vector<schema::Property> {
        {"kind", schema::const_type("inline"), true},
    };
    for (schema::Property& property : chapter_file_properties()) {
        inline_properties.push_back(std::move(property));
    }
    return schema::one_of(
        {
            schema::object_type(inline_properties,
                "Chapters given directly. Example: {\"kind\":\"inline\",\"chapters\":[{\"name\":\"Intro\",\"start\":\"00:00:00.000\",\"end\":\"00:01:00.000\"}]}"),
            schema::object_type(
                {
                    {"kind", schema::const_type("file"), true},
                    {"path", path_property_schema("Absolute path to a ChapterFile (.json, .yaml or .yml)."), true},
                },
                "Chapters from a ChapterFile on disk. Example: {\"kind\":\"file\",\"path\":\"/Users/me/Videos/event.chapters.json\"}"),
            schema::object_type(
                {
                    {"kind", schema::const_type("embedded"), true},
                },
                "Use the chapters stored inside the video. Example: {\"kind\":\"embedded\"}"),
            schema::object_type(
                {
                    {"kind", schema::const_type("window"), true},
                },
                "Use the chapters of the open VidChopper window that shows this video. Example: {\"kind\":\"window\"}"),
        },
        "Where the chapters come from: inline, file, embedded or window.");
}

auto settings_overrides_schema() -> Json {
    return schema::object_type(
        {
            {"encoder",
                schema::enum_type({"auto", "x264", "hevc_nvenc", "hevc_videotoolbox"},
                    "Video encoder. 'auto' picks hardware when it works and falls back to x264."),
                false},
            {"crf", schema::integer_type("x264 quality, 0 (best) to 51. Example: 20.", 0, 51), false},
            {"cq", schema::integer_type("HEVC NVENC quality, 0 to 51.", 0, 51), false},
            {"threads", schema::integer_type("FFmpeg threads; 0 is the FFmpeg default.", 0, 255), false},
            {"preset", preset_schema(), false},
            {"verify", schema::boolean_type("Verify output durations after export. Default true."), false},
        },
        "Optional per-call encoder settings. They override stored settings and the ChapterFile. Example: {\"crf\":20}");
}

auto settings_overrides_from_json(const Json& settings) -> SettingsOverrides {
    auto overrides = SettingsOverrides {};
    if (settings.contains("crf")) {
        overrides.crf = u8_from_json(settings["crf"]);
    }
    if (settings.contains("cq")) {
        overrides.cq = u8_from_json(settings["cq"]);
    }
    if (settings.contains("threads")) {
        overrides.threads = u8_from_json(settings["threads"]);
    }
    if (settings.contains("preset")) {
        overrides.preset = settings["preset"].get<std::string>();
    }
    if (settings.contains("verify")) {
        overrides.verify_output_durations = settings["verify"].get<bool>();
    }
    if (settings.contains("encoder")) {
        overrides.encoder_kind = encoder_kind_from_name(settings["encoder"].get<std::string>());
    }
    return overrides;
}

auto chapter_document_json(const Json& chapter_file) -> Json {
    auto document = Json::object();
    document["version"] = 1;
    if (chapter_file.contains("output")) {
        document["output"] = chapter_file["output"];
    }
    if (chapter_file.contains("encoder")) {
        document["encoder"] = chapter_file["encoder"];
    }
    document["chapters"] = chapter_file.contains("chapters") ? chapter_file["chapters"] : Json::array();
    return document;
}

auto timestamp_text(const u64 milliseconds) -> std::string {
    return format_millisecond_timecode(milliseconds);
}

auto frame_rate_json(const FrameRate& frame_rate) -> Json {
    if (!frame_rate.valid()) {
        return Json {};
    }
    auto json = Json::object();
    json["numerator"] = frame_rate.numerator;
    json["denominator"] = frame_rate.denominator;
    json["frames_per_second"] = frame_rate.as_f64();
    return json;
}

auto frame_rate_schema() -> Json {
    auto definition = schema::object_type({
        {"numerator", schema::integer_type("Frame rate numerator.", 1, 4294967295), true},
        {"denominator", schema::integer_type("Frame rate denominator.", 1, 4294967295), true},
        {"frames_per_second", schema::number_type("numerator divided by denominator."), true},
    });
    definition["type"] = Json::array({"object", "null"});
    definition["description"] = "The video frame rate exactly as ffprobe reports it, or null when it is not reported.";
    return definition;
}

auto chapter_json(const ChapterSegment& chapter) -> Json {
    auto json = Json::object();
    json["name"] = chapter.name;
    json["start"] = timestamp_text(chapter.start_ms);
    json["end"] = timestamp_text(chapter.end_ms);
    if (!chapter.output_name.empty()) {
        json["outputName"] = chapter.output_name;
    }
    return json;
}

auto chapter_detail_json(const ChapterSegment& chapter, const size_t index) -> Json {
    auto json = Json::object();
    json["index"] = index;
    json["name"] = chapter.name;
    json["start"] = timestamp_text(chapter.start_ms);
    json["end"] = timestamp_text(chapter.end_ms);
    json["start_ms"] = chapter.start_ms;
    json["end_ms"] = chapter.end_ms;
    json["duration_ms"] = chapter.end_ms - chapter.start_ms;
    if (!chapter.output_name.empty()) {
        json["output_name"] = chapter.output_name;
    }
    return json;
}

auto chapter_schema_for_output(const bool with_detail) -> Json {
    if (!with_detail) {
        return schema::object_type({
            {"name", schema::string_type("Chapter title.", 0, 1024), true},
            {"start", schema::string_type("Start as HH:MM:SS.mmm.", 0, 32), true},
            {"end", schema::string_type("End as HH:MM:SS.mmm.", 0, 32), true},
            {"outputName", schema::string_type("Output file name override.", 0, 1024), false},
        });
    }
    return schema::object_type({
        {"index", schema::integer_type("Zero-based position.", 0, 1000000), true},
        {"name", schema::string_type("Chapter title.", 0, 1024), true},
        {"start", schema::string_type("Start as HH:MM:SS.mmm.", 0, 32), true},
        {"end", schema::string_type("End as HH:MM:SS.mmm.", 0, 32), true},
        {"start_ms", schema::integer_type("Start in milliseconds.", 0, 9007199254740991), true},
        {"end_ms", schema::integer_type("End in milliseconds.", 0, 9007199254740991), true},
        {"duration_ms", schema::integer_type("Length in milliseconds.", 0, 9007199254740991), true},
        {"output_name", schema::string_type("Output file name override.", 0, 1024), false},
    });
}

auto request_error_code_name(const RequestErrorCode code) -> std::string_view {
    switch (code) {
    case RequestErrorCode::InvalidArgument:
        return "invalid_argument";
    case RequestErrorCode::InvalidChapterSource:
        return "invalid_chapter_source";
    case RequestErrorCode::InvalidSettings:
        return "invalid_settings";
    case RequestErrorCode::BatchPairing:
        return "batch_pairing";
    case RequestErrorCode::SourceUnavailable:
        return "source_unavailable";
    case RequestErrorCode::ProbeFailed:
        return "probe_failed";
    case RequestErrorCode::EmbeddedChaptersMissing:
        return "embedded_chapters_missing";
    case RequestErrorCode::OutputPlanRejected:
        return "output_plan_rejected";
    }
    return "unknown";
}

auto diagnostics_json(const RequestDiagnostics& diagnostics) -> Json {
    auto entries = Json::array();
    for (const RequestDiagnostic& diagnostic : diagnostics.entries) {
        if (entries.size() >= maximum_diagnostics_listed) {
            break;
        }
        auto entry = Json::object();
        entry["code"] = std::string {request_error_code_name(diagnostic.code)};
        entry["message"] = diagnostic.message;
        if (diagnostic.job_index.has_value()) {
            entry["job_index"] = *diagnostic.job_index;
        }
        if (diagnostic.chapter_index.has_value()) {
            entry["chapter_index"] = *diagnostic.chapter_index;
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

auto diagnostics_schema() -> Json {
    return schema::array_type(
        schema::object_type({
            {"code", schema::string_type("Diagnostic kind, such as invalid_chapter_source.", 1, 64), true},
            {"message", schema::string_type("What is wrong.", 0, 2048), true},
            {"job_index", schema::integer_type("Zero-based job the problem belongs to.", 0, 100000), false},
            {"chapter_index", schema::integer_type("Zero-based chapter the problem belongs to.", 0, 100000), false},
        }),
        maximum_diagnostics_listed,
        "Problems found, most important first.");
}

auto failure_from_diagnostics(const RequestDiagnostics& diagnostics) -> ToolOutcome {
    if (diagnostics.entries.empty()) {
        return tool_failure(error_code::internal_error, "The request failed without a reason.", false);
    }
    const RequestDiagnostic& first = diagnostics.entries.front();
    auto details = Json::object();
    details["diagnostics"] = diagnostics_json(diagnostics);
    details["omitted_count"] = diagnostics.omitted_count;

    auto message = first.message;
    if (diagnostics.entries.size() > 1) {
        message += std::format(" (and {} more problem(s); see details.diagnostics)", diagnostics.entries.size() - 1);
    }

    switch (first.code) {
    case RequestErrorCode::InvalidArgument:
        return tool_failure(
            error_code::invalid_argument, message, true, "Correct the arguments and call again.", details);
    case RequestErrorCode::InvalidChapterSource:
        return tool_failure(error_code::invalid_chapter_source,
            message,
            true,
            "Fix the chapters or the ChapterFile named in the diagnostics and call again.",
            details);
    case RequestErrorCode::InvalidSettings:
        return tool_failure(
            error_code::invalid_settings, message, true, "Correct the settings and call again.", details);
    case RequestErrorCode::BatchPairing:
        return tool_failure(error_code::invalid_batch_pairing,
            message,
            true,
            "Pair each source with exactly one ChapterFile (same file name stem), or pass explicit jobs.",
            details);
    case RequestErrorCode::SourceUnavailable:
        return tool_failure(error_code::source_not_found,
            message,
            true,
            "Check that the path exists, is a regular file and is absolute.",
            details);
    case RequestErrorCode::ProbeFailed: {
        const bool tooling = first.message.find("tool discovery failed") != std::string::npos;
        return tool_failure(tooling ? error_code::tool_unavailable : error_code::probe_failed,
            message,
            false,
            tooling ? "Install FFmpeg 6.1 to 9.x (ffmpeg and ffprobe) or set tools.ffprobePath in the CLI settings."
                    : "Check that the file is a readable video; call get_capabilities to confirm ffprobe works.",
            details);
    }
    case RequestErrorCode::EmbeddedChaptersMissing:
        return tool_failure(error_code::no_embedded_chapters,
            message,
            true,
            "Use chapter_source kind 'inline' or 'file' instead, or call generate_chapters.",
            details);
    case RequestErrorCode::OutputPlanRejected: {
        const bool collision = first.message.starts_with("Output collision");
        return tool_failure(collision ? error_code::output_collision : error_code::invalid_chapter_source,
            message,
            true,
            collision ? "Give the jobs different output_directory values or different chapter names."
                      : "Fix the chapters and call again.",
            details);
    }
    }
    return tool_failure(error_code::internal_error, message, false);
}

auto probe_source(const ToolContext& context,
    const BaseSettings& base,
    const Path& source,
    const std::stop_token stop_token) -> ProbedSource {
    ProbeResult probed = ProbeService {context.process_executor, ProbeOptions {.local_files_only = true}}.probe(
        path_from_utf8(base.settings.ffprobe_path), source, stop_token);
    if (probed.ok()) {
        return ProbedSource {.probe = std::move(probed)};
    }
    const bool tooling = probed.error_message.find("tool discovery failed") != std::string::npos;
    auto details = Json::object();
    details["ffprobe"] = base.settings.ffprobe_path;
    return ProbedSource {.failure = tool_failure(tooling ? error_code::tool_unavailable : error_code::probe_failed,
                             probed.error_message,
                             false,
                             tooling ? "Install FFmpeg 6.1 to 9.x or call get_capabilities for details."
                                     : "Check that the file is a readable video.",
                             std::move(details))};
}

auto stamp_of(const Path& path) -> FileStamp {
    auto stamp = FileStamp {};
    auto error = std::error_code {};
    const std::filesystem::file_status status = std::filesystem::symlink_status(path, error);
    stamp.exists = !error && status.type() != std::filesystem::file_type::not_found;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (!error) {
        stamp.size_bytes = static_cast<u64>(size);
    }
    error.clear();
    const std::filesystem::file_time_type modified = std::filesystem::last_write_time(path, error);
    if (!error) {
        stamp.modified_ticks = static_cast<i64>(modified.time_since_epoch().count());
    }
    return stamp;
}

auto chapter_file_problem(const Path& path) -> std::optional<std::string> {
    auto error = std::error_code {};
    if (!std::filesystem::is_regular_file(path, error) || error) {
        return std::format("{} is not a readable regular file.", path_to_utf8(path));
    }
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) {
        return std::format("{} could not be sized.", path_to_utf8(path));
    }
    if (size > maximum_chapter_file_bytes) {
        return std::format("{} is larger than {} bytes.", path_to_utf8(path), maximum_chapter_file_bytes);
    }
    return std::nullopt;
}

} // namespace vidchopper::mcp
