// The part of the main window that agents use: what they are told, and what they may ask for.
#include "core/encoder_model.hpp"
#include "core/timecode.hpp"
#include "live/live_protocol.hpp"
#include "live/planned_settings.hpp"
#include "qt/path_utils.hpp"
#include "qt/services/chapter_document.hpp"
#include "qt/services/live_window.hpp"
#include "qt/services/session_controller.hpp"
#include "qt/ui/agent_bar.hpp"
#include "qt/ui/chapter_list.hpp"
#include "qt/ui/cut_view.hpp"
#include "qt/ui/filmstrip.hpp"
#include "qt/ui/log_view_controller.hpp"
#include "qt/ui/main_window.hpp"
#include "qt/ui/notice.hpp"
#include "request/settings_resolution.hpp"
#include "services/create_only_export.hpp"
#include "services/export_planner.hpp"

#include <QApplication>
#include <QEvent>
#include <QLineEdit>
#include <QStackedWidget>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <string_view>
#include <utility>

namespace vidchopper {

namespace {

using live::Failure;
using live::Json;

constexpr auto mark_time_ms = 6000;

[[nodiscard]] auto invalid(std::string message) -> Failure {
    return Failure {.code = std::string {live::code::invalid_request}, .message = std::move(message)};
}

[[nodiscard]] auto clip_state_name(const ClipState state) -> std::string_view {
    switch (state) {
    case ClipState::Waiting:
        return "waiting";
    case ClipState::Working:
        return "working";
    case ClipState::Saved:
        return "saved";
    case ClipState::Kept:
        return "kept";
    case ClipState::Failed:
        return "failed";
    case ClipState::NotSaved:
        return "not_saved";
    }
    return "waiting";
}

[[nodiscard]] auto field_name(const ChapterField field) -> std::string_view {
    switch (field) {
    case ChapterField::Name:
        return "name";
    case ChapterField::Start:
        return "start";
    case ChapterField::End:
        return "end";
    }
    return "name";
}

constexpr auto container_names = std::array<std::string_view, 3> {"source", "mp4", "mkv"};
constexpr auto audio_names = std::array<std::string_view, 2> {"copy", "aac"};

template <size_t Count>
[[nodiscard]] auto place_of(const std::array<std::string_view, Count>& names, const Json& value) -> std::optional<u8> {
    const auto found = value.is_string() ? std::ranges::find(names, value.get<std::string>()) : names.end();
    return found == names.end() ? std::nullopt : std::optional<u8> {static_cast<u8>(found - names.begin())};
}

[[nodiscard]] auto small_number(const Json& value) -> std::optional<u8> {
    return value.is_number_unsigned() && value.get<u64>() <= 255 ? std::optional<u8> {value.get<u8>()} : std::nullopt;
}

// Applies one member of the request to the settings. Returns what is wrong with it, or nothing.
[[nodiscard]] auto apply_output_member(
    const std::string& name, const Json& value, ExportSettings& settings, SettingsOverrides& overrides) -> std::string {
    if (name == "container") {
        const std::optional<u8> place = place_of(container_names, value);
        if (!place.has_value()) {
            return "'container' must be source, mp4 or mkv.";
        }
        settings.container_mode = static_cast<ContainerMode>(*place);
        return {};
    }
    if (name == "audio") {
        const std::optional<u8> place = place_of(audio_names, value);
        if (!place.has_value()) {
            return "'audio' must be copy or aac.";
        }
        settings.audio_mode = static_cast<AudioMode>(*place != 0);
        return {};
    }
    if (name == "encoder") {
        overrides.encoder_kind = value.is_string() ? encoder_kind_from_name(value.get<std::string>()) : std::nullopt;
        return overrides.encoder_kind.has_value() ? std::string {}
                                                  : "'encoder' must be auto, x264, hevc_nvenc or hevc_videotoolbox.";
    }
    if (name == "preset") {
        overrides.preset = value.is_string() ? value.get<std::string>() : std::string {};
        return overrides.preset.empty() ? "'preset' must be the name of an encoder preset." : std::string {};
    }
    for (auto& [key, target] : std::array<std::pair<std::string_view, std::optional<u8>*>, 3> {
             {{"crf", &overrides.crf}, {"cq", &overrides.cq}, {"threads", &overrides.threads}}}) {
        if (name == key) {
            *target = small_number(value);
            return target->has_value() ? std::string {} : std::format("'{}' must be a whole number.", name);
        }
    }
    return std::format("'{}' is not an output setting.", name);
}

} // namespace

auto MainWindow::start_agent_access() -> void {
    live_ = new LiveWindow {*document_,
        *this,
        LiveWindowHooks {
            .has_video = [this]() { return shows_editor(); },
            .exporting = [this]() { return exporting(); },
            .describe = [this]() { return describe_for_agents(); },
            .show_edge =
                [this](const std::optional<ChapterEdge> edge) {
                    if (edge.has_value()) {
                        cut_view_->show_edge(*edge);
                    }
                },
            .open_video = [this](const std::string& path,
                              std::function<void(std::string)> done) { open_for_agent(path, std::move(done)); },
            .change_output = [this](const Json& changes) { return change_output_for_agent(changes); },
            .start_export = [this]() { return start_export_for_agent(); },
            .cancel_export = [this]() { exporter_->cancel(); },
        },
        this};
    mark_timer_.setSingleShot(true);
    mark_timer_.setInterval(mark_time_ms);
    connect(&mark_timer_, &QTimer::timeout, this, [this]() { show_agent_marks({}); });
    connect(live_, &LiveWindow::agents_changed, this, &MainWindow::refresh_agent_bar);
    connect(document_, &ChapterDocument::edited_by_agent, this, [this](const BatchResult& result) {
        show_agent_marks(result.touched);
        mark_timer_.start();
    });
    connect(exporter_, &ExportCoordinator::clip_states_changed, live_, &LiveWindow::export_changed);
    connect(exporter_, &ExportCoordinator::finished, live_, &LiveWindow::export_changed);
    connect(agent_bar_, &AgentBar::follow_requested, live_, &LiveWindow::set_following);
    connect(agent_bar_, &AgentBar::stop_requested, live_, &LiveWindow::stop_agents);
    connect(agent_bar_, &AgentBar::allow_requested, live_, &LiveWindow::allow_agents);
    qApp->installEventFilter(this);

    if (const std::string problem = live_->start(); !problem.empty()) {
        log_->append(LogCategory::Error, utf8_to_qstring(problem));
    }
}

auto MainWindow::show_agent_marks(const std::vector<ChapterId>& chapters) -> void {
    chapter_list_->set_agent_marks(chapters);
    filmstrip_->set_agent_marks(chapters);
}

auto MainWindow::refresh_agent_bar() -> void {
    if (!live_->agents_allowed()) {
        agent_bar_->show_stopped();
        return;
    }
    const std::vector<live::AgentPresence> agents = live_->agents();
    if (agents.empty()) {
        agent_bar_->hide();
        return;
    }
    const live::AgentPresence& latest = agents.front();
    const QString name = utf8_to_qstring(latest.name);
    agent_bar_->show_agent(
        agents.size() == 1 ? name : QStringLiteral("%1 and %2 more").arg(name).arg(agents.size() - 1),
        utf8_to_qstring(latest.last_action),
        live_->following());
}

auto MainWindow::eventFilter(QObject* watched, QEvent* event) -> bool {
    // Someone who clicks, scrolls or types wants to stay where they are.
    const bool typed = event->type() == QEvent::KeyPress && qobject_cast<QLineEdit*>(watched) != nullptr;
    if ((typed || event->type() == QEvent::MouseButtonPress || event->type() == QEvent::Wheel) && live_ != nullptr
        && live_->following() && watched->isWidgetType()) {
        const auto* widget = static_cast<const QWidget*>(watched);
        const bool in_editor = pages_->widget(1)->isAncestorOf(widget);
        if (in_editor && widget != agent_bar_ && !agent_bar_->isAncestorOf(widget)) {
            live_->set_following(false);
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

auto MainWindow::describe_for_agents() const -> Json {
    auto json = Json::object();
    const VideoMetadata* metadata = current_metadata();
    json["frames"] = settings_.agents_see_frames;
    if (metadata == nullptr) {
        json["video"] = nullptr;
        return json;
    }
    auto video = Json {
        {"source", path_to_utf8(metadata->source_path)},
        {"duration", format_millisecond_timecode(metadata->duration_ms)},
        {"duration_ms", metadata->duration_ms},
    };
    if (metadata->frame_rate.valid()) {
        video["frame_rate"] =
            Json {{"numerator", metadata->frame_rate.numerator}, {"denominator", metadata->frame_rate.denominator}};
    }
    json["video"] = std::move(video);

    const ExportSettings& settings = export_settings();
    json["output"] = Json {
        {"directory", path_to_utf8(session_->output_directory())},
        {"container", container_names[static_cast<size_t>(settings.container_mode)]},
        {"audio", audio_names[static_cast<size_t>(settings.audio_mode)]},
        {"encoder", encoder_kind_name(settings.encoder_kind)},
    };
    auto problems = Json::array();
    for (const ChapterProblem& problem : problems_) {
        problems.push_back(Json {
            {"chapter", live::chapter_id_text(document_->ids()[problem.chapter_index])},
            {"field", field_name(problem.field)},
            {"message", problem.message},
        });
    }
    json["problems"] = std::move(problems);
    json["export"] = describe_export_for_agents();
    return json;
}

auto MainWindow::describe_export_for_agents() const -> Json {
    const std::vector<ClipState>& states = exporter_->clip_states();
    if (states.empty()) {
        return finished_export_.is_object() ? finished_export_ : Json {{"state", "none"}, {"run", export_run_}};
    }
    const bool complete = std::ranges::all_of(
        states, [](const ClipState state) { return state == ClipState::Saved || state == ClipState::Kept; });
    const std::string_view state = exporting()               ? "running"
        : exporter_->was_cancelled()                         ? "cancelled"
        : complete && exporter_->failure_summary().isEmpty() ? "succeeded"
                                                             : "failed";
    auto clips = Json::array();
    for (auto index = size_t {0}; index < states.size() && index < document_->ids().size(); ++index) {
        auto clip = Json {
            {"chapter", live::chapter_id_text(document_->ids()[index])},
            {"name", document_->chapters()[index].name},
            {"start", format_millisecond_timecode(document_->chapters()[index].start_ms)},
            {"end", format_millisecond_timecode(document_->chapters()[index].end_ms)},
            {"state", clip_state_name(states[index])},
        };
        if (index < exporter_->clip_paths().size() && !exporter_->clip_paths()[index].empty()) {
            clip["path"] = path_to_utf8(exporter_->clip_paths()[index]);
        }
        clips.push_back(std::move(clip));
    }
    auto manifests = Json::array();
    for (const Path& path : exporter_->manifest_paths()) {
        manifests.push_back(path_to_utf8(path));
    }
    return Json {
        {"state", state},
        {"run", export_run_},
        {"directory", path_to_utf8(session_->output_directory())},
        {"percent", export_total_ms_ == 0 ? u64 {0} : u64 {export_done_ms_ * 100 / export_total_ms_}},
        {"message", qstring_to_utf8(exporter_->failure_summary())},
        {"clips", std::move(clips)},
        {"manifests", std::move(manifests)},
    };
}

auto MainWindow::export_settings() const -> const ExportSettings& {
    return agent_settings_.has_value() ? *agent_settings_ : settings_;
}

auto MainWindow::open_for_agent(const std::string& path, std::function<void(std::string)> done) -> void {
    const Path source = path_from_utf8(path);
    auto error = std::error_code {};
    if (!source.is_absolute() || !std::filesystem::is_regular_file(source, error)) {
        done("There is no file at " + path + ".");
        return;
    }
    if (const VideoMetadata* open = current_metadata(); open != nullptr) {
        if (std::filesystem::equivalent(open->source_path, source, error)) {
            done({});
            return;
        }
    }
    const auto answer = [this, done](const bool opened) -> void {
        done(opened                          ? std::string {}
                : last_load_error_.isEmpty() ? std::string {"The person cancelled reading the video."}
                                             : qstring_to_utf8(last_load_error_));
    };
    last_load_error_.clear();
    if (!request_video_load(source, answer)) {
        done("The window is reading another video.");
    }
}

auto MainWindow::change_output_for_agent(const Json& changes) -> std::optional<Failure> {
    auto settings = ExportSettings {export_settings()};
    auto overrides = SettingsOverrides {};
    auto directory = std::optional<Path> {};
    for (const auto& [name, value] : changes.items()) {
        if (name == "directory") {
            directory = value.is_string() ? path_from_utf8(value.get<std::string>()) : Path {};
            if (!directory->is_absolute()) {
                return invalid("'directory' must be the full path of a folder.");
            }
            continue;
        }
        if (name == "planned") {
            if (!live::apply_planned_settings(value, settings)) {
                return invalid("'planned' must hold every setting of the plan.");
            }
            continue;
        }
        if (std::string problem = apply_output_member(name, value, settings, overrides); !problem.empty()) {
            return invalid(std::move(problem));
        }
    }
    if (const std::vector<std::string> problems = validate_settings_overrides(overrides); !problems.empty()) {
        return invalid(problems.front());
    }
    if (changes.size() > (directory.has_value() ? size_t {1} : size_t {0})) {
        // For this window only: the person's own settings stay as they are.
        agent_settings_ = apply_settings_overrides(settings, overrides);
    }
    if (directory.has_value()) {
        session_->set_output_directory(*directory, true);
    }
    exporter_->forget_run();
    refresh_export_bar();
    return std::nullopt;
}

auto MainWindow::start_export_for_agent() -> std::optional<Failure> {
    if (!problems_.empty()) {
        auto details = Json::object();
        details["problems"] = describe_for_agents()["problems"];
        return Failure {
            .code = "INVALID_CHAPTER_SOURCE",
            .message = "The chapters have a problem to fix first: " + problems_.front().message,
            .details = std::move(details),
        };
    }
    const OutputPlanResult plan = plan_outputs({OutputPlanInput {
        .metadata = *current_metadata(),
        .output_directory = session_->output_directory(),
        .chapters = document_->chapters(),
        .settings = export_settings(),
        .environment = environment_,
        .create_only = true,
    }});
    if (!plan.ok()) {
        return Failure {.code = "INVALID_SETTINGS", .message = plan.errors.front()};
    }
    const AdmissionResult admission = preflight_create_only_export(plan.jobs, CreateOnlyOptions {});
    if (!admission.collisions.empty()) {
        auto collisions = Json::array();
        for (const OutputCollision& collision : admission.collisions) {
            collisions.push_back(Json {
                {"path", path_to_utf8(collision.artifact.path)},
                {"reason", collision_reason_name(collision.reason)},
            });
        }
        return Failure {
            .code = "OUTPUT_COLLISION",
            .message =
                "Files with these names exist already, and an agent never replaces a file. Choose another folder.",
            .details = Json {{"collisions", std::move(collisions)}},
        };
    }
    if (!admission.ok()) {
        return Failure {.code = "PERMISSION_DENIED",
            .message =
                admission.errors.empty() ? "The clips can't be saved in this folder." : admission.errors.front()};
    }
    begin_export(ExportPlan {.settings = export_settings(), .output_directory = session_->output_directory()},
        ExportPolicy::CreateOnly);
    return std::nullopt;
}

} // namespace vidchopper
