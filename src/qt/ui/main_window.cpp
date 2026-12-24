#include "qt/ui/main_window.hpp"

#include "acquisition/client_registration.hpp"
#include "acquisition/install_discovery.hpp"
#include "core/chapter_plan.hpp"
#include "core/command_builder.hpp"
#include "core/timecode.hpp"
#include "qt/path_utils.hpp"
#include "qt/services/chapter_document.hpp"
#include "qt/services/gpu_detector.hpp"
#include "qt/services/media_tool_checker.hpp"
#include "qt/services/session_controller.hpp"
#include "qt/services/still_loader.hpp"
#include "qt/theme.hpp"
#include "qt/ui/agent_bar.hpp"
#include "qt/ui/agent_dialog.hpp"
#include "qt/ui/chapter_list.hpp"
#include "qt/ui/controls.hpp"
#include "qt/ui/cut_view.hpp"
#include "qt/ui/demo_automation_controller.hpp"
#include "qt/ui/dialogs.hpp"
#include "qt/ui/export_bar.hpp"
#include "qt/ui/filmstrip.hpp"
#include "qt/ui/log_view_controller.hpp"
#include "qt/ui/notice.hpp"
#include "qt/ui/presentation_controller.hpp"
#include "qt/ui/settings_dialog.hpp"
#include "qt/ui/start_page.hpp"
#include "request/chapter_config.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <utility>

namespace vidchopper {

namespace {

#ifndef VIDCHOPPER_DISPLAY_VERSION
#define VIDCHOPPER_DISPLAY_VERSION "0.2.0-alpha"
#endif

constexpr auto default_width = 1180;
constexpr auto default_height = 760;
constexpr auto minimum_width = 900;
constexpr auto minimum_height = 600;
constexpr auto recent_videos_key = "ui/recentVideos";
constexpr auto recent_videos_kept = 5;
constexpr auto quit_wait_ms = 5000;

[[nodiscard]] auto file_size_text(const Path& path) -> QString {
    auto error = std::error_code {};
    const auto bytes = std::filesystem::file_size(path, error);
    if (error) {
        return {};
    }
    const auto megabytes = static_cast<double>(bytes) / 1e6;
    if (megabytes >= 1000.0) {
        return QStringLiteral("%1 GB").arg(megabytes / 1000.0, 0, 'f', 1);
    }
    return QStringLiteral("%1 MB").arg((std::max)(1, qRound(megabytes)));
}

[[nodiscard]] auto video_facts(const VideoMetadata& metadata) -> QString {
    auto facts = QStringList {rough_time(metadata.duration_ms)};
    const auto video = std::ranges::find_if(metadata.streams,
        [](const StreamMetadata& stream) -> bool { return stream.codec_type == "video" && stream.width > 0; });
    if (video != metadata.streams.end()) {
        facts << QStringLiteral("%1 × %2").arg(video->width).arg(video->height);
    }
    if (metadata.frame_rate.valid()) {
        facts << QStringLiteral("%1 fps").arg(QString::number(metadata.frame_rate.as_f64(), 'g', 4));
    }
    if (const QString size = file_size_text(metadata.source_path); !size.isEmpty()) {
        facts << size;
    }
    return facts.join(", ");
}

[[nodiscard]] auto time_left_text(const quint64 done_ms, const quint64 total_ms, const qint64 elapsed_ms) -> QString {
    // The first seconds say little about the rest.
    if (done_ms == 0 || elapsed_ms < 2000) {
        return {};
    }
    const auto left_seconds = static_cast<qint64>(static_cast<double>(elapsed_ms)
        * static_cast<double>(total_ms - done_ms) / static_cast<double>(done_ms) / 1000);
    if (left_seconds < 60) {
        const qint64 shown = (std::max)(left_seconds, qint64 {1});
        return shown == 1 ? QStringLiteral("About 1 second left") : QStringLiteral("About %1 seconds left").arg(shown);
    }
    const qint64 minutes = (left_seconds + 30) / 60;
    if (minutes < 60) {
        return minutes == 1 ? QStringLiteral("About 1 minute left")
                            : QStringLiteral("About %1 minutes left").arg(minutes);
    }
    return QStringLiteral("About %1 h %2 min left").arg(minutes / 60).arg(minutes % 60);
}

[[nodiscard]] auto is_chapter_file(const Path& path) -> bool {
    return chapter_file_format_for_path(path).has_value();
}

// "Clips", then "Clips 2", "Clips 3": the first one that does not exist.
[[nodiscard]] auto next_free_folder(const Path& folder) -> Path {
    for (auto number = 2;; ++number) {
        auto candidate = folder;
        candidate += path_from_utf8(" " + std::to_string(number));
        auto error = std::error_code {};
        if (!std::filesystem::exists(candidate, error)) {
            return candidate;
        }
    }
}

// What is wrong with one of the two programs, or empty when there is only the fact that it was not found.
[[nodiscard]] auto tool_problem(const ToolResolution& tool) -> QString {
    if (tool.ok()) {
        return {};
    }
    const QString name = tool.kind == ToolKind::Ffmpeg ? QStringLiteral("FFmpeg") : QStringLiteral("ffprobe");
    const auto present = std::ranges::find_if(tool.diagnostics, &ToolCandidateDiagnostic::exists);
    if (present != tool.diagnostics.end()) {
        const QString path = path_to_display(present->candidate);
        if (tool.version != ToolVersion {} && !is_supported_tool_version(tool.version)) {
            return QStringLiteral("The %1 at %2 is version %3. VidChopper works with versions 6.1 through 9.")
                .arg(name, path, utf8_to_qstring(format_tool_version(tool.version)));
        }
        return QStringLiteral("The %1 at %2 doesn't run.").arg(name, path);
    }
    if (!tool.diagnostics.empty() && tool.diagnostics.back().source == ToolDiscoverySource::ConfiguredPath) {
        return QStringLiteral("%1 is not at %2, the location in Settings.")
            .arg(name, path_to_display(tool.diagnostics.back().candidate));
    }
    return {};
}

[[nodiscard]] auto missing_tools_text(const ToolDiscoveryResult& result) -> QString {
    auto problems = QStringList {tool_problem(result.ffmpeg), tool_problem(result.ffprobe)};
    problems.removeAll(QString {});
    if (!problems.isEmpty()) {
        return problems.join(QLatin1Char('\n'));
    }
    return result.ffmpeg.ok() ? QStringLiteral("FFmpeg was found, but not ffprobe, which comes with it.")
                              : QStringLiteral("FFmpeg was not found on this computer.");
}

} // namespace

MainWindow::MainWindow(DemoLaunchOptions demo_options, QWidget* parent)
    : QMainWindow(parent)
    , document_(new ChapterDocument {this})
    , stills_(new StillLoader {this})
    , session_(new SessionController {this})
    , exporter_(new ExportCoordinator {this})
    , gpu_detector_(new GpuDetector {this})
    , tool_checker_(new MediaToolChecker {this})
    , presentation_(new PresentationController {*this, this})
    , demo_(new DemoAutomationController {std::move(demo_options), this}) {
    setWindowTitle("VidChopper");
    setAcceptDrops(true);

    const SettingsStore store = create_settings_store(this);
    settings_store_ = store.settings;
    config_path_ = store.config_path;
    settings_store_available_ = store.available;
    const SettingsLoadResult loaded = load_app_settings(*settings_store_);
    settings_ = loaded.values.export_settings;

    // The zoom comes first: every size in the window is worked out from it.
    const bool screen_changed = loaded.values.last_screen_size != presentation_->screen_size();
    presentation_->apply_zoom_percent(
        screen_changed ? presentation_->automatic_zoom_percent() : loaded.values.zoom_percent, false);
    set_default_size();

    create_actions();
    build_ui();
    connect_services();
    apply_settings();
    show_start_page();

    log_->append(LogCategory::Config, QStringLiteral("Config file: %1").arg(config_path_));
    if (!store.error_message.isEmpty()) {
        log_->append(LogCategory::Error, store.error_message);
    }
    for (const QString& diagnostic : loaded.diagnostics) {
        log_->append(LogCategory::Error, diagnostic);
    }
    if (screen_changed) {
        static_cast<void>(persist_app_settings());
    }
    check_tools();
    start_agent_access();

    if (demo_->enabled()) {
        QTimer::singleShot(0, this, [this]() {
            demo_->activate(
                [this](const Path& source, std::function<void(bool)> completion) {
                    return request_video_load(source, std::move(completion));
                },
                [this](const DemoScene scene) { return seed_demo_scene(scene); });
        });
    }
}

auto MainWindow::set_default_size() -> void {
    if (demo_->window_size().has_value()) {
        resize(demo_->window_size()->width, demo_->window_size()->height);
        return;
    }
    fit_minimum_size();
    resize(QSize {theme::scaled(default_width), theme::scaled(default_height)}.boundedTo(largest_size()));
}

auto MainWindow::fit_minimum_size() -> void {
    setMinimumSize(QSize {theme::scaled(minimum_width), theme::scaled(minimum_height)}.boundedTo(largest_size()));
}

auto MainWindow::largest_size() const -> QSize {
    return screen() == nullptr ? QSize {1280, 800} : screen()->availableSize() * 0.94;
}

// ---- Building ---------------------------------------------------------------------------------------------

auto MainWindow::create_actions() -> void {
    const auto add = [this](QMenu* menu, const QString& text, const QKeySequence& shortcut, auto handler) -> QAction* {
        auto* action = menu->addAction(text);
        action->setShortcut(shortcut);
        connect(action, &QAction::triggered, this, handler);
        return action;
    };
    const auto needs_video = [this](QAction* action) -> QAction* {
        video_actions_.push_back(action);
        return action;
    };
    const auto edits = [this](QAction* action) -> QAction* {
        edit_actions_.push_back(action);
        return action;
    };

    auto* file_menu = menuBar()->addMenu("&File");
    open_video_ = add(file_menu, "&Open video…", QKeySequence::Open, &MainWindow::open_video);
    edits(add(file_menu, "Open a &chapter file…", {}, &MainWindow::open_chapter_file));
    needs_video(add(file_menu, "&Save chapter file…", QKeySequence::Save, &MainWindow::save_chapter_file));
    file_menu->addSeparator();
    edits(add(file_menu, "&Export clips", QKeySequence {Qt::CTRL | Qt::Key_E}, &MainWindow::start_export));
    edits(add(file_menu, "Change output &folder…", {}, &MainWindow::choose_output_directory));
    needs_video(add(file_menu, "Show output fo&lder", {}, &MainWindow::show_output_directory));
    file_menu->addSeparator();
    // Qt moves the next two, and About, to the app menu on a Mac.
    auto* settings = add(file_menu, "Se&ttings…", QKeySequence::Preferences, &MainWindow::open_settings);
    if (settings->shortcut().isEmpty()) {
        settings->setShortcut(QKeySequence {Qt::CTRL | Qt::Key_Comma});
    }
    settings->setMenuRole(QAction::PreferencesRole);
    add(file_menu, "E&xit", QKeySequence::Quit, &QWidget::close)->setMenuRole(QAction::QuitRole);

    auto* edit_menu = menuBar()->addMenu("&Edit");
    undo_ = add(edit_menu, "&Undo", QKeySequence::Undo, [this]() { document_->undo(); });
    redo_ = add(edit_menu, "&Redo", QKeySequence::Redo, [this]() { document_->redo(); });
    edit_menu->addSeparator();
    split_ = edits(add(edit_menu, "&Split in half", {}, &MainWindow::split_selected_chapter));
    remove_ = edits(add(edit_menu, "Remove &chapter", QKeySequence {Qt::Key_Delete}, [this]() {
        remove_chapter(document_->selected());
    }));
#if defined(Q_OS_MACOS)
    // The key a Mac keyboard calls Delete.
    remove_->setShortcuts({QKeySequence {Qt::Key_Backspace}, QKeySequence {Qt::Key_Delete}});
#endif
    edit_menu->addSeparator();
    edits(add(edit_menu, "Use the &video's own chapters", {}, &MainWindow::use_embedded_chapters));
    edits(add(edit_menu, "Space chapters &evenly…", {}, &MainWindow::space_chapters_evenly));
    edit_menu->addSeparator();
    needs_video(add(edit_menu, "&Previous chapter", QKeySequence {Qt::Key_Up}, [this]() {
        document_->select(document_->selected() - 1);
    }));
    needs_video(add(edit_menu, "&Next chapter", QKeySequence {Qt::Key_Down}, [this]() {
        document_->select(document_->selected() + 1);
    }));

    auto* view_menu = menuBar()->addMenu("&View");
    command_box_ = add(view_menu, "&Commands…", QKeySequence {Qt::CTRL | Qt::Key_K}, &MainWindow::open_command_box);
    view_menu->addSeparator();
    auto* zoom_in = add(view_menu, "&Larger", {}, [this]() { presentation_->zoom_in(); });
    zoom_in->setShortcuts(QKeySequence::keyBindings(QKeySequence::ZoomIn));
    auto* zoom_out = add(view_menu, "&Smaller", {}, [this]() { presentation_->zoom_out(); });
    zoom_out->setShortcuts(QKeySequence::keyBindings(QKeySequence::ZoomOut));
    add(view_menu, "&Fit to this screen", {}, [this]() { presentation_->reset_zoom(); });
    auto* sizes = view_menu->addMenu("Si&ze");
    for (const int percent : ZoomPolicy::presets()) {
        add(sizes, QStringLiteral("%1%").arg(percent), {}, [this, percent]() {
            presentation_->apply_zoom_percent(percent, true);
        });
    }

    auto* help_menu = menuBar()->addMenu("&Help");
    add(help_menu, "Connect an &agent…", {}, &MainWindow::open_agent_dialog);
    add(help_menu, "VidChopper &guide", {}, []() {
        QDesktopServices::openUrl(QUrl {QStringLiteral("https://vidchopper.app/docs")});
    });
    help_menu->addSeparator();
    add(help_menu, "&About VidChopper", {}, &MainWindow::show_about)->setMenuRole(QAction::AboutRole);
    add(help_menu, "About &Qt", {}, []() { QApplication::aboutQt(); })->setMenuRole(QAction::AboutQtRole);

    const auto step = [this](const Qt::Key key, const int frames) -> void {
        auto* shortcut = new QShortcut {QKeySequence {key}, this};
        connect(shortcut, &QShortcut::activated, this, [this, frames]() {
            if (pages_->currentWidget() != start_page_) {
                cut_view_->step(frames);
            }
        });
    };
    step(Qt::Key_Comma, -1);
    step(Qt::Key_Period, 1);
    step(Qt::Key_Less, -10);
    step(Qt::Key_Greater, 10);
}

auto MainWindow::build_ui() -> void {
    pages_ = new QStackedWidget {this};
    start_page_ = new StartPage {pages_};
    pages_->addWidget(start_page_);
    pages_->addWidget(build_editor());
    setCentralWidget(pages_);
    notice_ = new Notice {*this, *file_name_};

    connect(start_page_, &StartPage::open_requested, this, &MainWindow::open_video);
    connect(start_page_, &StartPage::recent_chosen, this, [this](const QString& path) {
        open_dropped_or_recent(qstring_to_path(path));
    });
    connect(start_page_, &StartPage::cancel_requested, session_, &SessionController::cancel_video_load);
    connect(start_page_, &StartPage::check_again_requested, this, &MainWindow::check_tools);
    connect(start_page_, &StartPage::locate_requested, this, &MainWindow::locate_ffmpeg);
    connect(export_bar_, &ExportBar::export_requested, this, &MainWindow::start_export);
    connect(export_bar_, &ExportBar::continue_requested, this, [this]() {
        log_->append(LogCategory::ExportLifecycle, "Exporting the remaining clips.");
        export_done_ms_ = 0;
        finished_media_ms_ = 0;
        export_clock_.start();
        static_cast<void>(exporter_->continue_export());
        refresh_actions();
        refresh_export_bar();
    });
    connect(export_bar_, &ExportBar::cancel_requested, exporter_, &ExportCoordinator::cancel);
    connect(export_bar_, &ExportBar::change_folder_requested, this, &MainWindow::choose_output_directory);
    connect(export_bar_, &ExportBar::format_requested, this, &MainWindow::open_settings);
    connect(export_bar_, &ExportBar::show_folder_requested, this, &MainWindow::show_output_directory);
    connect(export_bar_, &ExportBar::dismissed, exporter_, &ExportCoordinator::forget_run);
    connect(export_bar_, &ExportBar::show_problem_requested, this, [this]() {
        if (!problems_.empty()) {
            const ChapterProblem& problem = problems_.front();
            document_->select(static_cast<int>(problem.chapter_index));
            if (problem.field != ChapterField::Name) {
                cut_view_->show_edge(problem.field == ChapterField::Start ? ChapterEdge::Start : ChapterEdge::End);
            }
        }
    });
    connect(notice_, &Notice::undo_requested, undo_, &QAction::trigger);
}

auto MainWindow::build_editor() -> QWidget* {
    auto* editor = new QWidget {pages_};
    auto* layout = new QVBoxLayout {editor};
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QHBoxLayout {};
    header->setContentsMargins(theme::scaled(16), theme::scaled(8), theme::scaled(16), theme::scaled(8));
    header->setSpacing(theme::scaled(4));
    auto* names = new QVBoxLayout {};
    names->setSpacing(0);
    file_name_ = new TextLabel {{}, {.size = 1.15, .strong = true, .elide = Qt::ElideMiddle}, editor};
    file_facts_ = new TextLabel {{}, {.size = 0.92, .tone = "faint", .elide = Qt::ElideRight}, editor};
    names->addWidget(file_name_);
    names->addWidget(file_facts_);
    header->addLayout(names, 1);
    const auto add_icon = [editor, header](const QString& icon, const QString& label, QAction* action) -> void {
        QToolButton* button = make_icon_button(icon, label, editor, action->shortcut());
        connect(button, &QToolButton::clicked, action, &QAction::trigger);
        connect(action, &QAction::changed, button, [button, action]() { button->setEnabled(action->isEnabled()); });
        button->setEnabled(action->isEnabled());
        header->addWidget(button);
    };
    agent_bar_ = new AgentBar {editor};
    header->addWidget(agent_bar_);
    header->addSpacing(theme::scaled(4));
    add_icon("undo-2", "Undo", undo_);
    add_icon("redo-2", "Redo", redo_);
    add_icon("search", "Find a command or chapter", command_box_);
    auto* open = make_button("Open video…", ButtonKind::Normal, editor);
    set_button_icon(*open, "folder-open", theme::text);
    connect(open, &QPushButton::clicked, open_video_, &QAction::trigger);
    connect(open_video_, &QAction::changed, open, [this, open]() { open->setEnabled(open_video_->isEnabled()); });
    header->addSpacing(theme::scaled(4));
    header->addWidget(open);
    layout->addLayout(header);

    auto* strip = new QHBoxLayout {};
    strip->setContentsMargins(theme::scaled(16), 0, theme::scaled(16), theme::scaled(8));
    filmstrip_ = new Filmstrip {*document_, *stills_, editor};
    strip->addWidget(filmstrip_);
    layout->addLayout(strip);
    layout->addWidget(make_rule(Qt::Horizontal, editor));

    auto* body = new QHBoxLayout {};
    body->setSpacing(0);
    auto* chapters = new QWidget {editor};
    chapters->setFixedWidth(theme::scaled(400));
    auto* chapters_layout = new QVBoxLayout {chapters};
    chapters_layout->setContentsMargins(0, 0, 0, 0);
    chapters_layout->setSpacing(0);
    auto* list_header = new QHBoxLayout {};
    list_header->setContentsMargins(theme::scaled(12), theme::scaled(4), theme::scaled(8), theme::scaled(4));
    list_header->setSpacing(theme::scaled(2));
    chapter_count_ = new TextLabel {{}, {.strong = true}, chapters};
    list_header->addWidget(chapter_count_, 1);
    auto* split = make_button("Split in half", ButtonKind::Quiet, chapters);
    set_button_icon(*split, "scissors", theme::dim_text);
    connect(split, &QPushButton::clicked, split_, &QAction::trigger);
    connect(split_, &QAction::changed, split, [this, split]() { split->setEnabled(split_->isEnabled()); });
    list_header->addWidget(split);
    auto* more = make_icon_button("ellipsis", "More chapter actions", chapters);
    auto* more_menu = new QMenu {more};
    for (QAction* action : edit_actions_) {
        if (action != split_ && action != remove_ && action->shortcut().isEmpty()) {
            more_menu->addAction(action);
        }
    }
    more->setMenu(more_menu);
    more->setPopupMode(QToolButton::InstantPopup);
    list_header->addWidget(more);
    chapters_layout->addLayout(list_header);
    chapter_list_ = new ChapterList {*document_, chapters};
    chapters_layout->addWidget(chapter_list_, 1);
    connect(chapter_list_, &ChapterList::remove_requested, this, &MainWindow::remove_chapter);
    body->addWidget(chapters);
    body->addWidget(make_rule(Qt::Vertical, editor));
    cut_view_ = new CutView {*document_, *stills_, editor};
    body->addWidget(cut_view_, 1);
    layout->addLayout(body, 1);

    export_bar_ = new ExportBar {editor};
    auto* log_panel = new QWidget {editor};
    auto* log_layout = new QVBoxLayout {log_panel};
    log_layout->setContentsMargins(theme::scaled(16), theme::scaled(8), theme::scaled(16), theme::scaled(8));
    auto* log_text = new QPlainTextEdit {log_panel};
    log_text->setReadOnly(true);
    log_text->setAccessibleName("Log");
    log_text->setFixedHeight(theme::scaled(130));
    auto* everything = new QCheckBox {"Include FFmpeg's own output", log_panel};
    log_layout->addWidget(log_text);
    log_layout->addWidget(everything);
    log_ = new LogViewController {*export_bar_->log_button(), *log_panel, *everything, *log_text, this};
    layout->addWidget(make_rule(Qt::Horizontal, editor));
    layout->addWidget(log_panel);
    layout->addWidget(export_bar_);
    return editor;
}

auto MainWindow::connect_services() -> void {
    connect(presentation_, &PresentationController::zoom_changed, this, [this](const int, const bool persist) {
        fit_minimum_size();
        // The times in the chapter list get their font and width when the list is filled.
        refresh_clips();
        if (persist) {
            static_cast<void>(persist_app_settings());
        }
    });
    connect(gpu_detector_,
        &GpuDetector::finished,
        this,
        [this](const EncoderEnvironment& environment, const QString& diagnostic) {
            environment_ = environment;
            log_->append(LogCategory::App, diagnostic);
            log_->append(LogCategory::App,
                QStringLiteral("Encoder: %1")
                    .arg(utf8_to_qstring(resolve_encoder(settings_, environment_).video_codec)));
        });
    connect(tool_checker_, &MediaToolChecker::finished, this, &MainWindow::handle_tools_checked);
    connect(session_, &SessionController::video_loaded, this, &MainWindow::handle_video_loaded);
    connect(session_, &SessionController::video_load_failed, this, &MainWindow::handle_video_load_failed);
    connect(session_, &SessionController::video_load_cancelled, this, &MainWindow::show_start_page);
    connect(document_, &ChapterDocument::changed, this, [this]() {
        // Its Undo would take back the wrong step.
        notice_->hide();
        exporter_->forget_run();
        refresh_problems();
        refresh_export_bar();
        refresh_actions();
    });

    connect(exporter_, &ExportCoordinator::log_message, log_, &LogViewController::append);
    connect(exporter_, &ExportCoordinator::media_time_changed, this, &MainWindow::show_progress);
    connect(exporter_, &ExportCoordinator::clip_states_changed, this, [this]() {
        refresh_clips();
        refresh_export_bar();
    });
    connect(exporter_, &ExportCoordinator::chapter_started, this, [this](const int, const QString& output_file) {
        finished_media_ms_ = export_done_ms_;
        log_->append(LogCategory::ExportProgress, QStringLiteral("Writing %1").arg(output_file));
    });
    connect(exporter_, &ExportCoordinator::finished, this, &MainWindow::handle_export_finished);
    connect(demo_, &DemoAutomationController::automation_error, this, [this](const QString& message) {
        log_->append(LogCategory::Error, message);
    });
}

// ---- Opening ----------------------------------------------------------------------------------------------

void MainWindow::open_video() {
    const QString path = QFileDialog::getOpenFileName(
        this, "Open video", {}, "Videos (*.mp4 *.mkv *.mov *.m4v *.avi *.webm);;All files (*)");
    if (!path.isEmpty()) {
        open_dropped_or_recent(qstring_to_path(path));
    }
}

auto MainWindow::open_path(const Path& path) -> void {
    static_cast<void>(request_video_load(path));
}

auto MainWindow::shows_editor() const -> bool {
    return current_metadata() != nullptr && pages_->currentWidget() != start_page_;
}

auto MainWindow::open_dropped_or_recent(const Path& path) -> void {
    if (exporting() || !may_discard_changes("Open another video?", "Open the other video")) {
        return;
    }
    static_cast<void>(request_video_load(path));
}

auto MainWindow::request_video_load(const Path& source_path, std::function<void(bool)> completion) -> bool {
    if (session_->probe_busy()) {
        return false;
    }
    start_page_->set_error({});
    if (!session_->request_video_load(path_from_utf8(settings_.ffprobe_path), source_path, std::move(completion))) {
        return false;
    }
    start_page_->show_reading(path_to_qstring(source_path.filename()));
    pages_->setCurrentWidget(start_page_);
    refresh_actions();
    return true;
}

auto MainWindow::handle_video_loaded() -> void {
    const VideoMetadata* metadata = current_metadata();
    if (metadata == nullptr) {
        return;
    }
    const bool uses_own = settings_.prefer_embedded_chapters && !metadata->embedded_chapters.empty();
    exporter_->forget_run();
    static_cast<void>(session_->reset_output_directory(settings_));
    stills_->open(*metadata, path_from_utf8(settings_.ffmpeg_path));
    pages_->setCurrentIndex(1);
    document_->open(uses_own ? metadata->embedded_chapters
                             : build_default_chapters(metadata->duration_ms, settings_.default_chapter_count),
        metadata->duration_ms,
        metadata->frame_rate);
    const QString name = path_to_qstring(metadata->source_path.filename());
    file_name_->set_text(name);
    file_facts_->set_text(video_facts(*metadata));
#if defined(Q_OS_MACOS)
    setWindowTitle(name);
#else
    setWindowTitle(QStringLiteral("%1 - VidChopper").arg(name));
#endif
    remember_video(metadata->source_path);
    log_->append(LogCategory::Probe, QStringLiteral("Loaded %1").arg(path_to_display(metadata->source_path)));
    filmstrip_->setFocus(Qt::OtherFocusReason);
    refresh_actions();
}

auto MainWindow::handle_video_load_failed(const QString& error_message) -> void {
    last_load_error_ = error_message;
    log_->append(LogCategory::Error, error_message);
    show_start_page();
    const auto message = QStringLiteral("This file couldn't be opened as a video. %1").arg(error_message);
    if (current_metadata() != nullptr) {
        notice_->show_message(message, false);
    } else {
        start_page_->set_error(message);
        // The usual reason is that ffprobe is not there, and then the window can help.
        check_tools();
    }
}

auto MainWindow::show_start_page() -> void {
    // A video that was open before stays open when another one fails or is cancelled.
    if (current_metadata() != nullptr) {
        pages_->setCurrentIndex(1);
    } else {
        start_page_->show_welcome(recent_videos(), settings_.default_chapter_count);
        pages_->setCurrentWidget(start_page_);
    }
    refresh_actions();
}

auto MainWindow::check_tools() -> void {
    tool_checker_->check(path_from_utf8(settings_.ffmpeg_path), path_from_utf8(settings_.ffprobe_path));
}

auto MainWindow::handle_tools_checked(const ToolDiscoveryResult& result) -> void {
    const bool were_missing = tools_.has_value() && !tools_->ok();
    tools_ = result;
    const QString status = result.ok() ? QStringLiteral("FFmpeg %1 and ffprobe %2 found.")
                                             .arg(utf8_to_qstring(format_tool_version(result.ffmpeg.version)),
                                                 utf8_to_qstring(format_tool_version(result.ffprobe.version)))
                                       : missing_tools_text(result);
    if (settings_dialog_ != nullptr) {
        settings_dialog_->set_ffmpeg_status(status);
    }
    log_->append(result.ok() ? LogCategory::App : LogCategory::Error,
        result.ok() ? status : utf8_to_qstring(result.failure_reason));
    if (result.ok()) {
        static_cast<void>(gpu_detector_->detect(path_to_qstring(path_from_utf8(settings_.ffmpeg_path))));
    }
    if (current_metadata() != nullptr || session_->probe_busy()) {
        return;
    }
    if (!result.ok()) {
        start_page_->show_tools_missing(status);
    } else if (were_missing) {
        show_start_page();
    }
}

auto MainWindow::locate_ffmpeg() -> void {
    const QString path = QFileDialog::getOpenFileName(this, "Choose FFmpeg");
    if (path.isEmpty()) {
        return;
    }
    const Path ffmpeg = qstring_to_path(path);
    // The two programs come together.
    Path ffprobe = ffmpeg.parent_path() / "ffprobe";
    ffprobe += ffmpeg.extension();
    auto settings = settings_;
    settings.ffmpeg_path = path_to_utf8(ffmpeg);
    auto error = std::error_code {};
    if (std::filesystem::exists(ffprobe, error)) {
        settings.ffprobe_path = path_to_utf8(ffprobe);
    }
    change_settings(settings);
}

void MainWindow::open_chapter_file() {
    const QString path = QFileDialog::getOpenFileName(this,
        "Open a chapter file",
        path_to_qstring(current_metadata() == nullptr ? Path {} : current_metadata()->source_path.parent_path()),
        "Chapter files (*.json *.yaml *.yml)");
    if (!path.isEmpty()) {
        load_chapter_file(qstring_to_path(path));
    }
}

auto MainWindow::load_chapter_file(const Path& path) -> void {
    const VideoMetadata* metadata = current_metadata();
    if (metadata == nullptr || exporting()) {
        return;
    }
    // Only the chapters are taken. Output settings in the file are for the command line.
    const ChapterConfigLoadResult loaded = load_chapter_config(path, metadata->duration_ms, settings_);
    if (!loaded.ok()) {
        const QString reason = utf8_to_qstring(loaded.error_message);
        log_->append(LogCategory::Error, reason);
        notice_->show_message(QStringLiteral("This chapter file couldn't be used. %1").arg(reason), false);
        return;
    }
    document_->replace_all(loaded.config.chapters, "Open chapter file");
    notice_->show_message(
        QStringLiteral("Opened %1 chapters from %2.").arg(document_->count()).arg(path_to_qstring(path.filename())),
        true);
}

void MainWindow::save_chapter_file() {
    const VideoMetadata* metadata = current_metadata();
    if (metadata == nullptr) {
        return;
    }
    Path suggestion = metadata->source_path;
    suggestion.replace_extension(".chapters.json");
    const QString path =
        QFileDialog::getSaveFileName(this, "Save chapter file", path_to_qstring(suggestion), "Chapter files (*.json)");
    if (path.isEmpty()) {
        return;
    }
    auto chapters = QJsonArray {};
    for (const ChapterSegment& chapter : document_->chapters()) {
        auto entry = QJsonObject {
            {"name", utf8_to_qstring(chapter.name)},
            {"start", utf8_to_qstring(format_millisecond_timecode(chapter.start_ms))},
            {"end", utf8_to_qstring(format_millisecond_timecode(chapter.end_ms))},
        };
        if (!chapter.output_name.empty()) {
            entry.insert("outputName", utf8_to_qstring(chapter.output_name));
        }
        chapters.append(entry);
    }
    const auto document = QJsonDocument {QJsonObject {{"version", 1}, {"chapters", chapters}}};
    auto file = QSaveFile {path};
    if (file.open(QIODevice::WriteOnly) && file.write(document.toJson()) >= 0 && file.commit()) {
        document_->set_clean();
        notice_->show_message(QStringLiteral("Saved %1.").arg(QFileInfo {path}.fileName()), false);
    } else {
        notice_->show_message(QStringLiteral("The chapter file couldn't be saved. %1").arg(file.errorString()), false);
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    const QList<QUrl> urls = event->mimeData()->urls();
    if (exporting() || session_->probe_busy() || urls.size() != 1 || !urls.front().isLocalFile()) {
        return;
    }
    event->acceptProposedAction();
    start_page_->set_drop_target(true);
}

void MainWindow::dragLeaveEvent(QDragLeaveEvent* event) {
    QMainWindow::dragLeaveEvent(event);
    start_page_->set_drop_target(false);
}

void MainWindow::dropEvent(QDropEvent* event) {
    start_page_->set_drop_target(false);
    const Path path = qstring_to_path(event->mimeData()->urls().front().toLocalFile());
    event->acceptProposedAction();
    // After the drop is over, so the window the file came from is not held up by a question here.
    QTimer::singleShot(0, this, [this, path]() {
        if (is_chapter_file(path) && current_metadata() != nullptr) {
            load_chapter_file(path);
        } else {
            open_dropped_or_recent(path);
        }
    });
}

auto MainWindow::recent_videos() const -> QStringList {
    auto videos = QStringList {};
    for (const QString& path : settings_store_->value(recent_videos_key).toStringList()) {
        auto error = std::error_code {};
        if (std::filesystem::exists(qstring_to_path(path), error)) {
            videos << path;
        }
    }
    return videos;
}

auto MainWindow::remember_video(const Path& path) -> void {
    if (!settings_store_available_ || demo_->enabled()) {
        return;
    }
    const QString text = path_to_qstring(path);
    QStringList videos = settings_store_->value(recent_videos_key).toStringList();
    videos.removeAll(text);
    videos.prepend(text);
    settings_store_->setValue(recent_videos_key, videos.mid(0, recent_videos_kept));
}

// ---- Editing ----------------------------------------------------------------------------------------------

void MainWindow::use_embedded_chapters() {
    const VideoMetadata* metadata = current_metadata();
    if (metadata == nullptr) {
        return;
    }
    if (metadata->embedded_chapters.empty()) {
        notice_->show_message("This video has no chapters of its own.", false);
        return;
    }
    document_->replace_all(metadata->embedded_chapters, "Use the video's chapters");
    notice_->show_message(QStringLiteral("Using the video's own %1 chapters.").arg(document_->count()), true);
}

void MainWindow::space_chapters_evenly() {
    const std::optional<int> count = ask_chapter_count(this, document_->count());
    if (!count.has_value() || current_metadata() == nullptr) {
        return;
    }
    const int before = document_->count();
    document_->replace_all(
        build_default_chapters(document_->duration_ms(), static_cast<u8>(*count)), "Space chapters evenly");
    notice_->show_message(
        QStringLiteral("Replaced %1 chapters with %2 equal ones.").arg(before).arg(document_->count()), true);
}

void MainWindow::split_selected_chapter() {
    const ChapterSegment* chapter = document_->selected_chapter();
    if (chapter != nullptr && !document_->split_at((chapter->start_ms + chapter->end_ms) / 2)) {
        notice_->show_message("This chapter is too short to split.", false);
    }
}

void MainWindow::remove_chapter(const int index) {
    if (index < 0 || index >= document_->count()) {
        return;
    }
    const QString name = utf8_to_qstring(document_->chapters()[static_cast<size_t>(index)].name);
    if (document_->remove(index)) {
        notice_->show_message(QStringLiteral("Removed %1. That part of the video won't be exported.").arg(name), true);
    } else {
        notice_->show_message("A video needs at least one chapter.", false);
    }
}

auto MainWindow::refresh_problems() -> void {
    problems_ = current_metadata() == nullptr
        ? std::vector<ChapterProblem> {}
        : find_chapter_problems(document_->chapters(), document_->duration_ms(), settings_);
    chapter_list_->set_problems(problems_);
    chapter_count_->set_text(
        document_->count() == 1 ? QStringLiteral("1 chapter") : QStringLiteral("%1 chapters").arg(document_->count()));
}

auto MainWindow::refresh_actions() -> void {
    const bool has_video = shows_editor();
    const bool editable = has_video && !exporting();
    for (QAction* action : video_actions_) {
        action->setEnabled(has_video);
    }
    for (QAction* action : edit_actions_) {
        action->setEnabled(editable);
    }
    open_video_->setEnabled(!exporting() && !session_->probe_busy());
    const auto describe = [](const QString& verb, const ChangeRecord* step) -> QString {
        if (step == nullptr) {
            return verb;
        }
        // A single & would underline the letter after it.
        const QString change = utf8_to_qstring(step->label).replace(QLatin1Char('&'), QStringLiteral("&&"));
        return step->origin.is_person()
            ? QStringLiteral("%1 %2").arg(verb, change)
            : QStringLiteral("%1 %2 by %3").arg(verb, change, utf8_to_qstring(step->origin.name));
    };
    const ChapterHistory& history = document_->history();
    undo_->setText(describe("&Undo", history.undo_step()));
    redo_->setText(describe("&Redo", history.redo_step()));
    undo_->setEnabled(editable && history.can_undo());
    redo_->setEnabled(editable && history.can_redo());
    filmstrip_->set_locked(exporting());
    cut_view_->set_locked(exporting());
}

// ---- Settings ---------------------------------------------------------------------------------------------

void MainWindow::open_settings() {
    auto dialog = SettingsDialog {
        settings_, [this](const ExportSettings& settings) { return first_clip_example(settings); }, this};
    settings_dialog_ = &dialog;
    connect(&dialog, &SettingsDialog::settings_changed, this, &MainWindow::change_settings);
    if (tools_.has_value()) {
        handle_tools_checked(ToolDiscoveryResult {*tools_});
    }
    dialog.exec();
    check_tools();
}

auto MainWindow::change_settings(const ExportSettings& settings) -> void {
    const bool tools_changed =
        settings.ffmpeg_path != settings_.ffmpeg_path || settings.ffprobe_path != settings_.ffprobe_path;
    settings_ = settings;
    agent_settings_.reset();
    if (!persist_app_settings()) {
        notice_->show_message("These settings work now but couldn't be saved. The log has the reason.", false);
    }
    apply_settings();
    if (tools_changed) {
        check_tools();
        if (const VideoMetadata* metadata = current_metadata(); metadata != nullptr) {
            stills_->open(*metadata, path_from_utf8(settings_.ffmpeg_path));
            cut_view_->set_display_mode(settings_.display_mode);
            filmstrip_->update();
        }
    }
}

auto MainWindow::apply_settings() -> void {
    document_->set_rules(u64 {settings_.min_chapter_seconds} * 1000, settings_.max_chapters);
    chapter_list_->set_display_mode(settings_.display_mode);
    cut_view_->set_display_mode(settings_.display_mode);
    if (current_metadata() != nullptr && !session_->output_directory_overridden()) {
        static_cast<void>(session_->reset_output_directory(settings_));
    }
    refresh_problems();
    refresh_export_bar();
}

auto MainWindow::persist_app_settings() -> bool {
    if (!settings_store_available_) {
        return false;
    }
    const SettingsSaveResult result = save_app_settings(*settings_store_,
        AppSettingsSnapshot {
            .export_settings = settings_,
            .zoom_percent = presentation_->zoom_percent(),
            .last_screen_size = presentation_->screen_size(),
        });
    if (!result.success) {
        log_->append(LogCategory::Error, QStringLiteral("Settings were not saved: %1").arg(result.error_message));
    }
    return result.success;
}

auto MainWindow::first_clip_example(const ExportSettings& settings) const -> QString {
    const VideoMetadata* metadata = current_metadata();
    const auto sample = VideoMetadata {.source_path = "My video.mp4", .source_extension = ".mp4"};
    const VideoMetadata& video = metadata == nullptr ? sample : *metadata;
    const auto first = document_->count() == 0 ? ChapterSegment {.name = "Chapter 1"} : document_->chapters().front();
    const Path folder = default_output_directory(video.source_path, settings);
    if (folder.empty()) {
        return QStringLiteral("this folder name can't be used");
    }
    return path_to_display(folder.filename() / output_path_for(video, first, 0, folder, settings).filename());
}

auto MainWindow::format_summary() const -> QString {
    const VideoMetadata* metadata = current_metadata();
    if (metadata == nullptr) {
        return {};
    }
    const ExportSettings& settings = export_settings();
    const QString type = utf8_to_qstring(output_extension_for(*metadata, settings)).mid(1).toUpper();
    switch (settings.encoder_kind) {
    case EncoderKind::Auto:
        return QStringLiteral("%1, automatic encoder").arg(type);
    case EncoderKind::X264:
        return QStringLiteral("%1, x264").arg(type);
    case EncoderKind::HevcNvenc:
        return QStringLiteral("%1, NVENC").arg(type);
    case EncoderKind::HevcVideoToolbox:
        return QStringLiteral("%1, VideoToolbox").arg(type);
    }
    return type;
}

void MainWindow::open_agent_dialog() {
    const Path running = qstring_to_path(QApplication::applicationFilePath());
    auto dialog = AgentDialog {current_discovery_environment(running), current_client_environment(), this};
    dialog.exec();
}

void MainWindow::open_command_box() {
    auto names = QStringList {};
    if (current_metadata() != nullptr) {
        for (const ChapterSegment& chapter : document_->chapters()) {
            names << utf8_to_qstring(chapter.name);
        }
    }
    auto actions = QList<QAction*> {};
    for (const QAction* menu : menuBar()->actions()) {
        if (menu->menu() != nullptr) {
            actions.append(menu->menu()->actions());
        }
    }
    actions.removeAll(command_box_);
    auto* box = new CommandBox {actions, names, this};
    box->setAttribute(Qt::WA_DeleteOnClose);
    connect(box, &CommandBox::chapter_chosen, document_, &ChapterDocument::select);
    box->open();
}

void MainWindow::show_about() {
    QMessageBox::about(this,
        "About VidChopper",
        QStringLiteral(
            "VidChopper %1\n\nSplits a video into one file per chapter. It needs no account and no internet connection.")
            .arg(QStringLiteral(VIDCHOPPER_DISPLAY_VERSION)));
}

// ---- Exporting --------------------------------------------------------------------------------------------

auto MainWindow::exporting() const -> bool {
    return exporter_->busy();
}

void MainWindow::choose_output_directory() {
    const QString folder = QFileDialog::getExistingDirectory(
        this, "Choose where to save the clips", path_to_display(session_->output_directory()));
    if (!folder.isEmpty()) {
        session_->set_output_directory(qstring_to_path(folder), true);
        exporter_->forget_run();
        refresh_export_bar();
    }
}

void MainWindow::show_output_directory() {
    // Before the first export the folder is not there yet; its parent is the closest place.
    Path folder = session_->output_directory();
    auto error = std::error_code {};
    if (!std::filesystem::exists(folder, error)) {
        folder = folder.parent_path();
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(path_to_qstring(folder)));
}

auto MainWindow::settle_existing_files() -> std::optional<ExportPlan> {
    const VideoMetadata& metadata = *current_metadata();
    auto plan = ExportPlan {.settings = export_settings(), .output_directory = session_->output_directory()};
    if (settings_.overwrite_mode != OverwriteMode::Ask) {
        return plan;
    }
    auto existing = QStringList {};
    for (auto index = size_t {0}; index < document_->chapters().size(); ++index) {
        const Path output = output_path_for(
            metadata, document_->chapters()[index], static_cast<u16>(index), plan.output_directory, plan.settings);
        auto error = std::error_code {};
        if (std::filesystem::exists(output, error)) {
            existing << path_to_qstring(output.filename());
        }
    }
    if (existing.isEmpty()) {
        return plan;
    }
    const Path new_folder = next_free_folder(plan.output_directory);
    const std::optional<ExistingFilesChoice> choice = ask_about_existing_files(this,
        existing,
        document_->count(),
        path_to_display(plan.output_directory),
        path_to_qstring(new_folder.filename()));
    if (!choice.has_value()) {
        return std::nullopt;
    }
    switch (*choice) {
    case ExistingFilesChoice::NewFolder:
        plan.output_directory = new_folder;
        session_->set_output_directory(new_folder, true);
        break;
    case ExistingFilesChoice::KeepExisting:
        plan.settings.overwrite_mode = OverwriteMode::Skip;
        break;
    case ExistingFilesChoice::Replace:
        plan.settings.overwrite_mode = OverwriteMode::Overwrite;
        break;
    }
    return plan;
}

void MainWindow::start_export() {
    if (exporting() || current_metadata() == nullptr) {
        return;
    }
    if (!problems_.empty()) {
        emit export_bar_->show_problem_requested();
        return;
    }
    const std::optional<ExportPlan> plan = settle_existing_files();
    if (plan.has_value()) {
        begin_export(*plan, ExportPolicy::Person);
    }
}

auto MainWindow::begin_export(const ExportPlan& plan, const ExportPolicy policy) -> void {
    agent_export_ = policy == ExportPolicy::CreateOnly;
    ++export_run_;
    finished_export_ = nullptr;
    notice_->hide();
    log_->append(LogCategory::ExportLifecycle, "Starting export.");
    export_done_ms_ = 0;
    finished_media_ms_ = 0;
    export_clock_.start();
    exporter_->start_export(
        *current_metadata(), document_->chapters(), plan.output_directory, plan.settings, environment_, policy);
    refresh_actions();
    refresh_clips();
    refresh_export_bar();
}

auto MainWindow::show_progress(const quint64 done_ms, const quint64 total_ms) -> void {
    export_done_ms_ = done_ms;
    export_total_ms_ = total_ms;
    export_bar_->set_progress(done_ms, total_ms, time_left_text(done_ms, total_ms, export_clock_.elapsed()));
    refresh_clips();
}

auto MainWindow::refresh_clips() -> void {
    const std::vector<ClipState>& states = exporter_->clip_states();
    auto percent = 0;
    if (exporting() && states.size() == document_->chapters().size()) {
        // What this run has written, less the clips of this run that are finished, is the clip being written.
        const auto working = std::ranges::find(states, ClipState::Working);
        if (working != states.end()) {
            const ChapterSegment& chapter = document_->chapters()[static_cast<size_t>(working - states.begin())];
            const u64 length = chapter.end_ms - chapter.start_ms;
            const u64 written = export_done_ms_ > finished_media_ms_ ? export_done_ms_ - finished_media_ms_ : 0;
            percent = length == 0 ? 0 : static_cast<int>((std::min)(written * 100 / length, u64 {99}));
        }
    }
    chapter_list_->set_clips(states, percent, exporting());
}

auto MainWindow::refresh_export_bar() -> void {
    const std::vector<ClipState>& states = exporter_->clip_states();
    const auto count = [&states](const ClipState state) -> int {
        return static_cast<int>(std::ranges::count(states, state));
    };
    if (states.empty()) {
        if (!problems_.empty()) {
            export_bar_->show_problems(static_cast<int>(problems_.size()));
        } else {
            export_bar_->show_ready(
                path_to_display(session_->output_directory()), format_summary(), document_->count());
        }
        return;
    }
    const int total = static_cast<int>(states.size());
    if (exporting()) {
        const auto working = std::ranges::find(states, ClipState::Working);
        const auto index = working == states.end() ? size_t {0} : static_cast<size_t>(working - states.begin());
        export_bar_->show_exporting(
            static_cast<int>(index) + 1, total, utf8_to_qstring(document_->chapters()[index].name));
        return;
    }
    const int saved = count(ClipState::Saved);
    const int kept = count(ClipState::Kept);
    const int remaining = total - saved - kept;
    if (remaining == 0 && exporter_->failure_summary().isEmpty()) {
        export_bar_->show_finished(saved, kept, path_to_display(session_->output_directory()));
        return;
    }
    const QString safe = saved == 0 ? QStringLiteral("No clips were saved.")
        : saved == 1                ? QStringLiteral("The first clip is saved.")
                                    : QStringLiteral("%1 clips are saved.").arg(saved);
    if (exporter_->was_cancelled()) {
        export_bar_->show_stopped("Export cancelled", safe, saved + kept, remaining, false);
        return;
    }
    const auto failed = std::ranges::find(states, ClipState::Failed);
    const QString headline = failed == states.end()
        ? exporter_->failure_summary()
        : QStringLiteral("Couldn't save %1. %2")
              .arg(utf8_to_qstring(document_->chapters()[static_cast<size_t>(failed - states.begin())].name),
                  exporter_->failure_summary());
    export_bar_->show_stopped(headline, safe, saved + kept, remaining, true);
}

void MainWindow::handle_export_finished(const bool success, const QStringList& errors) {
    for (const QString& error : errors) {
        log_->append(LogCategory::Error, error);
    }
    if (success) {
        log_->append(LogCategory::ExportLifecycle, "Export complete.");
        document_->set_clean();
        if (settings_.open_output_directory_after_export && !agent_export_) {
            show_output_directory();
        }
    }
    refresh_actions();
    refresh_clips();
    refresh_export_bar();
    finished_export_ = describe_export_for_agents();
}

// ---- Leaving ----------------------------------------------------------------------------------------------

auto MainWindow::may_discard_changes(const QString& title, const QString& action) -> bool {
    if (!settings_.confirm_exit || demo_->enabled() || document_->is_clean()) {
        return true;
    }
    return ask_to_leave(this,
        title,
        "You changed these chapters and haven't exported them or saved a chapter file. The changes will be lost.",
        action);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (exporting()) {
        if (settings_.confirm_exit && !demo_->enabled()
            && !ask_to_leave(this,
                "Quit during the export?",
                "The clip being written will be removed. Finished clips stay saved.",
                "Stop and quit")) {
            event->ignore();
            return;
        }
        // Give FFmpeg a moment to stop, so the unfinished clip can be removed.
        exporter_->cancel();
        auto clock = QElapsedTimer {};
        clock.start();
        while (exporting() && clock.elapsed() < quit_wait_ms) {
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents | QEventLoop::WaitForMoreEvents, 50);
        }
    } else if (!may_discard_changes("Quit without exporting?", "Quit")) {
        event->ignore();
        return;
    }
    QMainWindow::closeEvent(event);
}

auto MainWindow::current_metadata() const -> const VideoMetadata* {
    const std::optional<VideoMetadata>& metadata = session_->metadata();
    return metadata.has_value() ? &*metadata : nullptr;
}

// ---- Demo scenes for captures and package checks ----------------------------------------------------------

auto MainWindow::seed_demo_scene(const DemoScene scene) -> bool {
    switch (scene) {
    case DemoScene::Workspace:
        return seed_workspace_demo(false);
    case DemoScene::WorkspaceLogs:
        return seed_workspace_demo(true);
    case DemoScene::SettingsPrecision:
        if (!seed_workspace_demo(false)) {
            return false;
        }
        settings_dialog_ = new SettingsDialog {
            settings_, [this](const ExportSettings& settings) { return first_clip_example(settings); }, this};
        settings_dialog_->set_page(SettingsDialog::Page::Chapters);
        settings_dialog_->show();
        return true;
    case DemoScene::None:
        return true;
    }
    return false;
}

auto MainWindow::seed_workspace_demo(const bool show_logs) -> bool {
    const VideoMetadata* metadata = current_metadata();
    if (metadata == nullptr) {
        return false;
    }
    const Path output_directory = demo_->capture_output_directory();
    auto error = std::error_code {};
    std::filesystem::create_directories(output_directory, error);
    if (error) {
        log_->append(LogCategory::Error,
            QStringLiteral("Could not create demo output directory '%1': %2")
                .arg(path_to_display(output_directory), utf8_to_qstring(error.message())));
        return false;
    }
    session_->set_output_directory(output_directory, true);
    document_->open(demo_->seeded_chapters(metadata->duration_ms), metadata->duration_ms, metadata->frame_rate);
    document_->select(3);
    log_->set_expanded(show_logs);
    refresh_export_bar();
    return true;
}

} // namespace vidchopper
