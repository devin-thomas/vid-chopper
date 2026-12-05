#include "request/chapter_source_selection.hpp"
#include "request/request_resolver.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace vidchopper;

namespace {

constexpr auto match_chapter_file =
    std::string_view {R"({"version":1,"chapters":[{"name":"Match","start":0,"end":2000}]})"};
constexpr auto match_chapter_yaml =
    std::string_view {"version: 1\nchapters:\n  - name: Match\n    start: 0\n    end: 2000\n"};

auto write_text(const Path& path, const std::string_view text) -> void {
    std::filesystem::create_directories(path.parent_path());
    auto stream = std::ofstream {path, std::ios::binary};
    stream << text;
}

[[nodiscard]] auto entry_count(const Path& directory) -> size_t {
    auto count = size_t {0};
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator {directory}) {
        static_cast<void>(entry);
        ++count;
    }
    return count;
}

[[nodiscard]] auto contains(const std::string& text, const std::string_view needle) -> bool {
    return text.find(needle) != std::string::npos;
}

struct ProbeLog {
    size_t calls {0};
};

// Every Source probes as a two second video; a Source whose path contains "plain" has no embedded chapters.
[[nodiscard]] auto make_executor(ProbeLog& log) -> ProcessExecutor {
    return [&log](const ProcessRequest& request) -> ProcessResult {
        ++log.calls;
        const bool plain = std::ranges::any_of(
            request.arguments, [](const std::string& argument) -> bool { return contains(argument, "plain"); });
        const auto chapters = plain
            ? std::string_view {"[]"}
            : std::string_view {R"([{"start_time":"0","end_time":"2","tags":{"title":"Match"}}])"};
        return ProcessResult {
            .state = ProcessExitState::Success,
            .standard_output = std::format(
                R"({{"format":{{"duration":"2"}},"streams":[{{"codec_type":"video","avg_frame_rate":"30/1"}}],"chapters":{}}})",
                chapters),
        };
    };
}

[[nodiscard]] auto make_job(const Path& source, ChapterSourceRequest chapter_source) -> JobRequest {
    return JobRequest {.source_path = source, .chapter_source = std::move(chapter_source)};
}

[[nodiscard]] auto resolve(const ExportRequest& request,
    ProbeLog& log,
    const ExportSettings& base = ExportSettings {},
    const ResolveOptions& options = ResolveOptions {}) -> RequestResolution {
    const auto environment = RequestEnvironment {.process_executor = make_executor(log)};
    return resolve_export_request(request, base, environment, options);
}

auto expect_single_failure(
    const RequestResolution& resolution, const RequestErrorCode code, const std::string_view detail) -> void {
    test_support::expect_true(!resolution.ok(), "the request should be rejected");
    test_support::expect_true(resolution.jobs.empty(), "a rejected request has no plan");
    test_support::expect_true(!resolution.diagnostics.entries.empty(), "a rejection explains itself");
    const RequestDiagnostic& first = resolution.diagnostics.entries.front();
    test_support::expect_eq(first.code, code, "the diagnostic code");
    test_support::expect_true(contains(first.message, detail), "the diagnostic message names the problem");
}

} // namespace

auto main() -> int {
    const Path root = std::filesystem::temp_directory_path() / "vidchopper-request-resolver-tests";
    std::filesystem::remove_all(root);
    const Path input = root / "input.mp4";
    const Path plain = root / "plain.mp4";
    const Path chapter_file = root / "chapters.json";
    write_text(input, "fixture\n");
    write_text(plain, "fixture\n");
    write_text(chapter_file, match_chapter_file);
    const auto entries_before = entry_count(root);
    auto log = ProbeLog {};

    const auto from_inline =
        ExportRequest {.jobs = {make_job(input, InlineChapterSource {std::string {match_chapter_file}})}};
    const auto from_yaml = ExportRequest {
        .jobs = {make_job(input, InlineChapterSource {std::string {match_chapter_yaml}, ChapterFileFormat::Yaml})}};
    const auto from_file = ExportRequest {.jobs = {make_job(input, FileChapterSource {chapter_file})}};
    const auto from_embedded = ExportRequest {.jobs = {make_job(input, EmbeddedChapterSource {})}};
    const auto probes_before_plans = log.calls;
    const RequestResolution inline_plan = resolve(from_inline, log);
    const RequestResolution yaml_plan = resolve(from_yaml, log);
    const RequestResolution file_plan = resolve(from_file, log);
    const RequestResolution embedded_plan = resolve(from_embedded, log);
    test_support::expect_eq(log.calls - probes_before_plans, size_t {4}, "each plan starts exactly one probe");
    for (const RequestResolution* plan : {&inline_plan, &yaml_plan, &file_plan, &embedded_plan}) {
        test_support::expect_true(plan->ok(), "every ChapterSource kind should resolve");
        test_support::expect_true(plan->jobs.front().settings.extra_ffmpeg_args.empty(), "no raw ffmpeg arguments");
        test_support::expect_eq(plan->jobs.size(), size_t {1}, "one Job in, one Job out");
        test_support::expect_eq(plan->identities.size(), size_t {1}, "one identity per Job");
        test_support::expect_true(plan->skipped.empty(), "nothing is skipped");
    }
    const ResolvedExportJob& file_job = file_plan.jobs.front();
    for (const RequestResolution* plan : {&inline_plan, &yaml_plan, &embedded_plan}) {
        const ResolvedExportJob& job = plan->jobs.front();
        test_support::expect_true(job.segments == file_job.segments, "equivalent inputs plan identical segments");
        test_support::expect_true(job.output_directory == file_job.output_directory, "same output directory");
        test_support::expect_true(job.settings == file_job.settings, "same effective settings");
        test_support::expect_true(job.encoder == file_job.encoder, "same encoder");
    }
    test_support::expect_true(embedded_plan.jobs.front().uses_embedded_chapters, "embedded provenance");
    test_support::expect_true(file_job.chapter_source_path == chapter_file, "file provenance");
    test_support::expect_true(!inline_plan.jobs.front().chapter_source_path.has_value(), "inline has no path");
    test_support::expect_eq(file_job.output_directory, root / "input_chapters", "default output directory");

    const ResolvedJobIdentity& file_identity = file_plan.identities.front();
    const ResolvedJobIdentity& inline_identity = inline_plan.identities.front();
    test_support::expect_eq(file_identity.source.path, input, "source identity path");
    test_support::expect_eq(file_identity.source.size_bytes, u64 {8}, "source identity size");
    test_support::expect_eq(file_identity.source.duration_ms, u64 {2000}, "source identity duration");
    test_support::expect_true(file_identity.source.frame_rate.valid(), "source identity frame rate");
    test_support::expect_eq(file_identity.chapter_source.kind, ChapterSourceKind::File, "file identity kind");
    test_support::expect_true(file_identity.chapter_source.path == chapter_file, "file identity path");
    test_support::expect_eq(file_identity.chapter_source.size_bytes, u64 {match_chapter_file.size()}, "file size");
    test_support::expect_eq(inline_identity.chapter_source.kind, ChapterSourceKind::Inline, "inline identity kind");
    test_support::expect_true(!inline_identity.chapter_source.path.has_value(), "inline identity has no path");
    test_support::expect_true(!file_identity.chapter_source.document_digest.empty(), "file identity digest");
    test_support::expect_eq(inline_identity.chapter_source.document_digest,
        file_identity.chapter_source.document_digest,
        "the same text gives the same digest inline and from a file");
    test_support::expect_eq(embedded_plan.identities.front().chapter_source.kind, ChapterSourceKind::Embedded, "kind");
    test_support::expect_true(embedded_plan.identities.front().chapter_source.document_digest.empty(), "no digest");

    auto redirected = from_file;
    const Path elsewhere = root / "elsewhere";
    redirected.jobs.front().output_directory = elsewhere;
    const RequestResolution redirected_plan = resolve(redirected, log);
    test_support::expect_true(redirected_plan.ok(), "an explicit output directory resolves");
    test_support::expect_eq(redirected_plan.jobs.front().output_directory, elsewhere, "output directory override");
    for (const PlannedExportSegment& segment : redirected_plan.jobs.front().segments) {
        test_support::expect_eq(segment.output_path.parent_path(), elsewhere, "segments follow the override");
    }

    auto stored = ExportSettings {};
    stored.x264_crf = 25;
    const auto with_encoder =
        std::string_view {R"({"version":1,"encoder":{"crf":19},"chapters":[{"name":"Match","start":0,"end":2000}]})"};
    auto precedence = ExportRequest {.jobs = {make_job(input, InlineChapterSource {std::string {with_encoder}})}};
    test_support::expect_eq(resolve(from_inline, log, stored).jobs.front().settings.x264_crf, u8 {25}, "stored value");
    test_support::expect_eq(resolve(precedence, log, stored).jobs.front().settings.x264_crf, u8 {19}, "ChapterFile");
    precedence.jobs.front().settings.crf = 21;
    test_support::expect_eq(resolve(precedence, log, stored).jobs.front().settings.x264_crf, u8 {21}, "request");

    const auto probes_before_rejections = log.calls;
    auto unsupported = from_file;
    unsupported.jobs.front().settings.crf = 99;
    expect_single_failure(resolve(unsupported, log), RequestErrorCode::InvalidSettings, "crf");
    expect_single_failure(resolve(ExportRequest {}, log), RequestErrorCode::InvalidArgument, "At least one job");
    expect_single_failure(resolve(ExportRequest {.jobs = {make_job(input, InlineChapterSource {})}}, log),
        RequestErrorCode::InvalidChapterSource,
        "must not be empty");
    test_support::expect_eq(log.calls, probes_before_rejections, "static rejections must not start any tool");

    const auto bad_schema = std::string {R"({"version":1,"chapters":[{"name":"A","start":0,"end":2000}],"extra":1})"};
    const RequestResolution schema_failure =
        resolve(ExportRequest {.jobs = {make_job(input, InlineChapterSource {bad_schema})}}, log);
    expect_single_failure(schema_failure, RequestErrorCode::InvalidChapterSource, "unknown top-level field");
    test_support::expect_eq(schema_failure.diagnostics.entries.front().job_index, std::optional<size_t> {0}, "job");
    const auto too_long = std::string {R"({"version":1,"chapters":[{"name":"A","start":0,"end":9000}]})"};
    expect_single_failure(resolve(ExportRequest {.jobs = {make_job(input, InlineChapterSource {too_long})}}, log),
        RequestErrorCode::InvalidChapterSource,
        "exceeds the source duration");
    const auto too_short = std::string {R"({"version":1,"chapters":[{"name":"A","start":0,"end":500}]})"};
    expect_single_failure(resolve(ExportRequest {.jobs = {make_job(input, InlineChapterSource {too_short})}}, log),
        RequestErrorCode::InvalidChapterSource,
        "at least one second");
    auto too_many = std::string {R"({"version":1,"chapters":[)"};
    for (auto index = 0; index < 256; ++index) {
        too_many += index == 0 ? "" : ",";
        too_many += R"({"name":"C","start":0,"end":2000})";
    }
    too_many += "]}";
    const RequestResolution count_failure =
        resolve(ExportRequest {.jobs = {make_job(input, InlineChapterSource {too_many})}}, log);
    expect_single_failure(count_failure, RequestErrorCode::InvalidChapterSource, "255 chapter limit");
    test_support::expect_eq(count_failure.diagnostics.entries.size(), DiagnosticBounds {}.max_entries, "bounded");
    test_support::expect_true(count_failure.diagnostics.omitted_count > 0, "the omitted count is reported");

    const auto missing_tool = RequestEnvironment {.process_executor = [](const ProcessRequest&) -> ProcessResult {
        return ProcessResult {.state = ProcessExitState::FailedStart, .error_message = "not found"};
    }};
    const RequestResolution probe_failure = resolve_export_request(from_file, ExportSettings {}, missing_tool, {});
    expect_single_failure(probe_failure, RequestErrorCode::ProbeFailed, "failed start");
    test_support::expect_true(probe_failure.diagnostics.has_code(RequestErrorCode::ProbeFailed), "tooling failure");

    expect_single_failure(resolve(ExportRequest {.jobs = {make_job(plain, EmbeddedChapterSource {})}}, log),
        RequestErrorCode::EmbeddedChaptersMissing,
        "No embedded chapters were found");
    const auto mixed =
        ExportRequest {.jobs = {make_job(plain, EmbeddedChapterSource {}), make_job(input, EmbeddedChapterSource {})}};
    const RequestResolution mixed_plan = resolve(mixed, log);
    test_support::expect_true(mixed_plan.ok(), "a batch with one embedded Source still plans");
    test_support::expect_eq(mixed_plan.jobs.size(), size_t {1}, "the Source without chapters is left out");
    test_support::expect_eq(mixed_plan.skipped.size(), size_t {1}, "the skip is recorded");
    test_support::expect_eq(mixed_plan.skipped.front().source_path, plain, "the skipped Source is named");
    test_support::expect_eq(mixed_plan.identities.front().job_index, size_t {1}, "identities keep request positions");
    const auto none =
        ExportRequest {.jobs = {make_job(plain, EmbeddedChapterSource {}), make_job(plain, EmbeddedChapterSource {})}};
    expect_single_failure(
        resolve(none, log), RequestErrorCode::EmbeddedChaptersMissing, "No sources with embedded chapters were found");

    const auto colliding = ExportRequest {
        .jobs = {make_job(input, FileChapterSource {chapter_file}), make_job(input, FileChapterSource {chapter_file})}};
    const RequestResolution collision = resolve(colliding, log);
    expect_single_failure(collision, RequestErrorCode::OutputPlanRejected, "Output collision");
    test_support::expect_true(collision.identities.empty(), "a rejected plan has no identities");

    const RequestResolution legacy_plan = resolve(from_file, log);
    const RequestResolution safe_plan =
        resolve(from_file, log, ExportSettings {}, ResolveOptions {.create_only = true});
    test_support::expect_true(legacy_plan.ok() && safe_plan.ok(), "both policies plan the same request");
    test_support::expect_true(!legacy_plan.jobs.front().create_only, "the default plan is not create-only");
    test_support::expect_true(
        safe_plan.jobs.front().create_only, "create_only plans every Job for the create-only policy");
    test_support::expect_eq(
        safe_plan.jobs.front().segments.front().command[1], std::string {"-n"}, "create-only commands never overwrite");
    test_support::expect_eq(safe_plan.jobs.front().segments.front().output_path,
        legacy_plan.jobs.front().segments.front().output_path,
        "the policy does not move outputs");
    const RequestResolution safe_embedded =
        resolve(from_embedded, log, ExportSettings {}, ResolveOptions {.create_only = true});
    test_support::expect_true(
        safe_embedded.ok() && safe_embedded.jobs.front().create_only, "embedded Jobs plan create-only too");

    const auto strict = ResolveOptions {.strict_local_paths = true};
    test_support::expect_true(resolve(from_file, log, ExportSettings {}, strict).ok(), "absolute paths pass");
    test_support::expect_true(resolve(from_embedded, log, ExportSettings {}, strict).ok(), "absolute paths pass");
    const auto probes_after_ok = log.calls;
    expect_single_failure(
        resolve(ExportRequest {.jobs = {make_job("relative.mp4", EmbeddedChapterSource {})}}, log, {}, strict),
        RequestErrorCode::InvalidArgument,
        "absolute local path");
    expect_single_failure(
        resolve(ExportRequest {.jobs = {make_job("https://example.com/video.mp4", EmbeddedChapterSource {})}},
            log,
            {},
            strict),
        RequestErrorCode::InvalidArgument,
        "absolute local path");
    expect_single_failure(
        resolve(ExportRequest {.jobs = {make_job(root / "absent.mp4", EmbeddedChapterSource {})}}, log, {}, strict),
        RequestErrorCode::SourceUnavailable,
        "not an existing regular file");
    expect_single_failure(
        resolve(ExportRequest {.jobs = {make_job(input, FileChapterSource {root / "absent.json"})}}, log, {}, strict),
        RequestErrorCode::SourceUnavailable,
        "not an existing regular file");
    auto relative_output = from_embedded;
    relative_output.jobs.front().output_directory = Path {"clips"};
    expect_single_failure(resolve(relative_output, log, {}, strict), RequestErrorCode::InvalidArgument, "absolute");
    test_support::expect_eq(log.calls - probes_after_ok, size_t {0}, "strict rejections must not start any tool");

    const Path batch_root = root / "batch";
    write_text(batch_root / "videos" / "one.mp4", "x");
    write_text(batch_root / "videos" / "two.mp4", "x");
    write_text(batch_root / "chapters" / "one.json", match_chapter_file);
    write_text(batch_root / "chapters" / "two.json", match_chapter_file);
    const auto environment = RequestEnvironment {.process_executor = make_executor(log)};
    const BatchExpansion paired = expand_batch_request(
        BatchRequest {
            .source_path = batch_root / "videos",
            .chapter_source_path = batch_root / "chapters",
            .output_directory = root / "shared",
            .settings = SettingsOverrides {.crf = 22},
        },
        environment,
        ResolveOptions {});
    test_support::expect_true(paired.ok(), "exact stem pairing expands");
    test_support::expect_eq(paired.request.jobs.size(), size_t {2}, "one Job per pair");
    test_support::expect_eq(paired.request.jobs.front().source_path, batch_root / "videos" / "one.mp4", "first");
    test_support::expect_eq(
        chapter_source_kind(paired.request.jobs.front().chapter_source), ChapterSourceKind::File, "kind");
    test_support::expect_true(paired.request.jobs.front().output_directory == root / "shared", "directory carries");
    test_support::expect_eq(paired.request.jobs.back().settings.crf, std::optional<u8> {22}, "settings carry");

    const BatchExpansion embedded_batch =
        expand_batch_request(BatchRequest {.source_path = batch_root / "videos", .use_embedded_chapters = true},
            environment,
            ResolveOptions {});
    test_support::expect_true(embedded_batch.ok(), "embedded directory batches expand");
    test_support::expect_eq(
        chapter_source_kind(embedded_batch.request.jobs.back().chapter_source), ChapterSourceKind::Embedded, "kind");

    for (auto index = 0; index < 40; ++index) {
        write_text(batch_root / "many" / std::format("video{:02}.mp4", index), "x");
    }
    write_text(batch_root / "few" / "unrelated.json", match_chapter_file);
    const BatchExpansion unpaired = expand_batch_request(
        BatchRequest {.source_path = batch_root / "many", .chapter_source_path = batch_root / "few"},
        environment,
        ResolveOptions {});
    test_support::expect_true(!unpaired.ok(), "unpaired directories are rejected");
    test_support::expect_true(unpaired.request.jobs.empty(), "a rejected pairing has no jobs");
    test_support::expect_true(unpaired.diagnostics.has_code(RequestErrorCode::BatchPairing), "pairing code");
    test_support::expect_eq(unpaired.diagnostics.entries.size(), DiagnosticBounds {}.max_entries, "pairing is bounded");
    test_support::expect_true(unpaired.diagnostics.omitted_count > 0, "omitted pairing problems are counted");
    const BatchExpansion unbounded = expand_batch_request(
        BatchRequest {.source_path = batch_root / "many", .chapter_source_path = batch_root / "few"},
        environment,
        ResolveOptions {.bounds = unbounded_diagnostics()});
    test_support::expect_true(unbounded.diagnostics.entries.size() > DiagnosticBounds {}.max_entries, "unbounded");
    test_support::expect_eq(unbounded.diagnostics.omitted_count, size_t {0}, "unbounded omits nothing");
    const BatchExpansion relative_batch =
        expand_batch_request(BatchRequest {.source_path = Path {"videos"}, .use_embedded_chapters = true},
            environment,
            ResolveOptions {.strict_local_paths = true});
    test_support::expect_true(relative_batch.diagnostics.has_code(RequestErrorCode::InvalidArgument), "strict batch");

    const auto entries_after_requests = entry_count(root);
    const auto fixtures_added = entries_after_requests - entries_before;
    const auto batch_fixture_entries = entry_count(batch_root) + 1;
    test_support::expect_eq(fixtures_added, batch_fixture_entries, "resolving requests must create nothing");
    test_support::expect_true(!std::filesystem::exists(root / "input_chapters"), "no default output directory");
    test_support::expect_true(!std::filesystem::exists(elsewhere), "no override output directory");
    test_support::expect_true(!std::filesystem::exists(root / "shared"), "no shared output directory");

    std::filesystem::remove_all(root);
    return 0;
}
