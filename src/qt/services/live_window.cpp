#include "qt/services/live_window.hpp"

#include "qt/services/chapter_document.hpp"

#include <QCoreApplication>
#include <QEvent>
#include <QMetaObject>
#include <QRandomGenerator>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <chrono>
#include <utility>

#ifndef VIDCHOPPER_DISPLAY_VERSION
#define VIDCHOPPER_DISPLAY_VERSION "unknown"
#endif

namespace vidchopper {

LiveWindow::LiveWindow(ChapterDocument& document, QWidget& window, LiveWindowHooks hooks, QObject* parent)
    : QObject(parent)
    , document_ {document}
    , window_ {window}
    , hooks_ {std::move(hooks)}
    , session_ {*this,
          live::SessionOptions {
              .window_id = std::to_string(QCoreApplication::applicationPid()),
              .app_version = VIDCHOPPER_DISPLAY_VERSION,
              .seed = QRandomGenerator::system()->generate64(),
          }} {
    clock_.start();
    deadline_.setSingleShot(true);
    deadline_.setTimerType(Qt::PreciseTimer);
    connect(&deadline_, &QTimer::timeout, this, [this]() {
        session_.advance(now());
        schedule();
    });
    connect(&document_, &ChapterDocument::changed, this, [this]() {
        session_.changed(now());
        schedule();
    });
    connect(&document_, &ChapterDocument::held_changed, this, [this](const bool held) {
        session_.set_person_holding(held, now());
        schedule();
    });
    session_.on_agents_changed([this]() { emit agents_changed(); });
    window_.installEventFilter(this);
}

LiveWindow::~LiveWindow() {
    // First, so no request arrives while the rest goes away.
    server_.stop();
}

auto LiveWindow::start() -> std::string {
    return server_.start(live::ServerHandlers {
        .request =
            [this](const u64 connection, std::string line, const live::Reply& reply) {
                // The time counts from here, so a busy window does not look faster than it is.
                const live::LiveSession::Time arrived = now();
                QMetaObject::invokeMethod(
                    this,
                    [this, connection, arrived, line = std::move(line), reply]() {
                        if (!reply.caller_left()) {
                            session_.request(
                                connection,
                                line,
                                [reply](std::string answer) { reply.send(std::move(answer)); },
                                arrived);
                            schedule();
                        }
                    },
                    Qt::QueuedConnection);
            },
        .caller_left =
            [this](const u64 connection) {
                QMetaObject::invokeMethod(
                    this,
                    [this, connection]() {
                        session_.caller_left(connection, now());
                        schedule();
                    },
                    Qt::QueuedConnection);
            },
    });
}

auto LiveWindow::address() const -> const std::string& {
    return server_.address();
}

auto LiveWindow::now() const -> live::LiveSession::Time {
    return live::LiveSession::Time {clock_.elapsed()};
}

auto LiveWindow::schedule() -> void {
    const std::optional<live::LiveSession::Time> next = session_.next_deadline();
    if (next.has_value()) {
        deadline_.start((std::max)(*next - now(), live::LiveSession::Time {1}));
    } else {
        deadline_.stop();
    }
}

auto LiveWindow::agents() const -> std::vector<live::AgentPresence> {
    return session_.agents(now());
}

auto LiveWindow::agents_allowed() const noexcept -> bool {
    return session_.agents_allowed();
}

auto LiveWindow::following() const noexcept -> bool {
    return session_.following();
}

auto LiveWindow::set_following(const bool following) -> void {
    if (following != session_.following()) {
        session_.set_following(following);
        emit agents_changed();
    }
}

auto LiveWindow::stop_agents() -> void {
    session_.stop_agents(now());
    schedule();
}

auto LiveWindow::allow_agents() -> void {
    session_.allow_agents();
}

auto LiveWindow::export_changed() -> void {
    ++export_sequence_;
    session_.changed(now());
    schedule();
}

auto LiveWindow::eventFilter(QObject* watched, QEvent* event) -> bool {
    if (watched == &window_ && event->type() == QEvent::UpdateRequest && paint_pending_) {
        // The window handles this event next: it paints everything that changed and puts it on the screen.
        paint_pending_ = false;
        QMetaObject::invokeMethod(
            this,
            [this]() {
                session_.painted(now());
                schedule();
            },
            Qt::QueuedConnection);
    }
    return QObject::eventFilter(watched, event);
}

auto LiveWindow::request_paint() -> void {
    // After the list has scrolled to the chosen chapter, which it does once its rows are in place.
    QTimer::singleShot(0, this, [this]() {
        QTimer::singleShot(0, this, [this]() {
            paint_pending_ = true;
            // The smallest area that makes the window paint, together with whatever else is waiting to be painted.
            window_.update(0, 0, 1, 1);
        });
    });
}

auto LiveWindow::history() const -> const ChapterHistory& {
    return document_.history();
}

auto LiveWindow::has_video() const -> bool {
    return hooks_.has_video();
}

auto LiveWindow::exporting() const -> bool {
    return hooks_.exporting();
}

auto LiveWindow::visible() const -> bool {
    const QWindow* handle = window_.windowHandle();
    return window_.isVisible() && !window_.isMinimized() && handle != nullptr && handle->isExposed();
}

auto LiveWindow::describe() const -> live::Json {
    return hooks_.describe();
}

auto LiveWindow::export_sequence() const -> u64 {
    return export_sequence_;
}

auto LiveWindow::apply(const ChapterBatch& batch) -> BatchResult {
    return document_.apply(batch);
}

auto LiveWindow::undo(const EditOrigin& origin) -> bool {
    return document_.undo_by(origin);
}

auto LiveWindow::select(const ChapterId id, const std::optional<ChapterEdge> edge) -> void {
    document_.select(document_.index_of(id));
    hooks_.show_edge(edge);
}

auto LiveWindow::mark_saved() -> void {
    document_.set_clean();
}

auto LiveWindow::open_video(const std::string& path, std::function<void(std::string)> done) -> void {
    hooks_.open_video(path, std::move(done));
}

auto LiveWindow::change_output(const live::Json& changes) -> std::optional<live::Failure> {
    return hooks_.change_output(changes);
}

auto LiveWindow::start_export() -> std::optional<live::Failure> {
    return hooks_.start_export();
}

auto LiveWindow::cancel_export() -> void {
    hooks_.cancel_export();
}

} // namespace vidchopper
