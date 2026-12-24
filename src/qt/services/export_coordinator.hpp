#pragma once

#include "core/models.hpp"
#include "qt/logging.hpp"
#include "services/process_runner.hpp"

#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace vidchopper {

struct ExportJobResult;
struct ExportRunResult;
struct ManifestWriteResult;

enum class ClipState : u8 {
    Waiting = 0,
    Working = 1,
    Saved = 2,
    // Left alone because a file with this name exists and the person chose to keep it.
    Kept = 3,
    Failed = 4,
    // The run ended before this clip.
    NotSaved = 5,
};

enum class ExportPolicy : bool {
    // As the settings and the person's answers say.
    Person = false,
    // Nothing that exists is replaced or removed, whatever the settings say. For exports an agent starts.
    CreateOnly = true,
};

class ExportCoordinator final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ExportCoordinator)

public:
    explicit ExportCoordinator(QObject* parent = nullptr);
    explicit ExportCoordinator(ProcessExecutor executor, QObject* parent = nullptr);
    ~ExportCoordinator() override;

    [[nodiscard]] auto busy() const noexcept -> bool;
    // An existing file is a failure unless settings.overwrite_mode says to replace or skip it: ask before starting.
    auto start_export(const VideoMetadata& metadata,
        const std::vector<ChapterSegment>& chapters,
        const Path& output_directory,
        const ExportSettings& settings,
        const EncoderEnvironment& environment,
        ExportPolicy policy = ExportPolicy::Person) -> void;
    // After a run that did not finish: exports the clips that are not saved yet, under the names and numbers they
    // had. Returns false when there is nothing to continue.
    auto continue_export() -> bool;
    // Forgets the last run. Call it when the chapters change, because their names and times may no longer match.
    auto forget_run() -> void;
    auto cancel() -> void;

    // One state per chapter of the last run; empty when there is none.
    [[nodiscard]] auto clip_states() const noexcept -> const std::vector<ClipState>&;
    // Where each clip of the last run goes; empty when there is none.
    [[nodiscard]] auto clip_paths() const noexcept -> const std::vector<Path>&;
    [[nodiscard]] auto manifest_paths() const noexcept -> const std::vector<Path>&;
    // Why the last run stopped, in one sentence for the window. The log has the full text.
    [[nodiscard]] auto failure_summary() const noexcept -> const QString&;
    [[nodiscard]] auto was_cancelled() const noexcept -> bool;

signals:
    void log_message(LogCategory category, const QString& message);
    void progress_changed(int percent);
    // Media time done and in total over this run.
    void media_time_changed(quint64 done_ms, quint64 total_ms);
    void chapter_started(int chapter_index, const QString& output_file);
    void clip_states_changed();
    void finished(bool success, const QStringList& errors);

private:
    struct Request;
    struct TaskState;

    auto run() -> void;
    auto set_clip_state(size_t chapter_index, ClipState state) -> void;
    auto complete(const std::shared_ptr<TaskState>& state,
        ExportRunResult run_result,
        ManifestWriteResult manifest_result) -> void;

    ProcessExecutor executor_;
    std::shared_ptr<TaskState> state_;
    std::unique_ptr<Request> request_;
    std::unique_ptr<ExportJobResult> finished_segments_;
    std::vector<ClipState> clip_states_;
    std::vector<Path> clip_paths_;
    std::vector<Path> manifest_paths_;
    QString failure_summary_;
    bool cancelled_ {false};
};

} // namespace vidchopper
