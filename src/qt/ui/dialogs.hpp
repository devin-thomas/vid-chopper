#pragma once

#include "core/models.hpp"

#include <QDialog>
#include <QStringList>

#include <optional>

class QAction;
class QLineEdit;
class QListWidget;

namespace vidchopper {

enum class ExistingFilesChoice : u8 {
    NewFolder = 0,
    KeepExisting = 1,
    Replace = 2,
};

// Asks once, before anything is written, about every clip that already exists. Nothing when it was cancelled.
[[nodiscard]] auto ask_about_existing_files(QWidget* parent,
    const QStringList& existing_names,
    int clip_count,
    const QString& folder,
    const QString& new_folder_name) -> std::optional<ExistingFilesChoice>;

[[nodiscard]] auto ask_chapter_count(QWidget* parent, int current) -> std::optional<int>;

// Returns true when the person chose to go on. `action` names what happens, like "Quit".
[[nodiscard]] auto ask_to_leave(
    QWidget* parent, const QString& title, const QString& text, const QString& action) -> bool;

// A list of everything the window can do and every chapter, filtered while typing.
class CommandBox final : public QDialog {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(CommandBox)

public:
    CommandBox(const QList<QAction*>& actions, const QStringList& chapters, QWidget* parent);

signals:
    void chapter_chosen(int index);

protected:
    auto eventFilter(QObject* watched, QEvent* event) -> bool override;

private:
    auto filter(const QString& text) -> void;
    auto run_current() -> void;

    QList<QAction*> actions_;
    QStringList chapters_;
    QLineEdit* input_ {nullptr};
    QListWidget* list_ {nullptr};
};

} // namespace vidchopper
