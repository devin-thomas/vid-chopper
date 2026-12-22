#include "qt/ui/start_page.hpp"

#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"

#include <QClipboard>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLayoutItem>
#include <QVBoxLayout>

namespace vidchopper {

namespace {

constexpr auto column_width = 440;

// A narrow column in the middle of the window.
[[nodiscard]] auto centered_column(QWidget* page, QWidget*& column) -> QVBoxLayout* {
    auto* outer = new QVBoxLayout {page};
    outer->setContentsMargins(theme::scaled(16), theme::scaled(16), theme::scaled(16), theme::scaled(16));
    column = new QWidget {page};
    column->setFixedWidth(theme::scaled(column_width));
    // Not an alignment: that would ignore how tall wrapped text gets.
    auto* middle = new QHBoxLayout {};
    middle->addStretch(1);
    middle->addWidget(column);
    middle->addStretch(1);
    outer->addStretch(1);
    outer->addLayout(middle);
    outer->addStretch(1);
    auto* layout = new QVBoxLayout {column};
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(theme::scaled(8));
    return layout;
}

} // namespace

StartPage::StartPage(QWidget* parent)
    : QStackedWidget(parent) {
    addWidget(build_welcome());
    addWidget(build_reading());
    addWidget(build_tools_missing());
}

auto StartPage::install_command() -> QString {
#if defined(Q_OS_WIN)
    return QStringLiteral("winget install Gyan.FFmpeg");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("brew install ffmpeg");
#else
    return QStringLiteral("sudo apt install ffmpeg");
#endif
}

auto StartPage::build_welcome() -> QWidget* {
    auto* page = new QWidget {this};
    auto* outer = new QVBoxLayout {page};
    outer->setContentsMargins(theme::scaled(16), theme::scaled(8), theme::scaled(16), theme::scaled(16));
    drop_zone_ = new QFrame {page};
    drop_zone_->setObjectName("DropZone");
    outer->addWidget(drop_zone_);

    auto* column = static_cast<QWidget*>(nullptr);
    QVBoxLayout* layout = centered_column(drop_zone_, column);
    auto* icon = new QLabel {column};
    icon->setPixmap(
        QIcon {":/icons/app_icon.png"}.pixmap(QSize {theme::scaled(64), theme::scaled(64)}, devicePixelRatioF()));
    layout->addWidget(icon, 0, Qt::AlignHCenter);
    layout->addSpacing(theme::scaled(8));
    drop_heading_ = new TextLabel {"Drop a video here", {.size = 1.5, .strong = true}, column};
    layout->addWidget(drop_heading_, 0, Qt::AlignHCenter);
    explanation_ = new TextLabel {{}, {.tone = "dim"}, column};
    explanation_->setWordWrap(true);
    explanation_->setAlignment(Qt::AlignHCenter);
    layout->addWidget(explanation_);
    error_ = new TextLabel {{}, {.tone = "bad"}, column};
    error_->setWordWrap(true);
    error_->setAlignment(Qt::AlignHCenter);
    error_->hide();
    layout->addWidget(error_);
    layout->addSpacing(theme::scaled(8));
    auto* open = make_button("Open video…", ButtonKind::Primary, column);
    open->setFocusPolicy(Qt::StrongFocus);
    connect(open, &QPushButton::clicked, this, &StartPage::open_requested);
    layout->addWidget(open, 0, Qt::AlignHCenter);
    layout->addWidget(new TextLabel {"MP4, MKV, MOV, M4V, AVI or WebM", {.size = 0.92, .tone = "faint"}, column},
        0,
        Qt::AlignHCenter);

    recent_ = new QWidget {column};
    recent_layout_ = new QVBoxLayout {recent_};
    recent_layout_->setContentsMargins(0, theme::scaled(20), 0, 0);
    recent_layout_->setSpacing(0);
    layout->addWidget(recent_);
    return page;
}

auto StartPage::build_reading() -> QWidget* {
    auto* page = new QWidget {this};
    auto* column = static_cast<QWidget*>(nullptr);
    QVBoxLayout* layout = centered_column(page, column);
    reading_ = new TextLabel {{}, {.elide = Qt::ElideMiddle}, column};
    reading_->setAlignment(Qt::AlignCenter);
    layout->addWidget(reading_);
    auto* cancel = make_button("Cancel", ButtonKind::Normal, column);
    connect(cancel, &QPushButton::clicked, this, &StartPage::cancel_requested);
    layout->addWidget(cancel, 0, Qt::AlignHCenter);
    return page;
}

auto StartPage::build_tools_missing() -> QWidget* {
    auto* page = new QWidget {this};
    auto* column = static_cast<QWidget*>(nullptr);
    QVBoxLayout* layout = centered_column(page, column);
    layout->addWidget(new TextLabel {"VidChopper needs FFmpeg", {.size = 1.5, .strong = true}, column});
#if defined(Q_OS_WIN)
    const auto terminal = QStringLiteral("Windows Terminal");
#else
    const auto terminal = QStringLiteral("Terminal");
#endif
    auto* text = new TextLabel {
        QStringLiteral(
            "FFmpeg is the free program that reads and cuts the video. Open %1, paste this command and press "
            "Enter. You only do this once.")
            .arg(terminal),
        {.tone = "dim"},
        column};
    text->setWordWrap(true);
    layout->addWidget(text);

    auto* code = new QFrame {column};
    code->setObjectName("CodeBox");
    auto* code_layout = new QHBoxLayout {code};
    code_layout->setContentsMargins(theme::scaled(12), theme::scaled(4), theme::scaled(4), theme::scaled(4));
    auto* command = new QLabel {install_command(), code};
    command->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    command->setTextInteractionFlags(Qt::TextSelectableByMouse);
    code_layout->addWidget(command, 1);
    copy_button_ = make_button("Copy", ButtonKind::Quiet, code);
    set_button_icon(*copy_button_, "copy", theme::dim_text);
    connect(copy_button_, &QPushButton::clicked, this, [this]() {
        QGuiApplication::clipboard()->setText(install_command());
        copy_button_->setText(" Copied");
    });
    code_layout->addWidget(copy_button_);
    layout->addSpacing(theme::scaled(8));
    layout->addWidget(code);
    layout->addSpacing(theme::scaled(8));

    auto* buttons = new QHBoxLayout {};
    auto* again = make_button("Check again", ButtonKind::Primary, column);
    connect(again, &QPushButton::clicked, this, &StartPage::check_again_requested);
    auto* locate = make_button("Choose FFmpeg's location…", ButtonKind::Normal, column);
    connect(locate, &QPushButton::clicked, this, &StartPage::locate_requested);
    buttons->addWidget(again);
    buttons->addWidget(locate);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    tools_detail_ = new TextLabel {{}, {.size = 0.92, .tone = "faint"}, column};
    tools_detail_->setWordWrap(true);
    layout->addSpacing(theme::scaled(8));
    layout->addWidget(tools_detail_);
    auto* link = new QLabel {
        QStringLiteral("If the command doesn't work, <a href=\"https://ffmpeg.org/download.html\" style=\"color:%1\">"
                       "download FFmpeg from its website</a>.")
            .arg(theme::accent_text.name()),
        column};
    link->setOpenExternalLinks(true);
    link->setWordWrap(true);
    layout->addWidget(link);
    return page;
}

auto StartPage::show_welcome(const QStringList& recent_videos, const int starting_chapters) -> void {
    explanation_->set_text(starting_chapters == 1
            ? QStringLiteral("VidChopper saves each chapter as its own file. It starts from the video's own chapters, "
                             "or from one chapter for the whole video.")
            : QStringLiteral("VidChopper saves each chapter as its own file. It starts from the video's own chapters, "
                             "or from %1 equal ones.")
                  .arg(starting_chapters));
    while (QLayoutItem* item = recent_layout_->takeAt(0)) {
        if (item->widget() != nullptr) {
            item->widget()->deleteLater();
        }
        delete item;
    }
    if (!recent_videos.isEmpty()) {
        recent_layout_->addWidget(new TextLabel {"Recent", {.size = 0.92, .tone = "faint"}, recent_});
    }
    for (const QString& path : recent_videos) {
        const auto info = QFileInfo {path};
        auto* button = make_button(
            recent_->fontMetrics().elidedText(info.fileName(), Qt::ElideMiddle, theme::scaled(column_width - 24)),
            ButtonKind::Link,
            recent_);
        button->setToolTip(path);
        button->setAccessibleName(info.fileName());
        connect(button, &QPushButton::clicked, this, [this, path]() { emit recent_chosen(path); });
        recent_layout_->addWidget(button);
    }
    recent_->setVisible(!recent_videos.isEmpty());
    setCurrentIndex(0);
}

auto StartPage::set_error(const QString& message) -> void {
    error_->set_text(message);
    error_->setVisible(!message.isEmpty());
}

auto StartPage::show_reading(const QString& file_name) -> void {
    reading_->set_text(QStringLiteral("Reading %1…").arg(file_name));
    setCurrentIndex(1);
    setFocus();
}

auto StartPage::show_tools_missing(const QString& detail) -> void {
    tools_detail_->set_text(detail);
    tools_detail_->setVisible(!detail.isEmpty());
    copy_button_->setText(" Copy");
    setCurrentIndex(2);
    // Otherwise the first button has the focus, and looks chosen before Tab is pressed.
    setFocus();
}

auto StartPage::set_drop_target(const bool over) -> void {
    set_style_property(*drop_zone_, "over", over);
    drop_heading_->set_text(over ? "Drop to open this video" : "Drop a video here");
}

} // namespace vidchopper
