#pragma once

#include "core/models.hpp"

#include <QDialog>

#include <functional>
#include <vector>

class QListWidget;
class QStackedWidget;
class QVBoxLayout;

namespace vidchopper {

class TextLabel;

// Every setting, saved as it changes. The values it does not show stay as they were.
class SettingsDialog final : public QDialog {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(SettingsDialog)

public:
    enum class Page : int {
        Clips = 0,
        VideoAndAudio = 1,
        Chapters = 2,
        Exporting = 3,
        Agents = 4,
        Ffmpeg = 5,
    };

    // `example` turns settings into the path of the first clip, to show what the name patterns do.
    SettingsDialog(ExportSettings settings, std::function<QString(const ExportSettings&)> example, QWidget* parent);

    auto set_page(Page page) -> void;
    [[nodiscard]] auto settings() const noexcept -> const ExportSettings&;
    auto set_ffmpeg_status(const QString& text) -> void;

signals:
    void settings_changed(const ExportSettings& settings);

private:
    using Refresh = std::function<void()>;

    [[nodiscard]] auto add_page(const QString& name) -> QVBoxLayout*;
    auto add_row(QVBoxLayout& page, const QString& label, const QString& help, QWidget* control) -> QWidget*;
    auto add_text(QVBoxLayout& page,
        const QString& label,
        const QString& help,
        std::string ExportSettings::*field,
        const QString& placeholder = {}) -> void;
    auto add_number(QVBoxLayout& page,
        const QString& label,
        const QString& help,
        u8 ExportSettings::*field,
        int minimum,
        int maximum,
        const QString& suffix = {},
        const QString& special = {}) -> void;
    auto add_switch(QVBoxLayout& page, const QString& label, const QString& help, bool ExportSettings::*field) -> void;
    template <typename Value>
    auto add_choice(QVBoxLayout& page,
        const QString& label,
        const QString& help,
        Value ExportSettings::*field,
        const std::vector<std::pair<QString, Value>>& choices) -> void;

    auto build_clips() -> void;
    auto build_video_and_audio() -> void;
    auto build_chapters() -> void;
    auto build_exporting() -> void;
    auto build_agents() -> void;
    auto build_ffmpeg() -> void;
    auto changed() -> void;
    auto refresh() -> void;

    ExportSettings settings_;
    std::function<QString(const ExportSettings&)> example_;
    std::vector<Refresh> refreshers_;
    QListWidget* pages_list_ {nullptr};
    QStackedWidget* pages_ {nullptr};
    TextLabel* example_label_ {nullptr};
    TextLabel* ffmpeg_status_ {nullptr};
    bool refreshing_ {false};
};

} // namespace vidchopper
