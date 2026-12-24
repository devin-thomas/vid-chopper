#include "qt/services/export_coordinator.hpp"

#include "qt/path_utils.hpp"
#include "services/create_only_export.hpp"
#include "services/export_engine.hpp"
#include "services/export_planner.hpp"
#include "services/manifest_writer.hpp"

#include <QMetaObject>
#include <QThread>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <iterator>
#include <mutex>
#include <stop_token>
#include <string_view>
#include <utility>

namespace vidchopper {

struct ExportCoordinator::Request {
    VideoMetadata metadata;
    std::vector<ChapterSegment> chapters;
    Path output_directory;
    ExportSettings settings;
    EncoderEnvironment environment;
    ExportPolicy policy {ExportPolicy::Person};
};

struct ExportCoordinator::TaskState {
    std::mutex receiver_mutex;
    ExportCoordinator* receiver {nullptr};
    std::stop_source stop_source;
};

namespace {

[[nodiscard]] auto segment_error(const RenderedSegment& segment) -> std::string {
    if (!segment.verification_error.empty()) {
        return segment.verification_error;
    }
    if (!segment.process.error_message.empty()) {
        return segment.process.error_message;
    }
    return segment.process.standard_error;
}

// The reasons a person can do something about. Everything else is in the log.
[[nodiscard]] auto summarize_failure(const std::string& error) -> QString {
    const auto mentions = [&error](
                              const std::string_view text) -> bool { return error.find(text) != std::string::npos; };
    if (mentions("Output collision")) {
        return QStringLiteral("Two chapters would get the same file name. Rename one of them.");
    }
    if (mentions("No space left on device") || mentions("not enough space")) {
        return QStringLiteral("The disk is full.");
    }
    if (mentions("Permission denied") || mentions("Access is denied") || mentions("Read-only file system")) {
        return QStringLiteral("VidChopper isn't allowed to write to this folder.");
    }
    if (mentions("overwrite mode is Ask") || mentions("already exists")) {
        return QStringLiteral("A file with this name appeared during the export. It was left alone.");
    }
    if (mentions("Media tool discovery failed") || mentions("(failed start")) {
        return QStringLiteral("FFmpeg couldn't be started.");
    }
    if (mentions("Duration verification failed")) {
        return QStringLiteral("The clip is not as long as the chapter.");
    }
    return QStringLiteral("FFmpeg reported an error. The log has the details.");
}

// A run that stops halfway leaves a clip that looks finished and is not. Removes it when this run made the file.
class UnfinishedClipRemover final {
public:
    auto started(const Path& output) -> void {
        auto error = std::error_code {};
        existed_ = std::filesystem::exists(output, error) || static_cast<bool>(error);
    }

    [[nodiscard]] auto finished(const RenderedSegment& segment) const -> bool {
        if (existed_ || segment.ok() || segment.skipped) {
            return false;
        }
        auto error = std::error_code {};
        return std::filesystem::remove(segment.output_path, error);
    }

private:
    bool existed_ {true};
};

[[nodiscard]] auto rendered_state(const RenderedSegment& segment, const bool stopping) -> ClipState {
    if (segment.skipped) {
        return ClipState::Kept;
    }
    if (segment.ok()) {
        return ClipState::Saved;
    }
    // Stopping can also interrupt the length check after a clip was written, which looks like a failed check.
    return stopping ? ClipState::NotSaved : ClipState::Failed;
}

[[nodiscard]] auto is_done(const ClipState state) -> bool {
    return state == ClipState::Saved || state == ClipState::Kept;
}

} // namespace

ExportCoordinator::ExportCoordinator(QObject* parent)
    : ExportCoordinator(run_process, parent) {
}

ExportCoordinator::ExportCoordinator(ProcessExecutor executor, QObject* parent)
    : QObject(parent)
    , executor_ {std::move(executor)} {
}

ExportCoordinator::~ExportCoordinator() {
    cancel();
    const std::shared_ptr<TaskState> state = std::move(state_);
    if (state == nullptr) {
        return;
    }

    const auto lock = std::scoped_lock {state->receiver_mutex};
    state->receiver = nullptr;
}

auto ExportCoordinator::busy() const noexcept -> bool {
    return state_ != nullptr;
}

auto ExportCoordinator::clip_states() const noexcept -> const std::vector<ClipState>& {
    return clip_states_;
}

auto ExportCoordinator::clip_paths() const noexcept -> const std::vector<Path>& {
    return clip_paths_;
}

auto ExportCoordinator::manifest_paths() const noexcept -> const std::vector<Path>& {
    return manifest_paths_;
}

auto ExportCoordinator::failure_summary() const noexcept -> const QString& {
    return failure_summary_;
}

auto ExportCoordinator::was_cancelled() const noexcept -> bool {
    return cancelled_;
}

auto ExportCoordinator::start_export(const VideoMetadata& metadata,
    const std::vector<ChapterSegment>& chapters,
    const Path& output_directory,
    const ExportSettings& settings,
    const EncoderEnvironment& environment,
    const ExportPolicy policy) -> void {
    if (busy()) {
        emit log_message(LogCategory::Warning, "Export is already running.");
        return;
    }
    request_ = std::make_unique<Request>(Request {
        .metadata = metadata,
        .chapters = chapters,
        .output_directory = output_directory,
        .settings = settings,
        .environment = environment,
        .policy = policy,
    });
    clip_paths_.clear();
    manifest_paths_.clear();
    finished_segments_ = std::make_unique<ExportJobResult>(ExportJobResult {.source_path = metadata.source_path});
    clip_states_.assign(chapters.size(), ClipState::Waiting);
    run();
}

auto ExportCoordinator::continue_export() -> bool {
    if (busy() || request_ == nullptr || std::ranges::all_of(clip_states_, is_done)) {
        return false;
    }
    std::ranges::replace_if(
        clip_states_, [](const ClipState state) -> bool { return !is_done(state); }, ClipState::Waiting);
    run();
    return true;
}

auto ExportCoordinator::forget_run() -> void {
    if (busy() || request_ == nullptr) {
        return;
    }
    request_.reset();
    finished_segments_.reset();
    clip_states_.clear();
    clip_paths_.clear();
    manifest_paths_.clear();
    failure_summary_.clear();
    cancelled_ = false;
    emit clip_states_changed();
}

auto ExportCoordinator::run() -> void {
    failure_summary_.clear();
    cancelled_ = false;
    emit clip_states_changed();

    // Every clip is planned, also when only some are exported: a clip's number is its place in the whole list.
    OutputPlanResult plan = plan_outputs({OutputPlanInput {
        .metadata = request_->metadata,
        .output_directory = request_->output_directory,
        .chapters = request_->chapters,
        .settings = request_->settings,
        .environment = request_->environment,
        .create_only = request_->policy == ExportPolicy::CreateOnly,
    }});
    if (!plan.ok()) {
        auto errors = QStringList {};
        for (const std::string& error : plan.errors) {
            errors.push_back(utf8_to_qstring(error));
        }
        failure_summary_ = summarize_failure(plan.errors.front());
        std::ranges::fill(clip_states_, ClipState::NotSaved);
        emit clip_states_changed();
        emit finished(false, errors);
        return;
    }

    clip_paths_.assign(clip_states_.size(), Path {});
    for (const PlannedExportSegment& segment : plan.jobs.front().segments) {
        clip_paths_[segment.chapter_index] = segment.output_path;
    }
    auto state = std::make_shared<TaskState>();
    state->receiver = this;
    state_ = state;
    auto jobs = plan.jobs;
    std::erase_if(jobs.front().segments,
        [this](const PlannedExportSegment& segment) -> bool { return is_done(clip_states_[segment.chapter_index]); });

    auto* thread = QThread::create([state,
                                       executor = executor_,
                                       jobs = std::move(jobs),
                                       all_jobs = std::move(plan.jobs),
                                       policy = request_->policy,
                                       earlier = finished_segments_->segments]() mutable {
        const auto dispatch = [state](std::function<void(ExportCoordinator&)> callback) {
            const auto lock = std::scoped_lock {state->receiver_mutex};
            if (state->receiver == nullptr) {
                return;
            }
            auto* receiver = state->receiver;
            static_cast<void>(QMetaObject::invokeMethod(
                receiver,
                [state, callback = std::move(callback)]() mutable {
                    auto* active_receiver = static_cast<ExportCoordinator*>(nullptr);
                    {
                        const auto state_lock = std::scoped_lock {state->receiver_mutex};
                        active_receiver = state->receiver;
                    }
                    if (active_receiver != nullptr) {
                        callback(*active_receiver);
                    }
                },
                Qt::QueuedConnection));
        };

        auto unfinished = UnfinishedClipRemover {};
        const auto options = ExportRunOptions {
            .stop_token = state->stop_source.get_token(),
            .progress_changed =
                [dispatch](const int percent) {
                    dispatch([percent](ExportCoordinator& receiver) { emit receiver.progress_changed(percent); });
                },
            .media_time_changed =
                [dispatch](const u64 done_ms, const u64 total_ms) {
                    dispatch([done_ms, total_ms](
                                 ExportCoordinator& receiver) { emit receiver.media_time_changed(done_ms, total_ms); });
                },
            .process_output =
                [dispatch](const std::string_view chunk) {
                    const QString output =
                        QString::fromUtf8(chunk.data(), static_cast<qsizetype>(chunk.size())).trimmed();
                    if (!output.isEmpty()) {
                        dispatch([output](ExportCoordinator& receiver) {
                            emit receiver.log_message(LogCategory::ProcessRaw, output);
                        });
                    }
                },
            .segment_started =
                [dispatch, policy, &unfinished](const size_t,
                    const size_t,
                    const size_t,
                    const size_t,
                    const ResolvedExportJob&,
                    const PlannedExportSegment& segment) {
                    // A create-only run writes somewhere else first, so what is at the path is never its own.
                    if (policy == ExportPolicy::Person) {
                        unfinished.started(segment.output_path);
                    }
                    const QString output = path_to_display(segment.output_path);
                    const auto chapter_index = size_t {segment.chapter_index};
                    dispatch([chapter_index, output](ExportCoordinator& receiver) {
                        receiver.set_clip_state(chapter_index, ClipState::Working);
                        emit receiver.chapter_started(static_cast<int>(chapter_index), output);
                        emit receiver.log_message(
                            LogCategory::ExportLifecycle, QStringLiteral("Exporting %1").arg(output));
                    });
                },
            .segment_finished =
                [dispatch, state, &unfinished](const RenderedSegment& segment) {
                    const bool removed = unfinished.finished(segment);
                    const auto chapter_index = size_t {segment.chapter_index};
                    const ClipState clip_state = rendered_state(segment, state->stop_source.stop_requested());
                    const QString output = path_to_display(segment.output_path);
                    const QString error = segment.ok() ? QString {} : utf8_to_qstring(segment_error(segment));
                    dispatch([chapter_index, clip_state, removed, output, error](ExportCoordinator& receiver) {
                        receiver.set_clip_state(chapter_index, clip_state);
                        if (!error.isEmpty()) {
                            emit receiver.log_message(LogCategory::Error, error);
                        }
                        if (removed) {
                            emit receiver.log_message(LogCategory::ExportLifecycle,
                                QStringLiteral("Removed unfinished clip: %1").arg(output));
                        }
                    });
                },
            .message =
                [dispatch](const std::string& message) {
                    const QString text = utf8_to_qstring(message);
                    dispatch([text](ExportCoordinator& receiver) {
                        emit receiver.log_message(LogCategory::ExportLifecycle, text);
                    });
                },
        };

        if (policy == ExportPolicy::CreateOnly) {
            CreateOnlyExportResult result =
                run_create_only_export(ExportEngine {executor}, jobs, CreateOnlyOptions {.run = options});
            auto manifest_result = ManifestWriteResult {
                .written_paths = result.manifests.written_paths,
                .errors = result.manifests.errors,
            };
            std::ranges::copy(result.admission_errors, std::back_inserter(manifest_result.errors));
            for (const OutputCollision& collision : result.admission_collisions) {
                manifest_result.errors.push_back("already exists: " + path_to_utf8(collision.artifact.path));
            }
            manifest_result.success = manifest_result.errors.empty();
            dispatch([state, run_result = std::move(result.run), manifest_result = std::move(manifest_result)](
                         ExportCoordinator& receiver) mutable {
                receiver.complete(state, std::move(run_result), std::move(manifest_result));
            });
            return;
        }

        ExportRunResult run_result = ExportEngine {executor}.run(jobs, options);
        // The manifest describes the whole export, so clips saved by an earlier run stay in it.
        auto complete_result = run_result;
        if (!complete_result.jobs.empty()) {
            std::vector<RenderedSegment>& segments = complete_result.jobs.front().segments;
            segments.insert(segments.begin(), earlier.begin(), earlier.end());
            std::ranges::sort(segments, {}, &RenderedSegment::chapter_index);
        }
        ManifestWriteResult manifest_result = write_manifests(all_jobs, complete_result);
        dispatch([state, run_result = std::move(run_result), manifest_result = std::move(manifest_result)](
                     ExportCoordinator& receiver) mutable {
            receiver.complete(state, std::move(run_result), std::move(manifest_result));
        });
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    emit progress_changed(0);
    thread->start();
}

auto ExportCoordinator::cancel() -> void {
    if (state_ == nullptr) {
        return;
    }
    state_->stop_source.request_stop();
    emit log_message(LogCategory::ExportLifecycle, "Cancellation requested. Waiting for ffmpeg to stop.");
}

auto ExportCoordinator::set_clip_state(const size_t chapter_index, const ClipState state) -> void {
    if (chapter_index >= clip_states_.size() || clip_states_[chapter_index] == state) {
        return;
    }
    clip_states_[chapter_index] = state;
    emit clip_states_changed();
}

auto ExportCoordinator::complete(
    const std::shared_ptr<TaskState>& state, ExportRunResult run_result, ManifestWriteResult manifest_result) -> void {
    if (state_ != state) {
        return;
    }
    {
        const auto lock = std::scoped_lock {state->receiver_mutex};
        state->receiver = nullptr;
    }
    state_.reset();

    auto errors = QStringList {};
    auto first_error = std::string {};
    for (const ExportJobResult& job : run_result.jobs) {
        if (!job.error_message.empty()) {
            errors.push_back(utf8_to_qstring(job.error_message));
            first_error = first_error.empty() ? job.error_message : first_error;
        }
        for (const RenderedSegment& segment : job.segments) {
            if (segment.ok()) {
                finished_segments_->segments.push_back(segment);
                continue;
            }
            errors.push_back(utf8_to_qstring(segment_error(segment)));
            first_error = first_error.empty() ? segment_error(segment) : first_error;
        }
    }
    std::ranges::copy(manifest_result.written_paths, std::back_inserter(manifest_paths_));
    for (const std::string& error : manifest_result.errors) {
        errors.push_back(utf8_to_qstring(error));
    }

    cancelled_ = run_result.cancelled;
    if (!run_result.ok() && !cancelled_) {
        failure_summary_ = summarize_failure(first_error);
    } else if (!manifest_result.ok() && !cancelled_) {
        failure_summary_ = QStringLiteral("The list of clips couldn't be saved. The clips are fine.");
    }
    std::ranges::replace_if(
        clip_states_,
        [](const ClipState clip) -> bool { return clip == ClipState::Waiting || clip == ClipState::Working; },
        ClipState::NotSaved);
    emit clip_states_changed();
    emit finished(run_result.ok() && manifest_result.ok(), errors);
}

} // namespace vidchopper
