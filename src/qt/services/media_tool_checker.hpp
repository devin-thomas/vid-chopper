#pragma once

#include "services/tool_discovery.hpp"

#include <QObject>

#include <memory>

namespace vidchopper {

// Looks for FFmpeg and ffprobe off the UI thread, the same way an export finds them. A second check() replaces one
// that is still running.
class MediaToolChecker final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(MediaToolChecker)

public:
    explicit MediaToolChecker(QObject* parent = nullptr);
    explicit MediaToolChecker(ProcessExecutor executor, QObject* parent = nullptr);
    ~MediaToolChecker() override;

    auto check(const Path& ffmpeg, const Path& ffprobe) -> void;

signals:
    void finished(const ToolDiscoveryResult& result);

private:
    struct TaskState;

    ProcessExecutor executor_;
    std::shared_ptr<TaskState> state_;
};

} // namespace vidchopper
