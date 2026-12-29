#pragma once
// Menus, the list of a folder, and one tab for each open document.

#include "document_view.h"

#include <QMainWindow>
#include <QMessageBox>

#include <functional>

class QDockWidget;
class QStackedWidget;
class QTabWidget;

namespace audio_editor {

class SeqList;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

    // A file or a folder.
    void open(const QString& path);
    void openFile(const QString& path, bool newTab = false);
    void openFolder(const QString& folder);
    void newSequence();
    void duplicate();
    bool save();
    bool saveAs();
    bool closeTab(int index);

    DocumentView* view() const;
    QTabWidget* tabs() const { return tabs_; }
    SeqList* list() const { return list_; }
    Services& services() { return services_; }

    // The questions, so that tests can answer them.
    std::function<QMessageBox::StandardButton(const QString& title)> askSave;
    std::function<QString(Document&)> askPath;
    std::function<void(const QString&)> showError;

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void buildMenus();
    void add(std::unique_ptr<Document> document, bool newTab);
    bool writeTo(DocumentView& v, const QString& path);
    bool mayClose(DocumentView* v);
    int tabOf(const QString& path) const;
    void tabChanged();
    void updateTitles();
    void updateSounds();
    void setSoundFolder(const QString& folder, bool byHand);
    static void finishTyping();
    DocumentView* viewAt(int i) const;

    Services services_;
    QTabWidget* tabs_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    SeqList* list_ = nullptr;
    QDockWidget* dock_ = nullptr;
    QWidget* shown_ = nullptr;
    bool soundsByHand_ = false;
    QList<QAction*> needDocument_;
    QAction* undo_ = nullptr;
    QAction* check_ = nullptr;
    QAction* redo_ = nullptr;
    QAction* autoSounds_ = nullptr;
};

} // namespace audio_editor
