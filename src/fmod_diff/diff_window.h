#pragma once
#include "diff_common.h"

#include <QFileSystemWatcher>
#include <QMainWindow>
#include <QTimer>

#include <memory>

class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

// Two files to compare, and what changed between them as a tree.
class DiffWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit DiffWindow(QWidget* parent = nullptr);

    // Two files: the one saved first is "before". One file: fills the next free place.
    void openFiles(const QStringList& paths);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void browse(QLineEdit* into);
    void compare();
    void fill();
    void filter();
    void openAll(bool open);
    void copyRows();
    void savePage();

    QLineEdit* before_ = nullptr;
    QLineEdit* after_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* warnings_ = nullptr;
    QLineEdit* find_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QFileSystemWatcher watcher_;
    QTimer reload_;                       // waits for a file being rebuilt to settle
    std::unique_ptr<DiffResult> result_;
};
