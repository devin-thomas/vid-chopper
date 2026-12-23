#include "qt/ui/dialogs.hpp"

#include "qt/theme.hpp"
#include "qt/ui/controls.hpp"
#include "qt/ui/export_bar.hpp"

#include <QAction>
#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QListWidget>
#include <QMenu>
#include <QRadioButton>
#include <QPainter>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

namespace vidchopper {

namespace {

constexpr auto listed_files = 5;
constexpr auto target_role = Qt::UserRole;
constexpr auto shortcut_role = Qt::UserRole + 1;

// A command on the left, its shortcut on the right.
class CommandDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (option.state.testFlag(QStyle::State_Selected)) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(theme::hover);
            painter->drawRoundedRect(option.rect, theme::scaled(5), theme::scaled(5));
        }
        const int margin = theme::scaled(10);
        const QRect space = option.rect.adjusted(margin, 0, -margin, 0);
        const QString shortcut = index.data(shortcut_role).toString();
        painter->setPen(theme::faint_text);
        painter->drawText(space, Qt::AlignRight | Qt::AlignVCenter, shortcut);
        painter->setPen(index.flags().testFlag(Qt::ItemIsEnabled) ? theme::text : theme::faint_text);
        const int room = space.width() - option.fontMetrics.horizontalAdvance(shortcut) - margin;
        painter->drawText(space,
            Qt::AlignLeft | Qt::AlignVCenter,
            option.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, room));
        painter->restore();
    }

    [[nodiscard]] auto sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const -> QSize override {
        static_cast<void>(index);
        return {theme::scaled(100), option.fontMetrics.height() + theme::scaled(12)};
    }
};

[[nodiscard]] auto dialog_layout(QDialog& dialog, const QString& title, const QString& text) -> QVBoxLayout* {
    dialog.setWindowTitle(title);
    auto* layout = new QVBoxLayout {&dialog};
    layout->setContentsMargins(theme::scaled(20), theme::scaled(16), theme::scaled(20), theme::scaled(16));
    layout->setSpacing(theme::scaled(8));
    layout->addWidget(new TextLabel {title, {.size = 1.15, .strong = true}, &dialog});
    if (!text.isEmpty()) {
        auto* label = new TextLabel {text, {.tone = "dim"}, &dialog};
        label->setWordWrap(true);
        layout->addWidget(label);
    }
    return layout;
}

struct DialogButtons {
    QPushButton* accept {nullptr};
    QPushButton* cancel {nullptr};
};

auto add_buttons(QDialog& dialog,
    QVBoxLayout& layout,
    const QString& accept,
    const ButtonKind kind,
    const QString& cancel) -> DialogButtons {
    auto* row = new QHBoxLayout {};
    row->setContentsMargins(0, theme::scaled(8), 0, 0);
    row->addStretch(1);
    const auto buttons = DialogButtons {
        .accept = make_button(accept, kind, &dialog),
        .cancel = make_button(cancel, ButtonKind::Normal, &dialog),
    };
    row->addWidget(buttons.cancel);
    row->addWidget(buttons.accept);
    QObject::connect(buttons.accept, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(buttons.cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    layout.addLayout(row);
    return buttons;
}

} // namespace

auto ask_about_existing_files(QWidget* parent,
    const QStringList& existing_names,
    const int clip_count,
    const QString& folder,
    const QString& new_folder_name) -> std::optional<ExistingFilesChoice> {
    auto dialog = QDialog {parent};
    const auto count = static_cast<int>(existing_names.size());
    const QString title = count == clip_count && count > 1 ? QStringLiteral("All %1 clips already exist").arg(count)
        : count == 1                                       ? QStringLiteral("1 of these clips already exists")
                     : QStringLiteral("%1 of these clips already exist").arg(count);
    QVBoxLayout* layout = dialog_layout(dialog, title, QStringLiteral("In %1").arg(folder));
    dialog.setMinimumWidth(theme::scaled(440));

    auto* files = new QFrame {&dialog};
    files->setObjectName("FileList");
    auto* files_layout = new QVBoxLayout {files};
    files_layout->setSpacing(theme::scaled(2));
    for (const QString& name : existing_names.mid(0, listed_files)) {
        auto* label = new TextLabel {name, {.size = 0.92, .tone = "dim", .elide = Qt::ElideMiddle}, files};
        label->setAttribute(Qt::WA_TranslucentBackground);
        files_layout->addWidget(label);
    }
    if (count > listed_files) {
        files_layout->addWidget(new TextLabel {
            QStringLiteral("and %1 more").arg(count - listed_files), {.size = 0.92, .tone = "faint"}, files});
    }
    layout->addWidget(files);
    layout->addSpacing(theme::scaled(4));

    const int rest = clip_count - count;
    auto* group = new QButtonGroup {&dialog};
    const auto add_choice = [&dialog, layout, group](const ExistingFilesChoice choice,
                                const QString& text,
                                const QString& detail) -> QRadioButton* {
        auto* button = new QRadioButton {text, &dialog};
        button->setAccessibleDescription(detail);
        group->addButton(button, static_cast<int>(choice));
        layout->addWidget(button);
        auto* label = new TextLabel {detail, {.size = 0.92, .tone = "faint", .elide = Qt::ElideMiddle}, &dialog};
        label->setContentsMargins(theme::scaled(27), 0, 0, theme::scaled(4));
        layout->addWidget(label);
        return button;
    };
    QRadioButton* new_folder = add_choice(ExistingFilesChoice::NewFolder, "Save to a new folder", new_folder_name);
    QRadioButton* keep = add_choice(ExistingFilesChoice::KeepExisting,
        "Keep them and export the rest",
        rest == 0 ? QStringLiteral("There are no others to export")
                  : QStringLiteral("Exports the other %1").arg(clip_count_text(rest)));
    keep->setEnabled(rest > 0);
    static_cast<void>(add_choice(ExistingFilesChoice::Replace, "Replace them", "The old files can't be brought back"));

    const DialogButtons buttons = add_buttons(dialog, *layout, {}, ButtonKind::Primary, "Cancel");
    const auto update_button = [buttons, clip_count, rest, group]() -> void {
        const auto choice = static_cast<ExistingFilesChoice>(group->checkedId());
        set_kind(*buttons.accept, choice == ExistingFilesChoice::Replace ? ButtonKind::Danger : ButtonKind::Primary);
        buttons.accept->setText(choice == ExistingFilesChoice::Replace ? QStringLiteral("Replace and export")
                : choice == ExistingFilesChoice::KeepExisting
                ? QStringLiteral("Export %1").arg(clip_count_text(rest))
                : QStringLiteral("Export %1").arg(clip_count_text(clip_count)));
    };
    QObject::connect(group, &QButtonGroup::idToggled, &dialog, [update_button]() { update_button(); });
    new_folder->setChecked(true);
    new_folder->setFocus();
    update_button();
    buttons.accept->setDefault(true);
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return static_cast<ExistingFilesChoice>(group->checkedId());
}

auto ask_chapter_count(QWidget* parent, const int current) -> std::optional<int> {
    auto dialog = QDialog {parent};
    QVBoxLayout* layout =
        dialog_layout(dialog, "Space chapters evenly", "This replaces the chapters you have now. You can undo it.");
    auto* row = new QHBoxLayout {};
    auto* label = new QLabel {"Number of chapters", &dialog};
    auto* count = new QSpinBox {&dialog};
    count->setRange(1, 255);
    count->setValue(current);
    count->selectAll();
    label->setBuddy(count);
    row->addWidget(label);
    row->addStretch(1);
    row->addWidget(count);
    layout->addLayout(row);
    const DialogButtons buttons = add_buttons(dialog, *layout, "Space evenly", ButtonKind::Primary, "Cancel");
    buttons.accept->setDefault(true);
    count->setFocus();
    return dialog.exec() == QDialog::Accepted ? std::optional<int> {count->value()} : std::nullopt;
}

auto ask_to_leave(QWidget* parent, const QString& title, const QString& text, const QString& action) -> bool {
    auto dialog = QDialog {parent};
    QVBoxLayout* layout = dialog_layout(dialog, title, text);
    dialog.setMinimumWidth(theme::scaled(380));
    const DialogButtons buttons = add_buttons(dialog, *layout, action, ButtonKind::Danger, "Stay");
    // Enter keeps the work.
    buttons.cancel->setDefault(true);
    buttons.cancel->setFocus();
    return dialog.exec() == QDialog::Accepted;
}

CommandBox::CommandBox(const QList<QAction*>& actions, const QStringList& chapters, QWidget* parent)
    : QDialog(parent, Qt::Popup)
    , chapters_ {chapters} {
    std::ranges::copy_if(actions, std::back_inserter(actions_), [](const QAction* action) -> bool {
        return action->isEnabled() && action->isVisible() && !action->isSeparator() && action->menu() == nullptr;
    });
    setWindowTitle("Commands");
    auto* layout = new QVBoxLayout {this};
    layout->setContentsMargins(theme::scaled(8), theme::scaled(8), theme::scaled(8), theme::scaled(8));
    input_ = new QLineEdit {this};
    input_->setPlaceholderText("Type a command or a chapter name…");
    input_->setAccessibleName("Command or chapter name");
    input_->installEventFilter(this);
    layout->addWidget(input_);
    list_ = new QListWidget {this};
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setAccessibleName("Matching commands and chapters");
    list_->setItemDelegate(new CommandDelegate {list_});
    layout->addWidget(list_);
    connect(input_, &QLineEdit::textChanged, this, &CommandBox::filter);
    connect(list_, &QListWidget::itemClicked, this, [this]() { run_current(); });
    const int width = (std::min)(theme::scaled(560), parent->width() - theme::scaled(40));
    resize(width, theme::scaled(380));
    move(parent->mapToGlobal(QPoint {(parent->width() - width) / 2, theme::scaled(72)}));
    filter({});
    input_->setFocus();
}

auto CommandBox::filter(const QString& text) -> void {
    list_->clear();
    const QStringList words = text.split(' ', Qt::SkipEmptyParts);
    const auto matches = [&words](const QString& candidate) -> bool {
        return std::ranges::all_of(
            words, [&candidate](const QString& word) -> bool { return candidate.contains(word, Qt::CaseInsensitive); });
    };
    for (auto index = qsizetype {0}; index < actions_.size(); ++index) {
        const QAction* action = actions_[index];
        const QString name = QString {action->text()}.remove('&');
        if (matches(name)) {
            auto* item = new QListWidgetItem {name, list_};
            item->setData(shortcut_role, action->shortcut().toString(QKeySequence::NativeText));
            item->setData(target_role, static_cast<int>(index));
        }
    }
    for (auto index = qsizetype {0}; index < chapters_.size(); ++index) {
        const QString name = QStringLiteral("%1. %2").arg(index + 1).arg(chapters_[index]);
        if (matches(name)) {
            auto* item = new QListWidgetItem {name, list_};
            // Chapters count down from -1, so one number tells the two kinds apart.
            item->setData(target_role, static_cast<int>(-1 - index));
        }
    }
    if (list_->count() == 0) {
        auto* item = new QListWidgetItem {"No command or chapter matches.", list_};
        item->setFlags(Qt::NoItemFlags);
        return;
    }
    list_->setCurrentRow(0);
}

auto CommandBox::run_current() -> void {
    const QListWidgetItem* item = list_->currentItem();
    if (item == nullptr || !item->flags().testFlag(Qt::ItemIsEnabled)) {
        return;
    }
    const int target = item->data(target_role).toInt();
    accept();
    if (target < 0) {
        emit chapter_chosen(-1 - target);
    } else {
        actions_[target]->trigger();
    }
}

auto CommandBox::eventFilter(QObject* watched, QEvent* event) -> bool {
    if (watched == input_ && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
            const int step = key->key() == Qt::Key_Down ? 1 : -1;
            list_->setCurrentRow(std::clamp(list_->currentRow() + step, 0, list_->count() - 1));
            return true;
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            run_current();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

} // namespace vidchopper
