#include "mcp/window_runs.hpp"

#include "core/path_utils.hpp"
#include "core/timecode.hpp"
#include "mcp/run_verification.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace vidchopper::mcp {

namespace {

using live::Json;

constexpr auto run_prefix = std::string_view {"run_window_"};
// A wait ends when the export has moved on by this many points, as for the runs of this server. An answer for every
// clip would cost an agent a turn each.
constexpr auto reported_progress = 25;

[[nodiscard]] auto utc_text(const std::chrono::system_clock::time_point time) -> std::string {
    return std::format("{:%Y-%m-%dT%H:%M:%SZ}", std::chrono::floor<std::chrono::seconds>(time));
}

[[nodiscard]] auto time_of(const Json& object, const char* const name) -> u64 {
    return parse_millisecond_timecode(object.value(name, std::string {})).value_or(0);
}

[[nodiscard]] auto segment_state_of(const std::string& name, const bool cancelled) -> SegmentState {
    if (name == "working") {
        return SegmentState::Running;
    }
    if (name == "saved") {
        return SegmentState::Published;
    }
    if (name == "failed") {
        return SegmentState::Failed;
    }
    if (name == "not_saved" && cancelled) {
        return SegmentState::Cancelled;
    }
    return SegmentState::NotStarted;
}

auto fail(RunResult& result, std::string message) -> void {
    result.status.state = RunState::Failed;
    result.errors.push_back(RunErrorEntry {.code = "EXPORT_FAILED", .message = std::move(message)});
}

auto finish(RunResult& result, const std::chrono::system_clock::time_point started) -> void {
    const auto now = std::chrono::system_clock::now();
    result.status.terminal = true;
    result.status.phase = "finished";
    result.status.finished_at = utc_text(now);
    result.status.elapsed_ms =
        static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(now - started).count());
    result.status.current.clear();
    result.status.error_count = result.errors.size();
    if (!result.errors.empty()) {
        result.status.first_error = result.errors.front();
    }
}

} // namespace

WindowRuns::WindowRuns(
    std::shared_ptr<live::LiveClient> client, ProcessExecutor executor, std::function<std::optional<Path>()> ffprobe)
    : client_ {std::move(client)}
    , executor_ {std::move(executor)}
    , ffprobe_ {std::move(ffprobe)} {
}

auto WindowRuns::owns(const std::string_view run_id) -> bool {
    return run_id.starts_with(run_prefix);
}

auto WindowRuns::update(Record& record, const Json* const state) -> void {
    RunResult& result = record.known;
    if (result.status.terminal) {
        return;
    }
    if (state == nullptr) {
        fail(result, "The VidChopper window was closed before the export ended. Finished clips are still there.");
        finish(result, record.started);
        return;
    }
    const Json exported = state->value("export", Json::object());
    record.sequence = state->value("export_sequence", record.sequence);
    if (exported.value("run", u64 {0}) != record.run) {
        fail(result, "The window went on to another export, so how this one ended is not known. Look at its folder.");
        finish(result, record.started);
        return;
    }

    result.status.cancel_requested = record.cancel_requested;
    const std::string name = exported.value("state", std::string {});
    const bool cancelled = name == "cancelled";
    result.segments.clear();
    result.status.current.clear();
    auto counters = SegmentCounters {};
    auto planned = u64 {0};
    for (const Json& clip : exported.value("clips", Json::array())) {
        const auto index = static_cast<u16>(result.segments.size());
        auto segment = SegmentRecord {
            .chapter_index = index,
            .name = clip.value("name", std::string {}),
            .start_ms = time_of(clip, "start"),
            .end_ms = time_of(clip, "end"),
            .output_path = path_from_utf8(clip.value("path", std::string {})),
            .state = segment_state_of(clip.value("state", std::string {}), cancelled),
        };
        planned += segment.end_ms - segment.start_ms;
        ++counters.requested;
        switch (segment.state) {
        case SegmentState::Published:
            ++counters.published;
            break;
        case SegmentState::Running:
            ++counters.running;
            result.status.current.push_back(CurrentSegment {.chapter_index = index, .name = segment.name});
            break;
        case SegmentState::Failed:
        case SegmentState::Collision:
            ++counters.failed;
            segment.detail = exported.value("message", std::string {});
            break;
        case SegmentState::Cancelled:
            ++counters.cancelled;
            break;
        case SegmentState::NotStarted:
            ++counters.not_started;
            break;
        }
        result.segments.push_back(std::move(segment));
    }
    result.segments_total = result.segments.size();
    result.status.counters = counters;
    result.status.planned_duration_ms = planned;
    result.status.percent = (std::max)(result.status.percent, std::clamp(exported.value("percent", 0), 0, 100));

    result.artifacts.clear();
    for (const Json& manifest : exported.value("manifests", Json::array())) {
        const Path path = path_from_utf8(manifest.get<std::string>());
        const bool csv = path.extension() == ".csv";
        result.artifacts.push_back(ArtifactRecord {
            .kind = csv ? "job_manifest_csv" : "job_manifest_json", .path = path, .job_index = 0, .state = "created"});
    }
    result.jobs.resize(1);
    result.jobs.front().output_directory = path_from_utf8(exported.value("directory", std::string {}));
    result.jobs.front().clips = counters.requested;

    if (name == "running") {
        const auto elapsed = std::chrono::system_clock::now() - record.started;
        result.status.state = record.cancel_requested ? RunState::Cancelling : RunState::Running;
        result.status.phase = "encoding";
        result.status.elapsed_ms =
            static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
        return;
    }
    if (name == "succeeded") {
        result.status.state = RunState::Succeeded;
        result.status.percent = 100;
    } else if (cancelled) {
        result.status.state = RunState::Cancelled;
    } else {
        fail(result, exported.value("message", std::string {"The export failed."}));
    }
    finish(result, record.started);
}

auto WindowRuns::adopt(const live::OpenWindow& window, const Json& started) -> RunStatus {
    const Json exported = started.value("export", Json::object());
    auto record = Record {
        .window = window.endpoint,
        .run = exported.value("run", u64 {0}),
        .started = std::chrono::system_clock::now(),
    };
    RunStatus& status = record.known.status;
    status.id = std::format("{}{}_{}", run_prefix, window.endpoint.process_id, record.run);
    status.execution_id = std::format("window-{}-{}", window.endpoint.process_id, record.run);
    status.in_window = true;
    status.created_at = utc_text(record.started);
    status.started_at = status.created_at;
    status.jobs = 1;
    const std::string encoder = window.state.value("output", Json::object()).value("encoder", std::string {});
    record.known.jobs = {JobRecord {
        .source_path = window.source().value_or(Path {}),
        .source_duration_ms = window.state["video"].value("duration_ms", u64 {0}),
        .encoder = encoder,
        .encoder_kind = encoder,
    }};
    update(record, &started);
    keep(record);
    return record.known.status;
}

auto WindowRuns::find(const std::string_view run_id) const -> std::optional<Record> {
    const auto lock = std::scoped_lock {mutex_};
    const auto found = records_.find(run_id);
    return found == records_.end() ? std::nullopt : std::optional<Record> {found->second};
}

auto WindowRuns::keep(const Record& record) -> void {
    const auto lock = std::scoped_lock {mutex_};
    Record& kept = records_[record.known.status.id];
    // Two calls can ask at once. An end that is known stays known.
    if (!kept.known.status.terminal || (record.verified && !kept.verified)) {
        const bool cancel_requested = kept.cancel_requested || record.cancel_requested;
        kept = record;
        kept.cancel_requested = cancel_requested;
    }
}

auto WindowRuns::refreshed(const std::string_view run_id, const std::stop_token stop_token) -> std::optional<Record> {
    std::optional<Record> record = find(run_id);
    if (!record.has_value() || record->known.status.terminal) {
        return record;
    }
    const live::Answer answer = client_->ask(record->window, "state", Json::object(), stop_token);
    if (answer.ok()) {
        update(*record, &*answer.data);
    } else if (answer.failure.code == live::code::window_closed) {
        update(*record, nullptr);
    }
    // Any other failure, such as agents being stopped, says nothing about the export.
    keep(*record);
    return record;
}

auto WindowRuns::status(const std::string_view run_id, const std::stop_token stop_token) -> std::optional<RunStatus> {
    const std::optional<Record> record = refreshed(run_id, stop_token);
    return record.has_value() ? std::optional<RunStatus> {record->known.status} : std::nullopt;
}

auto WindowRuns::wait(const std::string_view run_id,
    const std::chrono::seconds timeout,
    const std::stop_token stop_token) -> std::optional<RunStatus> {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::optional<Record> record = refreshed(run_id, stop_token);
    if (!record.has_value()) {
        return std::nullopt;
    }
    const RunStatus baseline = record->known.status;
    while (!record->known.status.terminal && record->known.status.state == baseline.state
        && record->known.status.percent < baseline.percent + reported_progress && !stop_token.stop_requested()) {
        const auto left = std::chrono::ceil<std::chrono::seconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            break;
        }
        const live::Answer answer = client_->ask(record->window,
            "wait",
            Json {{"export_sequence", record->sequence}, {"seconds", left.count()}},
            stop_token,
            left + std::chrono::seconds {10});
        if (!answer.ok()) {
            return status(run_id, stop_token);
        }
        update(*record, &*answer.data);
        keep(*record);
    }
    return record->known.status;
}

auto WindowRuns::result(const std::string_view run_id,
    const size_t segment_offset,
    const size_t segment_limit,
    const std::stop_token stop_token) -> std::optional<RunResult> {
    std::optional<Record> record = refreshed(run_id, stop_token);
    if (!record.has_value()) {
        return std::nullopt;
    }
    RunResult& known = record->known;
    if (known.status.terminal && !record->verified) {
        const std::optional<Path> ffprobe = ffprobe_();
        auto summary = VerificationSummary {};
        for (SegmentRecord& segment : known.segments) {
            if (segment.state != SegmentState::Published) {
                continue;
            }
            if (!ffprobe.has_value()) {
                ++summary.not_checked;
                continue;
            }
            const MediaVerdict verdict = verify_media_file(
                MediaCheck {.path = segment.output_path, .expected_duration_ms = segment.end_ms - segment.start_ms},
                *ffprobe,
                executor_,
                stop_token);
            segment.verification = SegmentVerification {.checked = verdict.checked,
                .passed = verdict.passed,
                .actual_duration_ms = verdict.actual_duration_ms,
                .detail = verdict.detail};
            summary.checked += verdict.checked ? 1 : 0;
            summary.not_checked += verdict.checked ? 0 : 1;
            summary.passed += verdict.checked && verdict.passed ? 1 : 0;
            summary.failed += verdict.checked && !verdict.passed ? 1 : 0;
        }
        known.verification = summary;
        record->verified = summary.not_checked == 0;
        keep(*record);
    }

    auto page = RunResult {known};
    const size_t first = (std::min)(segment_offset, known.segments.size());
    const size_t count = (std::min)(segment_limit, known.segments.size() - first);
    page.segments.assign(known.segments.begin() + static_cast<std::ptrdiff_t>(first),
        known.segments.begin() + static_cast<std::ptrdiff_t>(first + count));
    page.segment_offset = first;
    return page;
}

auto WindowRuns::cancel(
    const std::string_view run_id, const std::stop_token stop_token) -> std::optional<CancelOutcome> {
    std::optional<Record> record = refreshed(run_id, stop_token);
    if (!record.has_value()) {
        return std::nullopt;
    }
    if (record->known.status.terminal) {
        return CancelOutcome {.status = record->known.status, .message = "The run had already ended."};
    }
    const live::Answer answer = client_->ask(record->window, "cancel_export", Json::object(), stop_token);
    if (!answer.ok()) {
        return CancelOutcome {.status = record->known.status, .message = answer.failure.message};
    }
    record->cancel_requested = true;
    update(*record, &*answer.data);
    keep(*record);
    return CancelOutcome {.status = record->known.status,
        .changed = true,
        .message = "The window is stopping the export. Finished clips stay."};
}

auto WindowRuns::verification_subject(
    const std::string_view run_id, const std::stop_token stop_token) -> std::optional<RunVerificationSubject> {
    const std::optional<Record> record = refreshed(run_id, stop_token);
    if (!record.has_value()) {
        return std::nullopt;
    }
    auto subject = RunVerificationSubject {
        .status = record->known.status,
        .ffprobe_executable = ffprobe_().value_or(Path {"ffprobe"}),
    };
    for (const SegmentRecord& segment : record->known.segments) {
        subject.clips.push_back(RunVerificationSubject::Clip {
            .chapter_index = segment.chapter_index,
            .name = segment.name,
            .path = segment.output_path,
            .expected_duration_ms = segment.end_ms - segment.start_ms,
            .state = segment.state,
        });
    }
    return subject;
}

auto WindowRuns::list(const std::stop_token stop_token) -> std::vector<RunStatus> {
    auto ids = std::vector<std::string> {};
    {
        const auto lock = std::scoped_lock {mutex_};
        for (const auto& [id, record] : records_) {
            ids.push_back(id);
        }
    }
    auto result = std::vector<RunStatus> {};
    for (const std::string& id : ids) {
        if (std::optional<RunStatus> current = status(id, stop_token); current.has_value()) {
            result.push_back(std::move(*current));
        }
    }
    std::ranges::sort(result, std::ranges::greater {}, &RunStatus::created_at);
    return result;
}

} // namespace vidchopper::mcp
