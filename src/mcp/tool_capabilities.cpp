#include "core/encoder_model.hpp"
#include "core/path_utils.hpp"
#include "mcp/inspection_tools.hpp"
#include "mcp/plan_store.hpp"
#include "mcp/protocol.hpp"
#include "mcp/run_registry.hpp"
#include "mcp/window_tools.hpp"
#include "services/child_containment.hpp"
#include "services/encoder_capability.hpp"
#include "services/tool_discovery.hpp"

#include <array>
#include <string>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto tool_contract_version = 2;
constexpr auto maximum_candidates_listed = size_t {8};

[[nodiscard]] auto operating_system_name() -> std::string {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "other";
#endif
}

[[nodiscard]] auto architecture_name() -> std::string {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#else
    return "other";
#endif
}

[[nodiscard]] auto media_tool_json(const ToolResolution& resolution) -> Json {
    auto json = Json::object();
    json["status"] = resolution.ok() ? "ready" : "unavailable";
    json["path"] = resolution.ok() ? path_to_utf8(resolution.selected_path) : std::string {};
    json["version"] = resolution.ok() ? format_tool_version(resolution.version) : std::string {};
    json["found_by"] = std::string {tool_discovery_source_name(resolution.source)};
    if (!resolution.ok()) {
        auto reason = resolution.failure_reason;
        constexpr auto maximum_reason_bytes = size_t {1024};
        if (reason.size() > maximum_reason_bytes) {
            reason.resize(maximum_reason_bytes);
        }
        json["reason"] = std::move(reason);
        auto candidates = Json::array();
        for (const ToolCandidateDiagnostic& candidate : resolution.diagnostics) {
            if (candidates.size() >= maximum_candidates_listed) {
                break;
            }
            candidates.push_back(path_to_utf8(candidate.candidate));
        }
        json["candidates_checked"] = std::move(candidates);
    }
    return json;
}

[[nodiscard]] auto media_tool_schema() -> Json {
    return schema::object_type({
        {"status", schema::enum_type({"ready", "unavailable"}, "ready when a supported executable was found."), true},
        {"path", schema::string_type("Full path of the executable in use, empty when unavailable.", 0, 4096), true},
        {"version", schema::string_type("Version such as 8.1.2, empty when unavailable.", 0, 64), true},
        {"found_by",
            schema::string_type("How it was found: configured_path, path, homebrew, standard_location or none.", 0, 64),
            true},
        {"reason", schema::string_type("Why it is unavailable, with install guidance.", 0, 1024), false},
        {"candidates_checked",
            schema::array_type(schema::string_type("A path that was tried.", 0, 4096),
                maximum_candidates_listed,
                "Paths that were tried."),
            false},
    });
}

[[nodiscard]] auto encoder_check_name(const EncoderCapabilityStatus status) -> std::string {
    switch (status) {
    case EncoderCapabilityStatus::Available:
        return "available";
    case EncoderCapabilityStatus::Unavailable:
        return "unavailable";
    case EncoderCapabilityStatus::Unsupported:
        return "unsupported";
    }
    return "unavailable";
}

[[nodiscard]] auto encoders_json(const ToolContext& context,
    const ExportSettings& settings,
    const ToolResolution& ffmpeg,
    const bool check) -> Json {
    auto encoders = Json::array();
    const EncoderPlatform platform = current_encoder_platform();
    const auto service = EncoderCapabilityService {context.process_executor};
    for (const EncoderKind kind :
        {EncoderKind::Auto, EncoderKind::X264, EncoderKind::HevcNvenc, EncoderKind::HevcVideoToolbox}) {
        const EncoderDescriptor descriptor = encoder_descriptor(kind);
        auto entry = Json::object();
        entry["kind"] = std::string {encoder_kind_name(kind)};
        entry["display_name"] =
            kind == EncoderKind::Auto ? std::string {"Auto"} : std::string {descriptor.display_name};
        entry["hardware"] = descriptor.hardware_accelerated;
        const bool eligible = kind == EncoderKind::Auto
            || (descriptor.enabled_in_release && encoder_platform_eligible(descriptor, platform));
        entry["supported_on_this_platform"] = eligible;
        auto check_status = std::string {"not_checked"};
        auto detail = std::string {};
        if (check && eligible && kind != EncoderKind::Auto) {
            if (!ffmpeg.ok()) {
                check_status = "unavailable";
                detail = "ffmpeg is not available.";
            } else {
                auto probe_settings = settings;
                probe_settings.ffmpeg_path = path_to_utf8(ffmpeg.selected_path);
                const EncoderCapabilityResult result =
                    service.test(probe_settings, kind, EncoderEnvironment {.platform = platform});
                check_status = encoder_check_name(result.status);
                detail = result.rejection_reason;
            }
        }
        entry["check"] = check_status;
        if (!detail.empty()) {
            constexpr auto maximum_detail_bytes = size_t {512};
            if (detail.size() > maximum_detail_bytes) {
                detail.resize(maximum_detail_bytes);
            }
            entry["detail"] = std::move(detail);
        }
        encoders.push_back(std::move(entry));
    }
    return encoders;
}

} // namespace

auto make_get_capabilities_tool(std::shared_ptr<ToolContext> context) -> ToolDefinition {
    auto input = schema::object_type(
        {
            {"check_encoders",
                schema::boolean_type("Also test each hardware encoder this computer supports by running ffmpeg briefly "
                                     "(a few seconds). Default false."),
                false},
        },
        "No arguments are required. Example: {}");

    auto data = schema::object_type({
        {"product",
            schema::object_type({
                {"name", schema::const_type("VidChopper"), true},
                {"version", schema::string_type("VidChopper version.", 1, 64), true},
            }),
            true},
        {"server",
            schema::object_type({
                {"name", schema::string_type("Server name.", 1, 64), true},
                {"transport", schema::const_type("stdio"), true},
                {"protocol_versions",
                    schema::array_type(
                        schema::string_type("An MCP protocol revision.", 1, 16), 8, "Revisions this server speaks."),
                    true},
                {"tool_contract_version", schema::integer_type("Version of the tool names and shapes.", 1, 1000), true},
                {"chapter_file_schema_version",
                    schema::integer_type("ChapterFile schema version accepted.", 1, 1000),
                    true},
                {"tools",
                    schema::array_type(schema::string_type("A tool name.", 1, 64), 64, "Tools this server offers."),
                    true},
            }),
            true},
        {"platform",
            schema::object_type({
                {"os", schema::enum_type({"windows", "macos", "linux", "other"}, "Operating system."), true},
                {"architecture", schema::enum_type({"arm64", "x86_64", "other"}, "CPU architecture."), true},
            }),
            true},
        {"media_tools",
            schema::object_type({
                {"supported_versions", schema::string_type("Supported FFmpeg versions.", 1, 64), true},
                {"ready", schema::boolean_type("True when both ffmpeg and ffprobe are usable."), true},
                {"ffmpeg", media_tool_schema(), true},
                {"ffprobe", media_tool_schema(), true},
            }),
            true},
        {"encoders",
            schema::array_type(schema::object_type({
                                   {"kind",
                                       schema::enum_type({"auto", "x264", "hevc_nvenc", "hevc_videotoolbox"},
                                           "Encoder name to use in settings.encoder."),
                                       true},
                                   {"display_name", schema::string_type("Human name.", 1, 64), true},
                                   {"hardware", schema::boolean_type("True for a hardware encoder."), true},
                                   {"supported_on_this_platform",
                                       schema::boolean_type("False when this operating system cannot use it."),
                                       true},
                                   {"check",
                                       schema::enum_type({"not_checked", "available", "unavailable", "unsupported"},
                                           "Result of the live test."),
                                       true},
                                   {"detail", schema::string_type("Why a live test failed.", 0, 512), false},
                               }),
                8,
                "Video encoders."),
            true},
        {"settings",
            schema::object_type({
                {"cli_settings_path",
                    schema::string_type("Settings file that is read. It is never written.", 0, 4096),
                    true},
                {"cli_settings_loaded", schema::boolean_type("True when that file exists and was read."), true},
                {"problem",
                    schema::string_type("Set when the settings location could not be resolved.", 0, 1024),
                    false},
                {"effective", effective_settings_schema(), true},
            }),
            true},
        {"policy", policy_schema(), true},
        {"windows", open_windows_schema(), true},
        {"features",
            schema::object_type({
                {"inspection", schema::boolean_type("probe_video, read_chapter_file, validate_chapters."), true},
                {"planning", schema::boolean_type("plan_export."), true},
                {"chapter_file_saving", schema::boolean_type("save_chapter_file, create-only."), true},
                {"export_execution",
                    schema::boolean_type("start_export and the run tools: asynchronous exports."),
                    true},
            }),
            true},
        {"runs",
            schema::object_type({
                {"concurrent_limit", schema::integer_type("Exports that run at once.", 1, 1000), true},
                {"waiting_limit",
                    schema::integer_type("Exports that may wait for a slot before QUEUE_FULL.", 0, 100000),
                    true},
                {"retained_limit",
                    schema::integer_type("Exports kept for the session, finished or not.", 1, 100000),
                    true},
                {"running", schema::integer_type("Exports running now.", 0, 1000), true},
                {"waiting", schema::integer_type("Exports waiting now.", 0, 100000), true},
                {"retained", schema::integer_type("Exports kept now.", 0, 100000), true},
                {"child_containment",
                    schema::object_type({
                        {"method",
                            schema::enum_type({"none", "job_object", "guardian_process"},
                                "How ffmpeg is kept from outliving the server."),
                            true},
                        {"covers_forced_exit",
                            schema::boolean_type("True when ffmpeg is also stopped if the server is killed."),
                            true},
                        {"detail", schema::string_type("How it works, or why it is off.", 0, 512), true},
                    }),
                    true},
            }),
            true},
        {"limits",
            schema::object_type({
                {"maximum_message_bytes", schema::integer_type("Longest accepted request line.", 1, 1073741824), true},
                {"concurrent_tool_calls", schema::integer_type("Tool calls running at once.", 1, 1024), true},
                {"pending_tool_calls",
                    schema::integer_type("Tool calls running or waiting before QUEUE_FULL.", 1, 4096),
                    true},
                {"maximum_chapters_per_job", schema::integer_type("Chapters per video.", 1, 1024), true},
                {"maximum_chapter_file_bytes", schema::integer_type("Largest ChapterFile read.", 1, 1073741824), true},
                {"stored_plans", schema::integer_type("Plans kept in memory; the oldest is evicted.", 1, 1024), true},
            }),
            true},
    });

    return ToolDefinition {
        .name = "get_capabilities",
        .description =
            "Check what this server can do right now: VidChopper version, whether ffmpeg and ffprobe are installed "
            "and supported (6.1 to 9.x), the video encoders, the stored settings in force, the non-destructive "
            "policy and the limits. Call it first, and again when another tool reports TOOL_UNAVAILABLE. "
            "No arguments are required. Example arguments: {}",
        .input_schema = std::move(input),
        .data_schema = std::move(data),
        .annotations = ToolAnnotations {.title = "Get capabilities", .read_only = true, .idempotent = true},
        .handler = [context = std::move(context)](
                       const Json& arguments, const std::stop_token stop_token) -> ToolOutcome {
            const bool check = arguments.value("check_encoders", false);
            const BaseSettings base = load_base_settings(*context);
            const ToolDiscoveryResult tools = discover_media_tools(path_from_utf8(base.settings.ffmpeg_path),
                path_from_utf8(base.settings.ffprobe_path),
                ToolDiscoveryOptions {.executor = context->process_executor});

            auto data = Json::object();
            data["product"] = Json {{"name", "VidChopper"}, {"version", context->product_version}};

            auto server = Json::object();
            server["name"] = "vidchopper-mcp";
            server["transport"] = "stdio";
            auto versions = Json::array({std::string {modern_protocol_version}});
            for (const std::string_view version : handshake_protocol_versions) {
                versions.push_back(std::string {version});
            }
            server["protocol_versions"] = std::move(versions);
            server["tool_contract_version"] = tool_contract_version;
            server["chapter_file_schema_version"] = 1;
            auto names = Json::array();
            if (context->registry != nullptr) {
                for (const ToolDefinition& definition : context->registry->definitions()) {
                    names.push_back(definition.name);
                }
            }
            server["tools"] = std::move(names);
            data["server"] = std::move(server);

            data["platform"] = Json {{"os", operating_system_name()}, {"architecture", architecture_name()}};

            auto media = Json::object();
            media["supported_versions"] = "6.1 through 9.x";
            media["ready"] = tools.ffmpeg.ok() && tools.ffprobe.ok();
            media["ffmpeg"] = media_tool_json(tools.ffmpeg);
            media["ffprobe"] = media_tool_json(tools.ffprobe);
            data["media_tools"] = std::move(media);
            data["encoders"] = encoders_json(*context, base.settings, tools.ffmpeg, check);

            auto settings = Json::object();
            settings["cli_settings_path"] = path_to_utf8(base.paths.cli_settings_path);
            settings["cli_settings_loaded"] = base.loaded_cli_settings;
            if (!base.problem.empty()) {
                settings["problem"] = base.problem;
            }
            settings["effective"] = effective_settings_json(base.settings);
            data["settings"] = std::move(settings);
            data["policy"] = policy_json(base);
            data["windows"] = open_windows_json(*context, stop_token);

            data["features"] = Json {{"inspection", true},
                {"planning", true},
                {"chapter_file_saving", true},
                {"export_execution", context->runs != nullptr}};
            auto runs = Json::object();
            if (context->runs) {
                const RunRegistry::Occupancy occupancy = context->runs->occupancy();
                runs["concurrent_limit"] = context->runs->limits().active;
                runs["waiting_limit"] = context->runs->limits().waiting;
                runs["retained_limit"] = context->runs->limits().retained;
                runs["running"] = occupancy.running;
                runs["waiting"] = occupancy.waiting;
                runs["retained"] = occupancy.retained;
            } else {
                runs["concurrent_limit"] = default_active_runs;
                runs["waiting_limit"] = default_waiting_runs;
                runs["retained_limit"] = maximum_retained_runs;
                runs["running"] = 0;
                runs["waiting"] = 0;
                runs["retained"] = 0;
            }
            const ContainmentStatus containment = child_containment_status();
            runs["child_containment"] = Json {{"method", std::string {containment_method_name(containment.method)}},
                {"covers_forced_exit", containment.covers_forced_exit},
                {"detail",
                    containment.detail.empty() ? std::string {"Not active in this process."} : containment.detail}};
            data["runs"] = std::move(runs);
            data["limits"] = Json {{"maximum_message_bytes", context->limits.maximum_message_bytes},
                {"concurrent_tool_calls", context->limits.concurrent_tool_calls},
                {"pending_tool_calls", context->limits.pending_tool_calls},
                {"maximum_chapters_per_job", maximum_chapters},
                {"maximum_chapter_file_bytes", maximum_chapter_file_bytes},
                {"stored_plans", context->plans ? context->plans->capacity() : size_t {0}}};

            auto warnings = std::vector<std::string> {};
            if (!tools.ok()) {
                warnings.emplace_back(
                    "ffmpeg or ffprobe is not usable, so probing and exporting will fail until it is installed.");
            }
            return tool_success(std::move(data), std::move(warnings));
        },
    };
}

} // namespace vidchopper::mcp
