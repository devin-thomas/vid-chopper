#include "qt/ui/settings_dialog.hpp"

#include "qt/path_utils.hpp"
#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QListWidget>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto control_width = 220;

[[nodiscard]] auto quality_word(const int factor) -> QString {
    if (factor <= 16) {
        return QStringLiteral("Near-lossless, large files");
    }
    if (factor <= 21) {
        return QStringLiteral("High");
    }
    if (factor <= 26) {
        return QStringLiteral("Medium");
    }
    return QStringLiteral("Low, small files");
}

} // namespace

SettingsDialog::SettingsDialog(
    ExportSettings settings, std::function<QString(const ExportSettings&)> example, QWidget* parent)
    : QDialog(parent)
    , settings_ {std::move(settings)}
    , example_ {std::move(example)} {
    setWindowTitle("Settings");
    resize(theme::scaled(760), theme::scaled(560));
    auto* outer = new QHBoxLayout {this};
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    pages_list_ = new QListWidget {this};
    pages_list_->setObjectName("SettingsPages");
    pages_list_->setFixedWidth(theme::scaled(176));
    pages_list_->setAccessibleName("Settings pages");
    outer->addWidget(pages_list_);
    auto* right = new QVBoxLayout {};
    right->setSpacing(0);
    pages_ = new QStackedWidget {this};
    right->addWidget(pages_, 1);
    right->addWidget(make_rule(Qt::Horizontal, this));
    auto* footer = new QHBoxLayout {};
    footer->setContentsMargins(theme::scaled(12), theme::scaled(10), theme::scaled(20), theme::scaled(10));
    auto* reset = make_button("Reset all settings", ButtonKind::Quiet, this);
    set_button_icon(*reset, "undo-2", theme::dim_text);
    auto* close = make_button("Close", ButtonKind::Normal, this);
    footer->addWidget(reset);
    footer->addStretch(1);
    footer->addWidget(close);
    right->addLayout(footer);
    outer->addLayout(right, 1);

    build_clips();
    build_video_and_audio();
    build_chapters();
    build_exporting();
    build_agents();
    build_ffmpeg();
    refresh();

    connect(pages_list_, &QListWidget::currentRowChanged, pages_, &QStackedWidget::setCurrentIndex);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(reset, &QPushButton::clicked, this, [this]() {
        settings_ = ExportSettings {};
        refresh();
        emit settings_changed(settings_);
    });
    set_page(Page::Clips);
}

auto SettingsDialog::set_page(const Page page) -> void {
    pages_list_->setCurrentRow(static_cast<int>(page));
}

auto SettingsDialog::settings() const noexcept -> const ExportSettings& {
    return settings_;
}

auto SettingsDialog::set_ffmpeg_status(const QString& text) -> void {
    ffmpeg_status_->set_text(text);
}

auto SettingsDialog::add_page(const QString& name) -> QVBoxLayout* {
    pages_list_->addItem(name);
    auto* scroll = new QScrollArea {pages_};
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFocusPolicy(Qt::NoFocus);
    auto* content = new QWidget {scroll};
    auto* layout = new QVBoxLayout {content};
    layout->setContentsMargins(theme::scaled(20), theme::scaled(16), theme::scaled(20), theme::scaled(16));
    layout->setSpacing(theme::scaled(10));
    layout->addWidget(new TextLabel {name, {.size = 1.15, .strong = true}, content});
    scroll->setWidget(content);
    pages_->addWidget(scroll);
    return layout;
}

auto SettingsDialog::add_row(
    QVBoxLayout& page, const QString& label, const QString& help, QWidget* control) -> QWidget* {
    auto* row = new QWidget {page.parentWidget()};
    auto* layout = new QHBoxLayout {row};
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(theme::scaled(20));
    auto* words = new QVBoxLayout {};
    words->setSpacing(theme::scaled(1));
    auto* name = new QLabel {label, row};
    name->setBuddy(control);
    name->setWordWrap(true);
    words->addWidget(name);
    if (!help.isEmpty()) {
        auto* text = new TextLabel {help, {.size = 0.92, .tone = "faint"}, row};
        text->setWordWrap(true);
        words->addWidget(text);
    }
    layout->addLayout(words, 1);
    if (qobject_cast<QCheckBox*>(control) == nullptr) {
        control->setFixedWidth(theme::scaled(control_width));
    }
    control->setAccessibleName(label);
    control->setAccessibleDescription(help);
    layout->addWidget(control, 0, Qt::AlignVCenter);
    page.addWidget(row);
    page.addWidget(make_rule(Qt::Horizontal, page.parentWidget()));
    return row;
}

auto SettingsDialog::add_text(QVBoxLayout& page,
    const QString& label,
    const QString& help,
    std::string ExportSettings::*field,
    const QString& placeholder) -> void {
    auto* edit = new QLineEdit {this};
    edit->setPlaceholderText(placeholder);
    connect(edit, &QLineEdit::textEdited, this, [this, field](const QString& text) {
        settings_.*field = qstring_to_utf8(text);
        changed();
    });
    refreshers_.push_back([this, edit, field]() {
        const QString value = utf8_to_qstring(settings_.*field);
        if (edit->text() != value) {
            edit->setText(value);
        }
    });
    static_cast<void>(add_row(page, label, help, edit));
}

auto SettingsDialog::add_number(QVBoxLayout& page,
    const QString& label,
    const QString& help,
    u8 ExportSettings::*field,
    const int minimum,
    const int maximum,
    const QString& suffix,
    const QString& special) -> void {
    auto* spin = new QSpinBox {this};
    spin->setRange(minimum, maximum);
    spin->setSuffix(suffix);
    spin->setSpecialValueText(special);
    connect(spin, &QSpinBox::valueChanged, this, [this, field](const int value) {
        settings_.*field = static_cast<u8>(value);
        changed();
    });
    refreshers_.push_back([this, spin, field]() { spin->setValue(settings_.*field); });
    static_cast<void>(add_row(page, label, help, spin));
}

auto SettingsDialog::add_switch(
    QVBoxLayout& page, const QString& label, const QString& help, bool ExportSettings::*field) -> void {
    auto* box = new QCheckBox {this};
    connect(box, &QCheckBox::toggled, this, [this, field](const bool checked) {
        settings_.*field = checked;
        changed();
    });
    refreshers_.push_back([this, box, field]() { box->setChecked(settings_.*field); });
    static_cast<void>(add_row(page, label, help, box));
}

template <typename Value>
auto SettingsDialog::add_choice(QVBoxLayout& page,
    const QString& label,
    const QString& help,
    Value ExportSettings::*field,
    const std::vector<std::pair<QString, Value>>& choices) -> void {
    auto* combo = new QComboBox {this};
    auto values = std::vector<Value> {};
    for (const auto& [text, value] : choices) {
        combo->addItem(text);
        values.push_back(value);
    }
    connect(combo, &QComboBox::activated, this, [this, field, values](const int index) {
        settings_.*field = values[static_cast<size_t>(index)];
        changed();
    });
    refreshers_.push_back([this, combo, field, values]() {
        const auto found = std::ranges::find(values, settings_.*field);
        // A value from a settings file that is not in the list stays, and the box shows no choice.
        combo->setCurrentIndex(found == values.end() ? -1 : static_cast<int>(found - values.begin()));
    });
    static_cast<void>(add_row(page, label, help, combo));
}

auto SettingsDialog::build_clips() -> void {
    QVBoxLayout& page = *add_page("Clips");
    add_text(page,
        "Folder",
        "Made next to the video. %source% is the video's name.",
        &ExportSettings::output_folder_pattern);
    add_text(
        page, "File name", "%index% is the chapter number and %name% is its name.", &ExportSettings::naming_pattern);
    example_label_ = new TextLabel {{}, {.size = 0.92, .tone = "dim", .elide = Qt::ElideMiddle}, page.parentWidget()};
    page.addWidget(example_label_);
    page.addWidget(make_rule(Qt::Horizontal, page.parentWidget()));
    refreshers_.push_back(
        [this]() { example_label_->set_text(QStringLiteral("First clip: %1").arg(example_(settings_))); });
    add_number(page, "Digits in the number", {}, &ExportSettings::index_padding, 1, 6);
    add_choice<ContainerMode>(page,
        "File type",
        "M4V, AVI and WebM videos are saved as MP4, unless you choose MKV.",
        &ExportSettings::container_mode,
        {{"Same as the video", ContainerMode::Source}, {"MP4", ContainerMode::Mp4}, {"MKV", ContainerMode::Mkv}});
    add_choice<OverwriteMode>(page,
        "If a file already exists",
        {},
        &ExportSettings::overwrite_mode,
        {{"Ask before exporting", OverwriteMode::Ask},
            {"Replace it", OverwriteMode::Overwrite},
            {"Skip that clip", OverwriteMode::Skip}});
    add_switch(page,
        "Replace characters that other systems don't allow in file names",
        {},
        &ExportSettings::sanitize_file_names);
    add_switch(page, "Copy the video's title and tags to each clip", {}, &ExportSettings::copy_source_metadata);
    add_switch(page, "Save a list of the clips as JSON", {}, &ExportSettings::write_json_manifest);
    add_switch(page, "Save a list of the clips as CSV", {}, &ExportSettings::write_csv_manifest);
    page.addStretch(1);
}

auto SettingsDialog::build_video_and_audio() -> void {
    QVBoxLayout& page = *add_page("Video and audio");
#if defined(Q_OS_MACOS)
    const auto hardware = std::pair<QString, EncoderKind> {"HEVC (VideoToolbox)", EncoderKind::HevcVideoToolbox};
#else
    const auto hardware = std::pair<QString, EncoderKind> {"HEVC (NVENC)", EncoderKind::HevcNvenc};
#endif
    add_choice<EncoderKind>(page,
        "Video encoder",
        "Automatic uses the graphics card when it can, and x264 when it can't.",
        &ExportSettings::encoder_kind,
        {{"Automatic", EncoderKind::Auto}, {"H.264 (x264)", EncoderKind::X264}, hardware});
    add_switch(page, "Let Automatic use the graphics card", {}, &ExportSettings::auto_detect_gpu);

    const auto add_quality = [this, &page](const QString& label, u8 ExportSettings::*field) -> void {
        auto* control = new QWidget {this};
        auto* layout = new QVBoxLayout {control};
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(theme::scaled(2));
        auto* slider = new QSlider {Qt::Horizontal, control};
        slider->setRange(0, 51);
        // Lower numbers are better quality, so the slider runs from small files to the best quality.
        slider->setInvertedAppearance(true);
        slider->setInvertedControls(true);
        slider->setAccessibleName(label);
        auto* word = new TextLabel {{}, {.size = 0.92, .tone = "dim"}, control};
        layout->addWidget(slider);
        layout->addWidget(word);
        connect(slider, &QSlider::valueChanged, this, [this, field](const int value) {
            settings_.*field = static_cast<u8>(value);
            changed();
        });
        refreshers_.push_back([this, slider, word, field]() {
            const int value = settings_.*field;
            slider->setValue(value);
            word->set_text(QStringLiteral("%1 (%2)").arg(quality_word(value)).arg(value));
        });
        static_cast<void>(add_row(page, label, {}, control));
    };
    add_quality("x264 quality", &ExportSettings::x264_crf);
    add_choice<std::string>(page,
        "x264 speed",
        "Slower makes smaller files at the same quality.",
        &ExportSettings::x264_preset,
        {{"Fastest", "ultrafast"},
            {"Very fast", "veryfast"},
            {"Fast", "fast"},
            {"Medium", "medium"},
            {"Slow", "slow"},
            {"Slower", "slower"},
            {"Slowest", "veryslow"}});
#if !defined(Q_OS_MACOS)
    add_quality("NVENC quality", &ExportSettings::nvenc_cq);
    add_choice<std::string>(page,
        "NVENC speed",
        {},
        &ExportSettings::nvenc_preset,
        {{"Fastest (p1)", "p1"},
            {"p2", "p2"},
            {"p3", "p3"},
            {"p4", "p4"},
            {"p5", "p5"},
            {"p6", "p6"},
            {"Best quality (p7)", "p7"}});
#endif
    add_choice<AudioMode>(page,
        "Audio",
        {},
        &ExportSettings::audio_mode,
        {{"Keep the original", AudioMode::Copy}, {"Convert to AAC", AudioMode::Aac}});
    auto* bitrate = new QSpinBox {this};
    bitrate->setRange(64, 512);
    bitrate->setSingleStep(32);
    bitrate->setSuffix(" kbps");
    connect(bitrate, &QSpinBox::valueChanged, this, [this](const int value) {
        settings_.aac_bitrate_kbps = static_cast<u16>(value);
        changed();
    });
    QWidget* bitrate_row = add_row(page, "AAC bitrate", {}, bitrate);
    refreshers_.push_back([this, bitrate, bitrate_row]() {
        bitrate->setValue(settings_.aac_bitrate_kbps);
        bitrate_row->setEnabled(settings_.audio_mode == AudioMode::Aac);
    });
    page.addStretch(1);
}

auto SettingsDialog::build_chapters() -> void {
    QVBoxLayout& page = *add_page("Chapters");
    add_choice<TimestampDisplayMode>(page,
        "Show times as",
        {},
        &ExportSettings::display_mode,
        {{"Minutes and seconds", TimestampDisplayMode::Milliseconds},
            {"Seconds and frames", TimestampDisplayMode::Frames}});
    add_switch(
        page, "Start from the video's own chapters when it has them", {}, &ExportSettings::prefer_embedded_chapters);
    add_number(
        page, "Otherwise start with this many equal chapters", {}, &ExportSettings::default_chapter_count, 1, 255);
    add_number(page, "Shortest chapter", {}, &ExportSettings::min_chapter_seconds, 1, 60, " s");
    page.addStretch(1);
}

auto SettingsDialog::build_exporting() -> void {
    QVBoxLayout& page = *add_page("Exporting");
    add_choice<SeekMode>(page,
        "How to reach each chapter",
        "Reading from the beginning takes longer for chapters late in a long video.",
        &ExportSettings::seek_mode,
        {{"Read from the beginning", SeekMode::Accurate}, {"Jump to it", SeekMode::Fast}});
    add_switch(
        page, "Stop if a clip fails", "Clips that are already saved stay saved.", &ExportSettings::stop_on_first_error);
    add_switch(page, "Check the length of every finished clip", {}, &ExportSettings::verify_output_durations);
    add_switch(
        page, "Open the folder when the export finishes", {}, &ExportSettings::open_output_directory_after_export);
    add_switch(page, "Ask before closing a video with unexported changes", {}, &ExportSettings::confirm_exit);
    page.addStretch(1);
}

auto SettingsDialog::build_agents() -> void {
    QVBoxLayout& page = *add_page("Agents");
    add_switch(page,
        "Let agents look at frames",
        "An agent can then check its cuts by looking. Turn this off to save time and tokens.",
        &ExportSettings::agents_see_frames);
    page.addStretch(1);
}

auto SettingsDialog::build_ffmpeg() -> void {
    QVBoxLayout& page = *add_page("FFmpeg");
    ffmpeg_status_ = new TextLabel {"Looking for FFmpeg…", {.tone = "dim"}, page.parentWidget()};
    ffmpeg_status_->setWordWrap(true);
    page.addWidget(ffmpeg_status_);
    page.addWidget(make_rule(Qt::Horizontal, page.parentWidget()));
    add_text(page, "FFmpeg location", "Type ffmpeg to find it automatically.", &ExportSettings::ffmpeg_path);
    add_text(page, "ffprobe location", "Type ffprobe to find it automatically.", &ExportSettings::ffprobe_path);
    add_number(page, "Processor threads", {}, &ExportSettings::ffmpeg_threads, 0, 64, {}, "Automatic");
    add_text(page, "Extra FFmpeg options", "Added to every export command.", &ExportSettings::extra_ffmpeg_args);
    page.addStretch(1);
}

auto SettingsDialog::changed() -> void {
    if (refreshing_) {
        return;
    }
    refresh();
    emit settings_changed(settings_);
}

auto SettingsDialog::refresh() -> void {
    refreshing_ = true;
    for (const Refresh& refresher : refreshers_) {
        refresher();
    }
    refreshing_ = false;
}

} // namespace vidchopper
