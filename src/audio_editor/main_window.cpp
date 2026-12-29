#include "main_window.h"

#include "seq_document.h"
#include "seq_list.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMimeData>
#include <QScopeGuard>
#include <QSettings>
#include <QSlider>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabWidget>

namespace audio_editor {

MainWindow::MainWindow() {
    setWindowTitle("LU Audio Editor");
    setAcceptDrops(true);
    resize(1200, 840);

    tabs_ = new QTabWidget;
    tabs_->setTabsClosable(true);
    tabs_->setDocumentMode(true);
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(tabs_, &QTabWidget::currentChanged, this, &MainWindow::tabChanged);
    auto* hello = new QLabel("Open a sound sequence (.seq), an FMOD project (.fev) or a folder of them, or drop it here.");
    hello->setAlignment(Qt::AlignCenter);
    hello->setWordWrap(true);
    pages_ = new QStackedWidget;
    pages_->addWidget(hello);
    pages_->addWidget(tabs_);
    setCentralWidget(pages_);

    list_ = new SeqList(services_.library);
    dock_ = new QDockWidget("Folder");
    dock_->setObjectName("Folder");
    dock_->setWidget(list_);
    addDockWidget(Qt::LeftDockWidgetArea, dock_);
    dock_->hide();
    connect(list_, &SeqList::chosen, this, [this](const QString& p) { openFile(p); });
    connect(list_, &SeqList::newTab, this, [this](const QString& p) { openFile(p, true); });
    connect(list_, &SeqList::playRequested, this, [this](const QString& p) {
        openFile(p);
        if (tabOf(p) == tabs_->currentIndex() && view()) view()->play();
    });
    connect(list_, &SeqList::duplicateRequested, this, [this](const QString& p) {
        openFile(p);
        if (tabOf(p) == tabs_->currentIndex()) duplicate();
    });

    // How loud this program is, for all sounds.
    auto* volume = new QSlider(Qt::Horizontal);
    volume->setRange(0, 100);
    volume->setMaximumWidth(140);
    connect(volume, &QSlider::valueChanged, this, [this](int v) {
        services_.player.setVolume(v / 100.0);
        QSettings().setValue("volume", v);
    });
    volume->setValue(QSettings().value("volume", 80).toInt());
    services_.player.setVolume(volume->value() / 100.0);
    statusBar()->addPermanentWidget(new QLabel("Volume of this program"));
    statusBar()->addPermanentWidget(volume);

    askSave = [this](const QString& title) {
        return QMessageBox::question(this, "LU Audio Editor", "Save the changes to " + title + "?",
                                     QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    };
    askPath = [this](Document& d) {
        QFileDialog dialog(this, "Save as", QString(), d.saveFilter());
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(d.suffix());
        dialog.setDirectory(!d.path().isEmpty()        ? QFileInfo(d.path()).path()
                            : !list_->folder().isEmpty() ? list_->folder()
                                                         : QSettings().value("folder").toString());
        dialog.selectFile(d.path().isEmpty() ? d.title() + "." + d.suffix() : d.title());
        return dialog.exec() == QDialog::Accepted ? dialog.selectedFiles().value(0) : QString();
    };
    showError = [this](const QString& text) { QMessageBox::warning(this, "LU Audio Editor", text); };

    buildMenus();
    const QString sounds = QSettings().value("soundFolder").toString();
    if (!sounds.isEmpty() && QDir(sounds).exists()) setSoundFolder(sounds, true);
    updateTitles();
}

MainWindow::~MainWindow() {
    // The views use services_, which would go before them.
    disconnect(tabs_, nullptr, this, nullptr);
    services_.player.stop();
    delete takeCentralWidget();
}

void MainWindow::buildMenus() {
    auto* file = menuBar()->addMenu("&File");
    file->addAction("&New sequence", QKeySequence::New, this, &MainWindow::newSequence);
    file->addAction("&Open…", QKeySequence::Open, this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, "Open", QSettings().value("folder").toString(), Document::openFilter());
        for (const QString& p : paths) openFile(p, paths.size() > 1);
    });
    file->addAction("Open &folder…", QKeySequence("Ctrl+Shift+O"), this, [this] {
        const QString p = QFileDialog::getExistingDirectory(this, "Open a folder of sound sequences or FMOD projects", QSettings().value("folder").toString());
        if (!p.isEmpty()) openFolder(p);
    });
    file->addSeparator();
    needDocument_ << file->addAction("&Duplicate", QKeySequence("Ctrl+D"), this, &MainWindow::duplicate);
    needDocument_ << file->addAction("&Save", QKeySequence::Save, this, &MainWindow::save);
    needDocument_ << file->addAction("Save &as…", QKeySequence("Ctrl+Shift+S"), this, &MainWindow::saveAs);
    needDocument_ << file->addAction("&Close", QKeySequence::Close, this, [this] { closeTab(tabs_->currentIndex()); });
    file->addSeparator();
    file->addAction("&Quit", QKeySequence::Quit, this, &QWidget::close);

    auto* edit = menuBar()->addMenu("&Edit");
    undo_ = edit->addAction("&Undo", QKeySequence::Undo, this, [this] {
        finishTyping();
        if (view()) view()->document().undoStack().undo();
    });
    redo_ = edit->addAction("&Redo", QKeySequence::Redo, this, [this] {
        finishTyping();
        if (view()) view()->document().undoStack().redo();
    });

    auto* sound = menuBar()->addMenu("&Sound");
    needDocument_ << sound->addAction("&Play", QKeySequence("F5"), this, [this] {
        finishTyping();
        if (view()) view()->play();
    });
    needDocument_ << sound->addAction("&Stop", QKeySequence("Shift+F5"), this, [this] { if (view()) view()->stop(); });
    sound->addSeparator();
    sound->addAction("Sound &folder…", this, [this] {
        const QString p = QFileDialog::getExistingDirectory(this, "Choose the folder with the sounds", services_.library.root());
        if (!p.isEmpty()) setSoundFolder(p, true);
    });
    autoSounds_ = sound->addAction("Find the sound folder by itself", this, [this] {
        soundsByHand_ = false;
        QSettings().remove("soundFolder");
        services_.library.setRoot({});
        updateSounds();
    });
    autoSounds_->setCheckable(true);
    autoSounds_->setChecked(true);
    sound->addAction("Look for &new sounds", this, [this] { setSoundFolder(services_.library.root(), soundsByHand_); });

    sound->addSeparator();
    check_ = sound->addAction("&Check for the game…", this, [this] {
        finishTyping();
        if (view()) view()->check();
    });

    menuBar()->addMenu("&View")->addAction(dock_->toggleViewAction());
    menuBar()->addMenu("&Help")->addAction("&About", this, [this] {
        QMessageBox::about(this, "About LU Audio Editor",
                           "<b>LU Audio Editor " + QApplication::applicationVersion() + "</b><p>Opens, plays and edits LEGO Universe's "
                           "FMOD projects (.fev) with their sound banks (.fsb), and the sound sequences (.seq) used before FMOD.</p><p>Copyright © 2026 the LU-Rebuilt "
                           "contributors. Free software under the GNU Affero General Public License, version 3.</p>"
                           "<p><a href=\"https://github.com/LU-Rebuilt/audio-tools\">github.com/LU-Rebuilt/audio-tools</a></p>");
    });
}

DocumentView* MainWindow::viewAt(int i) const { return static_cast<DocumentView*>(tabs_->widget(i)); }
DocumentView* MainWindow::view() const { return viewAt(tabs_->currentIndex()); }

int MainWindow::tabOf(const QString& path) const {
    const QFileInfo wanted(path);
    for (int i = 0; i < tabs_->count(); ++i) {
        const QString p = viewAt(i)->document().path();
        if (!p.isEmpty() && QFileInfo(p) == wanted) return i;
    }
    return -1;
}

// A number that is still being typed counts only when its field loses the focus, which a
// keyboard shortcut does not do.
void MainWindow::finishTyping() {
    if (QWidget* w = QApplication::focusWidget()) {
        w->clearFocus();
        w->setFocus();
    }
}

void MainWindow::open(const QString& path) {
    if (QFileInfo(path).isDir()) openFolder(path);
    else openFile(path, true);
}

void MainWindow::openFile(const QString& path, bool newTab) {
    finishTyping();
    if (const int i = tabOf(path); i >= 0) {
        tabs_->setCurrentIndex(i);
        return;
    }
    try {
        add(Document::open(QFileInfo(path).absoluteFilePath()), newTab);
        QSettings().setValue("folder", QFileInfo(path).absolutePath());
    } catch (const std::exception& e) {
        showError(QString::fromUtf8(e.what()));
    }
}

void MainWindow::openFolder(const QString& chosen) {
    QString folder;
    // The client's folder, or one on the way down to the files, will do as well.
    for (const char* below : {".", "scripts", "audio/scripts", "res/audio/scripts", "client/res/audio/scripts"})
        if (folder.isEmpty() && SeqList::hasSequences(chosen + "/" + below)) folder = chosen + "/" + below;
    for (const char* below : {"client/res/audio", "res/audio", "audio", "."})
        if (folder.isEmpty() && QDir(chosen + "/" + below).exists() && !SeqList::projectsBelow(chosen + "/" + below).isEmpty())
            folder = chosen + "/" + below;
    if (folder.isEmpty()) {
        showError("There are no .seq or .fev files in this folder.");
        return;
    }
    folder = QDir(folder).absolutePath();
    QSettings().setValue("folder", folder);
    if (!soundsByHand_) setSoundFolder(SoundLibrary::rootFor(folder), false);
    list_->setFolder(folder);
    dock_->setWindowTitle(QDir(folder).dirName());
    if (dock_->isHidden()) {
        dock_->show();
        resizeDocks({dock_}, {520}, Qt::Horizontal);
    }
    if (view()) list_->select(view()->document().path());
}

void MainWindow::newSequence() {
    finishTyping();
    add(SeqDocument::create(), true);
}

void MainWindow::duplicate() {
    finishTyping();
    if (view()) add(view()->document().duplicate(), true);
}

void MainWindow::add(std::unique_ptr<Document> document, bool newTab) {
    // Going through a list would leave a tab for every file; one without changes is used again.
    DocumentView* old = view();
    const bool reuse = !newTab && old && !old->document().modified();
    Document* d = document.get();
    auto* v = DocumentView::create(std::move(document), services_);
    connect(d, &Document::changed, this, &MainWindow::updateTitles);
    // Later: it can come from a field that is just being left.
    connect(v, &DocumentView::failed, this, [this](const QString& text) { showError(text); }, Qt::QueuedConnection);
    const int at = reuse ? tabs_->currentIndex() : tabs_->count();
    if (reuse) {
        old->stop();
        const QSignalBlocker block(tabs_);
        tabs_->removeTab(at);
        shown_ = nullptr;
        old->deleteLater();
    }
    {
        const QSignalBlocker block(tabs_);
        tabs_->insertTab(at, v, QString());
        tabs_->setCurrentIndex(at);
    }
    pages_->setCurrentWidget(tabs_);
    tabChanged();
}

void MainWindow::tabChanged() {
    if (shown_ != view()) {
        for (int i = 0; i < tabs_->count(); ++i)
            if (viewAt(i) != view()) viewAt(i)->stop();
        shown_ = view();
    }
    if (!tabs_->count()) pages_->setCurrentIndex(0);
    updateSounds();
    list_->select(view() ? view()->document().path() : QString());
    updateTitles();
}

void MainWindow::updateTitles() {
    for (int i = 0; i < tabs_->count(); ++i) {
        auto& d = viewAt(i)->document();
        tabs_->setTabText(i, QString(d.title()).replace("&", "&&") + (d.modified() ? " *" : ""));
    }
    auto* v = view();
    for (QAction* a : needDocument_) a->setEnabled(v != nullptr);
    check_->setEnabled(v && v->canCheck());
    auto* stack = v ? &v->document().undoStack() : nullptr;
    undo_->setEnabled(stack && stack->canUndo());
    redo_->setEnabled(stack && stack->canRedo());
    undo_->setText(stack && stack->canUndo() ? "&Undo: " + stack->undoText() : "&Undo");
    redo_->setText(stack && stack->canRedo() ? "&Redo: " + stack->redoText() : "&Redo");
    setWindowTitle(v ? v->document().title() + "[*] - LU Audio Editor" : "LU Audio Editor");
    setWindowModified(v && v->document().modified());
}

void MainWindow::updateSounds() {
    if (soundsByHand_) return;
    QString path = view() ? view()->document().path() : QString();
    if (path.isEmpty()) path = list_->folder();
    if (path.isEmpty()) return;
    const QString root = SoundLibrary::rootFor(path);
    if (root != services_.library.root()) setSoundFolder(root, false);
}

void MainWindow::setSoundFolder(const QString& folder, bool byHand) {
    soundsByHand_ = byHand;
    autoSounds_->setChecked(!byHand);
    if (byHand) QSettings().setValue("soundFolder", folder);
    services_.library.setRoot(folder, byHand);
    // FMOD projects have their sounds in banks: no message that there are none here.
    if (byHand || services_.library.count()) statusBar()->showMessage(QString("%1 sounds in %2").arg(services_.library.count()).arg(QDir(folder).dirName()), 8000);
    list_->markMissing();
    for (int i = 0; i < tabs_->count(); ++i) viewAt(i)->soundsChanged();
}

bool MainWindow::writeTo(DocumentView& v, const QString& path) {
    if (!v.confirmSave(path)) return false;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto cursor = qScopeGuard([] { QApplication::restoreOverrideCursor(); });
    try {
        v.save(path);
    } catch (const std::exception& e) {
        QApplication::changeOverrideCursor(Qt::ArrowCursor);
        showError(QString::fromUtf8(e.what()));
        return false;
    }
    if (QFileInfo(path).absolutePath() == list_->folder()) list_->refresh();
    if (view() == &v) {
        list_->select(path);
        updateSounds();
    }
    return true;
}

bool MainWindow::save() {
    finishTyping();
    if (!view()) return false;
    auto& d = view()->document();
    return d.path().isEmpty() ? saveAs() : writeTo(*view(), d.path());
}

bool MainWindow::saveAs() {
    finishTyping();
    if (!view()) return false;
    const QString path = askPath(view()->document());
    if (path.isEmpty()) return false;
    if (const int i = tabOf(path); i >= 0 && i != tabs_->currentIndex()) {
        showError(QFileInfo(path).fileName() + " is open in another tab. Close it first, or choose another name.");
        return false;
    }
    return writeTo(*view(), QFileInfo(path).absoluteFilePath());
}

bool MainWindow::mayClose(DocumentView* v) {
    if (!v->document().modified()) return true;
    tabs_->setCurrentWidget(v);
    switch (askSave(v->document().title())) {
    case QMessageBox::Save: return save();
    case QMessageBox::Discard: return true;
    default: return false;
    }
}

bool MainWindow::closeTab(int index) {
    finishTyping();
    DocumentView* v = viewAt(index);
    if (!v || !mayClose(v)) return false;
    v->stop();
    if (shown_ == v) shown_ = nullptr;
    tabs_->removeTab(tabs_->indexOf(v));
    v->deleteLater();
    return true;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    finishTyping();
    for (int i = 0; i < tabs_->count(); ++i)
        if (!mayClose(viewAt(i))) {
            event->ignore();
            return;
        }
    services_.player.stop();
    event->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    for (const QUrl& url : event->mimeData()->urls())
        if (url.isLocalFile()) open(url.toLocalFile());
}

} // namespace audio_editor
