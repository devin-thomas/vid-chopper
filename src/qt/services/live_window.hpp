#pragma once

#include "core/chapter_history.hpp"
#include "live/live_session.hpp"
#include "live/local_channel.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <functional>
#include <optional>
#include <string>
#include <vector>

class QWidget;

namespace vidchopper {

class ChapterDocument;

// What only the main window can answer or do.
struct LiveWindowHooks {
    std::function<bool()> has_video;
    std::function<bool()> exporting;
    std::function<live::Json()> describe;
    std::function<void(std::optional<ChapterEdge>)> show_edge;
    std::function<void(const std::string& path, std::function<void(std::string)> done)> open_video;
    std::function<std::optional<live::Failure>(const live::Json& changes)> change_output;
    std::function<std::optional<live::Failure>()> start_export;
    std::function<void()> cancel_export;
};

// Lets agents on this computer work in this window. Connections live on their own threads; everything they ask for
// happens on the UI thread, in the order it arrives.
class LiveWindow final : public QObject, private live::EditorPort {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(LiveWindow)

public:
    LiveWindow(ChapterDocument& document, QWidget& window, LiveWindowHooks hooks, QObject* parent = nullptr);
    ~LiveWindow() override;

    // Returns what went wrong, or nothing. The window works without agents then.
    [[nodiscard]] auto start() -> std::string;
    [[nodiscard]] auto address() const -> const std::string&;

    [[nodiscard]] auto agents() const -> std::vector<live::AgentPresence>;
    [[nodiscard]] auto agents_allowed() const noexcept -> bool;
    [[nodiscard]] auto following() const noexcept -> bool;
    auto set_following(bool following) -> void;
    auto stop_agents() -> void;
    auto allow_agents() -> void;

    // The export started, moved on or ended.
    auto export_changed() -> void;

signals:
    void agents_changed();

protected:
    // Sees when the window has painted.
    auto eventFilter(QObject* watched, QEvent* event) -> bool override;

private:
    [[nodiscard]] auto now() const -> live::LiveSession::Time;
    auto schedule() -> void;

    [[nodiscard]] auto history() const -> const ChapterHistory& override;
    [[nodiscard]] auto has_video() const -> bool override;
    [[nodiscard]] auto exporting() const -> bool override;
    [[nodiscard]] auto visible() const -> bool override;
    [[nodiscard]] auto describe() const -> live::Json override;
    [[nodiscard]] auto export_sequence() const -> u64 override;
    [[nodiscard]] auto apply(const ChapterBatch& batch) -> BatchResult override;
    auto undo(const EditOrigin& origin) -> bool override;
    auto select(ChapterId id, std::optional<ChapterEdge> edge) -> void override;
    auto mark_saved() -> void override;
    auto open_video(const std::string& path, std::function<void(std::string)> done) -> void override;
    [[nodiscard]] auto change_output(const live::Json& changes) -> std::optional<live::Failure> override;
    [[nodiscard]] auto start_export() -> std::optional<live::Failure> override;
    auto cancel_export() -> void override;
    auto request_paint() -> void override;

    ChapterDocument& document_;
    QWidget& window_;
    LiveWindowHooks hooks_;
    QElapsedTimer clock_;
    QTimer deadline_;
    live::LiveSession session_;
    live::LocalServer server_;
    u64 export_sequence_ {0};
    bool paint_pending_ {false};
};

} // namespace vidchopper
