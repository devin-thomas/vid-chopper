#pragma once

#include "core/chapter_history.hpp"
#include "live/live_protocol.hpp"
#include "qt/app_settings.hpp"
#include "qt/demo_launch_options.hpp"
#include "qt/services/export_coordinator.hpp"
#include "services/tool_discovery.hpp"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <optional>
#include <vector>

class QAction;
class QCloseEvent;
class QSettings;
class QStackedWidget;

namespace vidchopper {

class AgentBar;
class ChapterDocument;
class ChapterList;
class CutView;
class DemoAutomationController;
class ExportBar;
class Filmstrip;
class GpuDetector;
class LiveWindow;
class LogViewController;
class MediaToolChecker;
class Notice;
class PresentationController;
class SessionController;
class SettingsDialog;
class StartPage;
class StillLoader;
class TextLabel;

class MainWindow final : public QMainWindow {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(MainWindow)

public:
    explicit MainWindow(DemoLaunchOptions demo_options = {}, QWidget* parent = nullptr);

    // Opens the video the app was started with.
    auto open_path(const Path& path) -> void;

protected:
    auto eventFilter(QObject* watched, QEvent* event) -> bool override;
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private slots:
    void open_video();
    void open_chapter_file();
    void save_chapter_file();
    void choose_output_directory();
    void show_output_directory();
    void use_embedded_chapters();
    void space_chapters_evenly();
    void split_selected_chapter();
    void remove_chapter(int index);
    void open_settings();
    void open_agent_dialog();
    void open_command_box();
    void show_about();
    void start_export();
    void handle_export_finished(bool success, const QStringList& errors);

private:
    // An existing file is a problem only once there is something to save, so this is worked out when exporting starts.
    struct ExportPlan {
        ExportSettings settings;
        Path output_directory;
    };

    auto create_actions() -> void;
    auto build_ui() -> void;
    [[nodiscard]] auto build_editor() -> QWidget*;
    auto connect_services() -> void;

    [[nodiscard]] auto request_video_load(const Path& source_path, std::function<void(bool)> completion = {}) -> bool;
    auto open_dropped_or_recent(const Path& path) -> void;
    auto load_chapter_file(const Path& path) -> void;
    auto handle_video_loaded() -> void;
    auto handle_video_load_failed(const QString& error_message) -> void;
    auto handle_tools_checked(const ToolDiscoveryResult& result) -> void;
    auto locate_ffmpeg() -> void;
    auto check_tools() -> void;

    auto show_start_page() -> void;
    auto refresh_problems() -> void;
    auto refresh_export_bar() -> void;
    auto refresh_clips() -> void;
    auto refresh_actions() -> void;
    auto show_progress(quint64 done_ms, quint64 total_ms) -> void;
    auto apply_settings() -> void;
    auto change_settings(const ExportSettings& settings) -> void;
    [[nodiscard]] auto persist_app_settings() -> bool;
    [[nodiscard]] auto recent_videos() const -> QStringList;
    auto remember_video(const Path& path) -> void;

    [[nodiscard]] auto settle_existing_files() -> std::optional<ExportPlan>;
    auto begin_export(const ExportPlan& plan, ExportPolicy policy) -> void;

    auto start_agent_access() -> void;
    auto refresh_agent_bar() -> void;
    auto show_agent_marks(const std::vector<ChapterId>& chapters) -> void;
    [[nodiscard]] auto describe_for_agents() const -> live::Json;
    [[nodiscard]] auto describe_export_for_agents() const -> live::Json;
    auto open_for_agent(const std::string& path, std::function<void(std::string)> done) -> void;
    [[nodiscard]] auto change_output_for_agent(const live::Json& changes) -> std::optional<live::Failure>;
    [[nodiscard]] auto start_export_for_agent() -> std::optional<live::Failure>;
    // The person's settings, with what an agent chose for this window on top.
    [[nodiscard]] auto export_settings() const -> const ExportSettings&;
    [[nodiscard]] auto shows_editor() const -> bool;
    [[nodiscard]] auto may_discard_changes(const QString& title, const QString& action) -> bool;
    [[nodiscard]] auto exporting() const -> bool;
    [[nodiscard]] auto current_metadata() const -> const VideoMetadata*;
    [[nodiscard]] auto first_clip_example(const ExportSettings& settings) const -> QString;
    [[nodiscard]] auto format_summary() const -> QString;
    auto set_default_size() -> void;
    auto fit_minimum_size() -> void;
    [[nodiscard]] auto largest_size() const -> QSize;

    [[nodiscard]] auto seed_demo_scene(DemoScene scene) -> bool;
    auto seed_workspace_demo(bool show_logs) -> bool;

    QString config_path_;
    QSettings* settings_store_ {nullptr};
    bool settings_store_available_ {true};
    ExportSettings settings_;
    // Set by an agent, for this window, and never saved. Gone when the person changes a setting.
    std::optional<ExportSettings> agent_settings_;
    EncoderEnvironment environment_;
    std::optional<ToolDiscoveryResult> tools_;
    std::vector<ChapterProblem> problems_;

    ChapterDocument* document_ {nullptr};
    StillLoader* stills_ {nullptr};
    SessionController* session_ {nullptr};
    ExportCoordinator* exporter_ {nullptr};
    GpuDetector* gpu_detector_ {nullptr};
    MediaToolChecker* tool_checker_ {nullptr};
    PresentationController* presentation_ {nullptr};
    DemoAutomationController* demo_ {nullptr};
    LogViewController* log_ {nullptr};
    LiveWindow* live_ {nullptr};
    QTimer mark_timer_;

    QStackedWidget* pages_ {nullptr};
    StartPage* start_page_ {nullptr};
    TextLabel* file_name_ {nullptr};
    TextLabel* file_facts_ {nullptr};
    TextLabel* chapter_count_ {nullptr};
    Filmstrip* filmstrip_ {nullptr};
    ChapterList* chapter_list_ {nullptr};
    CutView* cut_view_ {nullptr};
    ExportBar* export_bar_ {nullptr};
    AgentBar* agent_bar_ {nullptr};
    Notice* notice_ {nullptr};
    QPointer<SettingsDialog> settings_dialog_;

    QAction* open_video_ {nullptr};
    QAction* undo_ {nullptr};
    QAction* redo_ {nullptr};
    QAction* split_ {nullptr};
    QAction* remove_ {nullptr};
    QAction* command_box_ {nullptr};
    // Actions that need a video, and of those the ones that change the chapters.
    std::vector<QAction*> video_actions_;
    std::vector<QAction*> edit_actions_;

    QElapsedTimer export_clock_;
    quint64 export_done_ms_ {0};
    quint64 export_total_ms_ {0};
    QString last_load_error_;
    // Opening a folder would come between the person and their work when they did not ask for it.
    bool agent_export_ {false};
    // Counts the exports of this window, and keeps how the last one ended. An agent may only ask after the person has
    // gone on editing.
    u64 export_run_ {0};
    live::Json finished_export_;
    // Length of the clips this run has finished, to tell how much of the current one is written.
    quint64 finished_media_ms_ {0};
};

} // namespace vidchopper
