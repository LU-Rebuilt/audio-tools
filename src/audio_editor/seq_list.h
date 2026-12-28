#pragma once
// The .seq files of a folder, or the .fev files of a folder and all below it, with a search.

#include "sound_library.h"

#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace audio_editor {

class SeqList : public QWidget {
    Q_OBJECT
public:
    enum Column { File, Sound, Kind, Length, Loop };

    explicit SeqList(const SoundLibrary& library);

    // Shows its .seq files, or if it has none, its .fev files.
    void setFolder(const QString& folder);
    QString folder() const { return folder_; }
    static bool hasSequences(const QString& folder);
    static QStringList projectsBelow(const QString& folder);
    void refresh();                         // reads the folder again
    void markMissing();                     // the library changed
    void select(const QString& path);       // without opening it
    QTreeWidget* tree() { return tree_; }

signals:
    void chosen(const QString& path);       // selected: show it
    void newTab(const QString& path);
    void playRequested(const QString& path);
    void duplicateRequested(const QString& path);

private:
    void refreshProjects();
    void filter();
    void menu(const QPoint& at);

    const SoundLibrary& library_;
    QString folder_;
    bool projects_ = false;
    QLineEdit* search_;
    QCheckBox* onlyMissing_;
    QTreeWidget* tree_;
    QLabel* count_;
};

} // namespace audio_editor
