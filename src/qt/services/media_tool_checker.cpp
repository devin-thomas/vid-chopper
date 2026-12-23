#include "qt/services/media_tool_checker.hpp"

#include <QMetaObject>
#include <QThread>

#include <mutex>
#include <utility>

namespace vidchopper {

struct MediaToolChecker::TaskState {
    std::mutex receiver_mutex;
    MediaToolChecker* receiver {nullptr};
};

MediaToolChecker::MediaToolChecker(QObject* parent)
    : MediaToolChecker(run_process, parent) {
}

MediaToolChecker::MediaToolChecker(ProcessExecutor executor, QObject* parent)
    : QObject(parent)
    , executor_ {std::move(executor)} {
}

MediaToolChecker::~MediaToolChecker() {
    if (state_ != nullptr) {
        const auto lock = std::scoped_lock {state_->receiver_mutex};
        state_->receiver = nullptr;
    }
}

auto MediaToolChecker::check(const Path& ffmpeg, const Path& ffprobe) -> void {
    if (state_ != nullptr) {
        const auto lock = std::scoped_lock {state_->receiver_mutex};
        state_->receiver = nullptr;
    }
    auto state = std::make_shared<TaskState>();
    state->receiver = this;
    state_ = state;
    auto* thread = QThread::create([state, ffmpeg, ffprobe, executor = executor_]() mutable {
        const auto resolver = MediaToolResolver {ToolDiscoveryOptions {.executor = std::move(executor)}};
        ToolDiscoveryResult result = resolver.resolve_pair(ffmpeg, ffprobe);
        const auto lock = std::scoped_lock {state->receiver_mutex};
        if (state->receiver == nullptr) {
            return;
        }
        static_cast<void>(QMetaObject::invokeMethod(
            state->receiver,
            [state, result = std::move(result)]() {
                auto* receiver = static_cast<MediaToolChecker*>(nullptr);
                {
                    const auto receiver_lock = std::scoped_lock {state->receiver_mutex};
                    receiver = state->receiver;
                }
                if (receiver != nullptr) {
                    emit receiver->finished(result);
                }
            },
            Qt::QueuedConnection));
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

} // namespace vidchopper
