#include "qt/ui/chapter_list.hpp"

#include "qt/path_utils.hpp"
#include "qt/services/chapter_document.hpp"
#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"

#include <QApplication>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace vidchopper {

namespace {

struct ClipLook {
    QString text;
    QString icon;
    QColor color;
    QString tone;
};

[[nodiscard]] auto look_of(const ClipState state, const int percent) -> ClipLook {
    switch (state) {
    case ClipState::Waiting:
        return {.text = "Waiting", .tone = "faint"};
    case ClipState::Working:
        return {.text = QStringLiteral("%1%").arg(percent)};
    case ClipState::Saved:
        return {.text = "Saved", .icon = "check", .color = theme::good, .tone = "good"};
    case ClipState::Kept:
        return {.text = "Kept", .icon = "check", .color = theme::dim_text, .tone = "dim"};
    case ClipState::Failed:
        return {.text = "Failed", .icon = "circle-alert", .color = theme::bad, .tone = "bad"};
    case ClipState::NotSaved:
        return {.text = "Not saved", .tone = "faint"};
    }
    return {};
}

} // namespace

ChapterRow::ChapterRow(QWidget* parent)
    : QFrame(parent) {
    setObjectName("ChapterRow");
    setProperty("chosen", false);
    auto* grid = new QGridLayout {this};
    grid->setContentsMargins(theme::scaled(4), theme::scaled(3), theme::scaled(8), theme::scaled(3));
    grid->setHorizontalSpacing(theme::scaled(4));
    grid->setVerticalSpacing(0);
    grid->setColumnStretch(1, 1);

    number_ = new TextLabel {{}, {.size = 0.9, .tone = "faint"}, this};
    number_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    grid->addWidget(number_, 0, 0);

    name_ = new InlineEdit {this};
    grid->addWidget(name_, 0, 1);

    auto* times = new QHBoxLayout {};
    times->setSpacing(theme::scaled(2));
    start_ = new InlineEdit {this};
    end_ = new InlineEdit {this};
    length_ = new TextLabel {{}, {.size = 0.92, .tone = "faint"}, this};
    length_->setContentsMargins(0, 0, 0, theme::scaled(1));
    times->addWidget(start_);
    auto* to = new TextLabel {"to", {.size = 0.92, .tone = "faint"}, this};
    to->setContentsMargins(0, 0, 0, theme::scaled(1));
    times->addWidget(to);
    times->addWidget(end_);
    times->addStretch(1);
    times->addWidget(length_);
    grid->addLayout(times, 1, 1);

    auto* trailing = new QHBoxLayout {};
    trailing->setSpacing(0);
    remove_ = make_icon_button("trash-2", "Remove chapter", this, QKeySequence {Qt::Key_Delete});
    trailing->addWidget(remove_);
    clip_ = new QWidget {this};
    auto* clip = new QHBoxLayout {clip_};
    clip->setContentsMargins(theme::scaled(8), 0, 0, 0);
    clip->setSpacing(theme::scaled(4));
    clip_icon_ = new QLabel {clip_};
    clip_text_ = new TextLabel {{}, {.size = 0.9}, clip_};
    clip->addWidget(clip_icon_);
    clip->addWidget(clip_text_, 1);
    trailing->addWidget(clip_);
    grid->addLayout(trailing, 0, 2, 2, 1, Qt::AlignVCenter);

    problem_ = new TextLabel {{}, {.size = 0.9, .tone = "bad"}, this};
    problem_->setWordWrap(true);
    problem_->setContentsMargins(theme::scaled(7), 0, 0, theme::scaled(3));
    grid->addWidget(problem_, 2, 1, 1, 2);

    for (InlineEdit* edit : {name_, start_, end_}) {
        connect(edit, &InlineEdit::focused, this, &ChapterRow::chosen);
    }
    connect(name_, &InlineEdit::committed, this, &ChapterRow::renamed);
    connect(start_, &InlineEdit::committed, this, [this](const QString& text) {
        emit time_entered(ChapterEdge::Start, text);
        start_->restore();
    });
    connect(end_, &InlineEdit::committed, this, [this](const QString& text) {
        emit time_entered(ChapterEdge::End, text);
        end_->restore();
    });
    connect(remove_, &QToolButton::clicked, this, &ChapterRow::remove_requested);
}

auto ChapterRow::show_content(const Content& content, const TimeText& times, const QString& widest_time) -> void {
    // The width also tells the way times are written and the length of the video.
    if (shown_ == content && shown_width_ == widest_time && shown_zoom_ == theme::zoom()) {
        return;
    }
    shown_ = content;
    shown_width_ = widest_time;
    shown_zoom_ = theme::zoom();
    const ChapterSegment& chapter = content.chapter;
    const QString name = utf8_to_qstring(chapter.name);
    chosen_ = content.chosen;
    can_remove_ = content.removable && !content.locked && !content.clip.has_value();
    set_style_property(*this, "chosen", content.chosen);
    number_->set_text(QString::number(content.number));

    name_->set_value(name);
    name_->setToolTip(name);
    name_->setAccessibleName(QStringLiteral("Name of chapter %1").arg(content.number));
    name_->setPlaceholderText("Chapter name");
    start_->set_value(times.format(chapter.start_ms));
    start_->setAccessibleName(QStringLiteral("Start of chapter %1").arg(content.number));
    end_->set_value(times.format(chapter.end_ms));
    end_->setAccessibleName(QStringLiteral("End of chapter %1").arg(content.number));
    auto small_font = QApplication::font();
    small_font.setPointSizeF(small_font.pointSizeF() * 0.92);
    for (InlineEdit* edit : {start_, end_}) {
        edit->setFont(small_font);
        edit->setReadOnly(content.locked);
    }
    name_->setReadOnly(content.locked);
    length_->set_text(
        chapter.end_ms > chapter.start_ms ? times.format(chapter.end_ms - chapter.start_ms) : QStringLiteral("—"));

    const bool has_problem = content.problem.has_value();
    const auto wrong = [&content, has_problem](
                           const ChapterField field) -> bool { return has_problem && content.problem->field == field; };
    name_->set_problem(wrong(ChapterField::Name));
    start_->set_problem(wrong(ChapterField::Start));
    end_->set_problem(wrong(ChapterField::End));
    problem_->set_text(has_problem ? utf8_to_qstring(content.problem->message) : QString {});
    problem_->setVisible(has_problem);
    for (InlineEdit* edit : {name_, start_, end_}) {
        edit->setAccessibleDescription(has_problem ? problem_->text() : QString {});
    }
    show_clip_state(content);
    // Last, because the style of a field with or without a problem has its own margins.
    fit_columns();
    update_remove_button();
}

auto ChapterRow::chapter_id() const noexcept -> ChapterId {
    return chapter_id_;
}

auto ChapterRow::set_chapter_id(const ChapterId id) -> void {
    if (id == chapter_id_) {
        return;
    }
    chapter_id_ = id;
    shown_.reset();
    // Text being typed for one chapter must never land on another.
    for (InlineEdit* edit : {name_, start_, end_}) {
        edit->restore();
        if (edit->hasFocus()) {
            edit->clearFocus();
        }
    }
}

auto ChapterRow::set_agent_mark(const bool marked) -> void {
    if (marked != agent_mark_) {
        agent_mark_ = marked;
        update();
    }
}

auto ChapterRow::tab_stops() const -> std::vector<QWidget*> {
    return {name_, start_, end_, remove_};
}

void ChapterRow::paintEvent(QPaintEvent* event) {
    QFrame::paintEvent(event);
    if (!agent_mark_) {
        return;
    }
    auto painter = QPainter {this};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    const auto radius = static_cast<qreal>(theme::scaled(6));
    auto tint = theme::agent;
    tint.setAlpha(28);
    painter.setBrush(tint);
    painter.drawRoundedRect(QRectF {rect()}, radius, radius);
    const auto width = static_cast<qreal>(theme::scaled(3));
    const auto inset = static_cast<qreal>(theme::scaled(4));
    painter.setBrush(theme::agent);
    painter.drawRoundedRect(QRectF {0, inset, width, height() - 2 * inset}, width / 2, width / 2);
}

auto ChapterRow::fit_columns() -> void {
    number_->setFixedWidth(number_->fontMetrics().horizontalAdvance("888"));
    start_->fit_width(shown_width_);
    end_->fit_width(shown_width_);
    // One width for every state, so the lengths beside it stay in line.
    clip_->setFixedWidth(clip_text_->fontMetrics().horizontalAdvance("Not saved") + theme::scaled(28));
}

auto ChapterRow::show_clip_state(const Content& content) -> void {
    const bool shown = content.clip.has_value();
    clip_->setVisible(shown);
    remove_->setVisible(!shown);
    if (!shown) {
        return;
    }
    const ClipLook look = look_of(*content.clip, content.percent);
    clip_icon_->setVisible(!look.icon.isEmpty());
    if (!look.icon.isEmpty()) {
        clip_icon_->setPixmap(theme::icon_pixmap(look.icon, look.color, theme::scaled(14), devicePixelRatioF()));
    }
    set_style_property(*clip_text_, "tone", look.tone);
    clip_text_->set_text(look.text);
}

auto ChapterRow::update_remove_button() -> void {
    // Always in the layout, so the row does not shift under the pointer.
    const bool visible = can_remove_ && (chosen_ || underMouse());
    remove_->setEnabled(visible);
    remove_->setIcon(visible ? theme::icon("trash-2", theme::dim_text) : QIcon {});
}

void ChapterRow::mousePressEvent(QMouseEvent* event) {
    QFrame::mousePressEvent(event);
    emit chosen();
}

void ChapterRow::enterEvent(QEnterEvent* event) {
    QFrame::enterEvent(event);
    update_remove_button();
}

void ChapterRow::leaveEvent(QEvent* event) {
    QFrame::leaveEvent(event);
    update_remove_button();
}

ChapterList::ChapterList(ChapterDocument& document, QWidget* parent)
    : QScrollArea(parent)
    , document_ {document} {
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFocusPolicy(Qt::NoFocus);
    setAccessibleName("Chapters");
    auto* content = new QWidget {this};
    rows_layout_ = new QVBoxLayout {content};
    rows_layout_->setContentsMargins(theme::scaled(4), 0, theme::scaled(4), theme::scaled(4));
    rows_layout_->setSpacing(0);
    rows_layout_->addStretch(1);
    setWidget(content);
    connect(&document_, &ChapterDocument::changed, this, &ChapterList::sync);
    connect(&document_, &ChapterDocument::selection_changed, this, &ChapterList::sync);
}

auto ChapterList::set_display_mode(const TimestampDisplayMode mode) -> void {
    mode_ = mode;
    sync();
}

auto ChapterList::set_problems(std::vector<ChapterProblem> problems) -> void {
    if (problems == problems_) {
        return;
    }
    problems_ = std::move(problems);
    sync();
}

auto ChapterList::set_clips(const std::vector<ClipState>& clips, const int working_percent, const bool locked) -> void {
    clips_ = clips;
    working_percent_ = working_percent;
    locked_ = locked;
    sync();
}

auto ChapterList::time_text() const -> TimeText {
    return TimeText {.mode = mode_, .frame_rate = document_.frame_rate()};
}

auto ChapterList::set_agent_marks(std::vector<ChapterId> marks) -> void {
    agent_marks_ = std::move(marks);
    for (ChapterRow* row : rows_) {
        row->set_agent_mark(std::ranges::find(agent_marks_, row->chapter_id()) != agent_marks_.end());
    }
}

auto ChapterList::new_row() -> ChapterRow* {
    auto* row = new ChapterRow {widget()};
    // The list can change between the first letter and the last, so a row always speaks for its chapter, not its place.
    const auto index = [this, row]() -> int { return document_.index_of(row->chapter_id()); };
    connect(row, &ChapterRow::chosen, this, [this, index]() { document_.select(index()); });
    connect(row, &ChapterRow::renamed, this, [this, index](const QString& name) { document_.rename(index(), name); });
    connect(row, &ChapterRow::time_entered, this, [this, index](const ChapterEdge edge, const QString& text) {
        // Text that is not a time changes nothing, and the field shows the old time again.
        if (const std::optional<u64> time = time_text().parse(text); time.has_value()) {
            document_.set_edge(index(), edge, *time);
        }
    });
    connect(row, &ChapterRow::remove_requested, this, [this, index]() { emit remove_requested(index()); });
    return row;
}

auto ChapterList::match_rows() -> void {
    const std::vector<ChapterId>& ids = document_.ids();
    const auto same = [&ids, this]() -> bool {
        for (auto index = size_t {0}; index < ids.size(); ++index) {
            if (index >= rows_.size() || rows_[index]->chapter_id() != ids[index]) {
                return false;
            }
        }
        return true;
    };
    if (same()) {
        for (auto index = ids.size(); index < rows_.size(); ++index) {
            rows_[index]->set_chapter_id(0);
        }
        return;
    }

    auto places = std::unordered_map<ChapterId, size_t> {};
    for (auto index = size_t {0}; index < ids.size(); ++index) {
        places.emplace(ids[index], index);
    }
    auto next = std::vector<ChapterRow*>(ids.size(), nullptr);
    auto spare = std::vector<ChapterRow*> {};
    for (ChapterRow* row : rows_) {
        const auto place = places.find(row->chapter_id());
        if (place != places.end() && next[place->second] == nullptr) {
            next[place->second] = row;
        } else {
            spare.push_back(row);
        }
    }
    auto taken = size_t {0};
    for (auto index = size_t {0}; index < next.size(); ++index) {
        if (next[index] == nullptr) {
            next[index] = taken < spare.size() ? spare[taken++] : new_row();
            next[index]->set_chapter_id(ids[index]);
        }
    }
    for (; taken < spare.size(); ++taken) {
        spare[taken]->set_chapter_id(0);
        next.push_back(spare[taken]);
    }
    for (auto index = size_t {0}; index < next.size(); ++index) {
        const auto place = static_cast<int>(index);
        if (rows_layout_->indexOf(next[index]) != place) {
            rows_layout_->removeWidget(next[index]);
            rows_layout_->insertWidget(place, next[index]);
        }
    }
    QWidget* before = nullptr;
    for (const ChapterRow* row : next) {
        for (QWidget* stop : row->tab_stops()) {
            if (before != nullptr) {
                QWidget::setTabOrder(before, stop);
            }
            before = stop;
        }
    }
    rows_ = std::move(next);
}

auto ChapterList::sync() -> void {
    const std::vector<ChapterSegment>& chapters = document_.chapters();
    match_rows();
    const TimeText times = time_text();
    const QString widest = times.widest(document_.duration_ms());
    for (auto index = size_t {0}; index < rows_.size(); ++index) {
        ChapterRow* row = rows_[index];
        row->setVisible(index < chapters.size());
        if (index >= chapters.size()) {
            continue;
        }
        const auto problem = std::ranges::find(problems_, index, &ChapterProblem::chapter_index);
        row->show_content(
            ChapterRow::Content {
                .number = static_cast<int>(index) + 1,
                .chapter = chapters[index],
                .chosen = static_cast<int>(index) == document_.selected(),
                .locked = locked_,
                .removable = chapters.size() > 1,
                .problem = problem == problems_.end() ? std::nullopt : std::optional<ChapterProblem> {*problem},
                .clip = index < clips_.size() ? std::optional<ClipState> {clips_[index]} : std::nullopt,
                .percent = working_percent_,
            },
            times,
            widest);
        row->set_agent_mark(std::ranges::find(agent_marks_, row->chapter_id()) != agent_marks_.end());
    }
    // After the layout has placed new rows.
    QTimer::singleShot(0, this, [this]() {
        const int selected = document_.selected();
        if (selected >= 0 && selected < static_cast<int>(rows_.size())) {
            ensureWidgetVisible(rows_[static_cast<size_t>(selected)], 0, theme::scaled(4));
        }
    });
}

} // namespace vidchopper
