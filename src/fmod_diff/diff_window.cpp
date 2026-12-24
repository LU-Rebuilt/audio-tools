#include "diff_window.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QTreeWidget>

#include <map>

using lu::assets::FmodChange;

namespace {

constexpr int kOpenByDefault = Qt::UserRole;

std::filesystem::path to_path(const QString& s) { return std::filesystem::path(s.toStdU16String()); }

bool dark(const QWidget* w) { return w->palette().color(QPalette::Base).lightness() < 128; }

}  // namespace

DiffWindow::DiffWindow(QWidget* parent) : QMainWindow(parent) {
    setAcceptDrops(true);
    resize(1000, 700);

    auto* body = new QWidget;
    auto* grid = new QGridLayout(body);
    auto file_row = [&](int row, const QString& name, QLineEdit*& edit) {
        edit = new QLineEdit;
        edit->setPlaceholderText(tr("Drop a .fev or .fdp file here, or choose one"));
        edit->setAcceptDrops(false);  // the window takes drops
        auto* label = new QLabel(name);
        label->setBuddy(edit);
        auto* choose = new QPushButton(tr("Choose..."));
        choose->setAccessibleName(tr("Choose the file for %1").arg(name));
        grid->addWidget(label, row, 0);
        grid->addWidget(edit, row, 1);
        grid->addWidget(choose, row, 2);
        connect(choose, &QPushButton::clicked, this, [this, edit] { browse(edit); });
        connect(edit, &QLineEdit::editingFinished, this, &DiffWindow::compare);
    };
    file_row(0, tr("Before"), before_);
    file_row(1, tr("After"), after_);
    auto* swap = new QPushButton(tr("Swap"));
    grid->addWidget(swap, 0, 3, 2, 1);
    connect(swap, &QPushButton::clicked, this, [this] {
        const QString b = before_->text();
        before_->setText(after_->text());
        after_->setText(b);
        compare();
    });

    summary_ = new QLabel;
    QFont big = summary_->font();
    big.setPointSizeF(big.pointSizeF() * 1.2);
    summary_->setFont(big);
    warnings_ = new QLabel;
    for (QLabel* l : {summary_, warnings_}) {
        l->setWordWrap(true);
        l->setTextFormat(Qt::PlainText);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    warnings_->setStyleSheet("QLabel{background:#fff4d9;color:#5f4000;border-radius:6px;padding:8px;}");
    grid->addWidget(summary_, 2, 0, 1, 4);
    grid->addWidget(warnings_, 3, 0, 1, 4);

    find_ = new QLineEdit;
    find_->setPlaceholderText(tr("Find an event, segment or setting"));
    find_->setClearButtonEnabled(true);
    auto* open = new QPushButton(tr("Open all"));
    auto* close = new QPushButton(tr("Close all"));
    grid->addWidget(find_, 4, 0, 1, 2);
    grid->addWidget(open, 4, 2);
    grid->addWidget(close, 4, 3);
    connect(find_, &QLineEdit::textChanged, this, &DiffWindow::filter);
    connect(open, &QPushButton::clicked, this, [this] { openAll(true); });
    connect(close, &QPushButton::clicked, this, [this] { openAll(false); });

    tree_ = new QTreeWidget;
    tree_->setHeaderLabels({tr("What"), tr("Before"), tr("After")});
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setUniformRowHeights(true);
    tree_->header()->setStretchLastSection(true);
    tree_->setColumnWidth(0, 480);
    tree_->setColumnWidth(1, 230);
    grid->addWidget(tree_, 5, 0, 1, 4);
    grid->setRowStretch(5, 1);
    grid->setColumnStretch(1, 1);
    setCentralWidget(body);

    auto* file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("Choose &before..."), QKeySequence::Open, this, [this] { browse(before_); });
    file->addAction(tr("Choose &after..."), QKeySequence(tr("Ctrl+Shift+O")), this, [this] { browse(after_); });
    file->addAction(tr("&Compare again"), QKeySequence::Refresh, this, &DiffWindow::compare);
    file->addAction(tr("&Save as web page..."), QKeySequence::Save, this, &DiffWindow::savePage);
    file->addSeparator();
    file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);
    auto* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(tr("&Copy selected rows"), QKeySequence(tr("Ctrl+Shift+C")), this, &DiffWindow::copyRows);
    edit->addAction(tr("&Find"), QKeySequence::Find, this, [this] { find_->setFocus(); find_->selectAll(); });

    // Compare again when a file is rebuilt or saved.
    reload_.setSingleShot(true);
    reload_.setInterval(500);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, [this] { reload_.start(); });
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] {
        if (QFileInfo::exists(before_->text()) || QFileInfo::exists(after_->text())) reload_.start();
    });
    connect(&reload_, &QTimer::timeout, this, &DiffWindow::compare);

    compare();
}

void DiffWindow::openFiles(const QStringList& paths) {
    if (paths.isEmpty()) return;
    if (paths.size() >= 2) {
        QFileInfo a(paths[0]), b(paths[1]);
        const bool swap = b.lastModified() < a.lastModified();
        before_->setText(QDir::toNativeSeparators((swap ? b : a).absoluteFilePath()));
        after_->setText(QDir::toNativeSeparators((swap ? a : b).absoluteFilePath()));
    } else {
        (before_->text().isEmpty() ? before_ : after_)
            ->setText(QDir::toNativeSeparators(QFileInfo(paths[0]).absoluteFilePath()));
    }
    compare();
}

void DiffWindow::browse(QLineEdit* into) {
    QSettings settings;
    const QString start = into->text().isEmpty() ? settings.value("folder").toString() : into->text();
    const QString path = QFileDialog::getOpenFileName(this, tr("Choose a file"), start,
                                                      tr("FMOD files (*.fev *.fdp);;All files (*)"));
    if (path.isEmpty()) return;
    settings.setValue("folder", QFileInfo(path).absolutePath());
    into->setText(QDir::toNativeSeparators(path));
    compare();
}

void DiffWindow::compare() {
    result_.reset();
    if (const auto old = watcher_.files() + watcher_.directories(); !old.isEmpty()) watcher_.removePaths(old);
    QString message;
    if (before_->text().isEmpty() || after_->text().isEmpty()) {
        message = tr("Choose two .fev files, or two .fdp projects, to see what changed. "
                     "You can also drop both onto this window.");
    } else {
        QStringList watched;
        for (const auto* edit : {before_, after_}) {
            watched << edit->text();
            // A file that is deleted and written again later is only seen through its folder.
            if (!QFileInfo::exists(edit->text())) watched << QFileInfo(edit->text()).absolutePath();
        }
        watched.removeDuplicates();
        watcher_.addPaths(watched);
        try {
            result_ = std::make_unique<DiffResult>(diff_files(to_path(before_->text()), to_path(after_->text())));
            message = QString::fromStdString(result_->summary);
        } catch (const std::exception& e) {
            message = tr("Can't compare these files: %1").arg(QString::fromStdString(e.what()));
        }
    }
    summary_->setText(message);
    QStringList warnings;
    if (result_)
        for (const auto& w : result_->warnings) warnings << QString::fromStdString(w);
    warnings_->setText(warnings.join("\n\n"));
    warnings_->setVisible(!warnings.isEmpty());
    fill();
}

void DiffWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && result_) fill();  // the colors of the rows depend on it
}

void DiffWindow::fill() {
    tree_->setUpdatesEnabled(false);
    tree_->clear();
    const QColor red = dark(this) ? QColor("#ff9d8c") : QColor("#a8321f");
    const QColor green = dark(this) ? QColor("#86d9a4") : QColor("#1c6b3c");
    const QColor dim = palette().color(QPalette::Disabled, QPalette::Text);

    auto text = [](const std::string& s) { return QString::fromStdString(s); };
    auto values = [&](QTreeWidgetItem* row, const FmodChange& c) {
        auto set = [&](int column, bool there, const std::string& value, const QColor& color) {
            const QString shown = !there ? tr("not there") : c.field.empty() ? tr("there") : text(value);
            row->setText(column, shown);
            row->setToolTip(column, shown);
            row->setForeground(column, there ? color : dim);
        };
        if (c.type == FmodChange::Type::Reordered) {
            row->setText(1, tr("changed"));
            return;
        }
        set(1, c.type != FmodChange::Type::Added, c.before, red);
        set(2, c.type != FmodChange::Type::Removed, c.after, green);
    };
    auto heading = [&](QTreeWidgetItem* item, const QString& name) {
        item->setText(0, name);
        item->setToolTip(0, name);
        QFont f = tree_->font();
        f.setBold(true);
        item->setFont(0, f);
    };
    auto object_name = [&](const FmodChange& c) { return c.object.empty() ? tr("project") : text(c.object); };

    if (result_) {
        std::vector<const FmodChange*> real, rounding, editor, filled_in;
        for (const auto& c : result_->changes)
            (c.filled_in ? filled_in : c.editor_only ? editor : c.rounding ? rounding : real).push_back(&c);

        // One entry for each object, with its settings under it.
        auto by_object = [&](QTreeWidgetItem* parent, const std::vector<const FmodChange*>& list, bool open) {
            for (size_t i = 0; i < list.size();) {
                auto* item = new QTreeWidgetItem(parent);
                heading(item, object_name(*list[i]));
                item->setData(0, kOpenByDefault, open);
                const std::string& object = list[i]->object;
                for (; i < list.size() && list[i]->object == object; ++i) {
                    if (list[i]->field.empty()) {  // the object itself was added or removed
                        values(item, *list[i]);
                        continue;
                    }
                    auto* row = new QTreeWidgetItem(item);
                    row->setText(0, text(list[i]->field));
                    values(row, *list[i]);
                }
            }
        };
        by_object(tree_->invisibleRootItem(), real, true);
        if (!rounding.empty()) {
            auto* g = new QTreeWidgetItem(tree_);
            heading(g, tr("Rounding only (%1)").arg(rounding.size()));
            g->setToolTip(0, tr(kAboutRounding));
            by_object(g, rounding, true);
        }
        if (!editor.empty()) {
            auto* g = new QTreeWidgetItem(tree_);
            heading(g, tr("Editor-only changes (%1)").arg(editor.size()));
            g->setToolTip(0, tr("Names, notes, positions and settings Designer keeps for itself. "
                                "They do not reach the .fev."));
            by_object(g, editor, true);
        }
        if (!filled_in.empty()) {
            auto* g = new QTreeWidgetItem(tree_);
            heading(g, tr("Settings only one Designer version has (%1)").arg(filled_in.size()));
            g->setToolTip(0, tr("Only one of the two files has these settings at all, "
                                "and most objects have the same value."));
            std::map<QString, QTreeWidgetItem*> settings;
            for (const auto* c : filled_in) {
                auto*& s = settings[text(c->kind) + ": " + text(c->field)];
                if (!s) {
                    s = new QTreeWidgetItem(g);
                    heading(s, text(c->kind) + ": " + text(c->field));
                    values(s, *c);
                }
                auto* row = new QTreeWidgetItem(s);
                row->setText(0, object_name(*c));
                row->setToolTip(0, object_name(*c));
                values(row, *c);
            }
        }
    }
    tree_->setUpdatesEnabled(true);
    filter();
}

void DiffWindow::filter() {
    const QString want = find_->text().trimmed();
    // Shows what matches, with what it is in and what is in it.
    auto visit = [&](auto&& self, QTreeWidgetItem* item, bool inside) -> bool {
        bool hit = inside || want.isEmpty();
        for (int c = 0; c < 3 && !hit; ++c) hit = item->text(c).contains(want, Qt::CaseInsensitive);
        bool any = hit;
        for (int i = 0; i < item->childCount(); ++i) any = self(self, item->child(i), hit) || any;
        item->setHidden(!any);
        item->setExpanded(want.isEmpty() ? item->data(0, kOpenByDefault).toBool() : any && !hit);
        return any;
    };
    tree_->setUpdatesEnabled(false);
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) visit(visit, tree_->topLevelItem(i), false);
    tree_->setUpdatesEnabled(true);
}

void DiffWindow::openAll(bool open) {
    if (open) tree_->expandAll();
    else tree_->collapseAll();
}

void DiffWindow::copyRows() {
    QStringList lines;
    for (QTreeWidgetItemIterator it(tree_, QTreeWidgetItemIterator::Selected); *it; ++it) {
        QString where;
        for (auto* p = (*it)->parent(); p; p = p->parent()) where.prepend(p->text(0) + " / ");
        lines << where + (*it)->text(0) + "\t" + (*it)->text(1) + "\t" + (*it)->text(2);
    }
    if (!lines.isEmpty()) QApplication::clipboard()->setText(lines.join("\n"));
}

void DiffWindow::savePage() {
    if (!result_) return;
    const QString path = QFileDialog::getSaveFileName(this, tr("Save as web page"),
                                                      QFileInfo(after_->text()).completeBaseName() + " changes.html",
                                                      tr("Web page (*.html)"));
    if (path.isEmpty()) return;
    QSaveFile f(path);
    const std::string page = diff_page(*result_);
    if (!f.open(QIODevice::WriteOnly) || f.write(page.data(), static_cast<qint64>(page.size())) < 0 || !f.commit())
        QMessageBox::warning(this, tr("Not saved"), tr("Can't write %1: %2").arg(path, f.errorString()));
}

void DiffWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void DiffWindow::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls())
        if (url.isLocalFile()) paths << url.toLocalFile();
    if (paths.isEmpty()) return;
    event->acceptProposedAction();
    openFiles(paths);
}
