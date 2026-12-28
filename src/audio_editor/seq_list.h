#pragma once
// The .seq files of a folder, with a search.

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

    void setFolder(const QString& folder);
    QString folder() const { return folder_; }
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
    void filter();
    void menu(const QPoint& at);

    const SoundLibrary& library_;
    QString folder_;
    QLineEdit* search_;
    QCheckBox* onlyMissing_;
    QTreeWidget* tree_;
    QLabel* count_;
};

} // namespace audio_editor
