#include "seq_list.h"

#include "seq_document.h"

#include <QCheckBox>
#include <QDir>
#include <QDirIterator>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace audio_editor {

namespace {
constexpr int kPath = Qt::UserRole, kSound = Qt::UserRole + 1, kSeconds = Qt::UserRole + 2, kMissing = Qt::UserRole + 3;

class Item : public QTreeWidgetItem {
    bool operator<(const QTreeWidgetItem& o) const override {
        const int c = treeWidget() ? treeWidget()->sortColumn() : 0;
        if (c == SeqList::Length) return data(c, kSeconds).toDouble() < o.data(c, kSeconds).toDouble();
        return text(c).compare(o.text(c), Qt::CaseInsensitive) < 0;
    }
};
}

SeqList::SeqList(const SoundLibrary& library) : library_(library) {
    search_ = new QLineEdit;
    search_->setObjectName("Search");
    search_->setPlaceholderText("Search");
    search_->setClearButtonEnabled(true);
    onlyMissing_ = new QCheckBox("Missing sounds only");
    onlyMissing_->setObjectName("Missing sounds only");
    tree_ = new QTreeWidget;
    tree_->setHeaderLabels({"File", "Sound", "Kind", "Length", "Loop"});
    tree_->setRootIsDecorated(false);
    tree_->setUniformRowHeights(true);
    tree_->setAlternatingRowColors(true);
    tree_->setSortingEnabled(true);
    tree_->sortByColumn(File, Qt::AscendingOrder);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    count_ = new QLabel;
    count_->setObjectName("Count");
    auto* column = new QVBoxLayout(this);
    column->addWidget(search_);
    column->addWidget(onlyMissing_);
    column->addWidget(tree_);
    column->addWidget(count_);
    connect(search_, &QLineEdit::textChanged, this, &SeqList::filter);
    connect(onlyMissing_, &QCheckBox::toggled, this, &SeqList::filter);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (item && !item->isDisabled()) emit chosen(item->data(File, kPath).toString());
    });
    connect(tree_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        if (!item->isDisabled() && !projects_) emit playRequested(item->data(File, kPath).toString());
    });
    connect(tree_, &QWidget::customContextMenuRequested, this, &SeqList::menu);
}

void SeqList::setFolder(const QString& folder) {
    folder_ = folder;
    projects_ = !hasSequences(folder);
    onlyMissing_->setChecked(false);
    onlyMissing_->setHidden(projects_);
    for (int c = Sound; c <= Loop; ++c) tree_->setColumnHidden(c, projects_);
    search_->clear();
    refresh();
    for (int c = File; c <= Loop; ++c) tree_->resizeColumnToContents(c);
    tree_->setColumnWidth(File, std::min(tree_->columnWidth(File), projects_ ? 400 : 165));
    tree_->setColumnWidth(Sound, std::min(tree_->columnWidth(Sound), 150));
}

bool SeqList::hasSequences(const QString& folder) { return !QDir(folder).entryList({"*.seq"}, QDir::Files).isEmpty(); }

QStringList SeqList::projectsBelow(const QString& folder) {
    QStringList found;
    QDirIterator it(folder, {"*.fev"}, QDir::Files, QDirIterator::Subdirectories);
    // Not the copies that saving makes.
    while (it.hasNext())
        if (const QString f = it.next(); !f.contains(".before-edits.", Qt::CaseInsensitive)) found << f;
    return found;
}

void SeqList::refreshProjects() {
    for (const QString& path : projectsBelow(folder_)) {
        auto* item = new Item;
        item->setText(File, QDir(folder_).relativeFilePath(path));
        item->setToolTip(File, item->text(File));
        item->setData(File, kPath, QFileInfo(path).absoluteFilePath());
        tree_->addTopLevelItem(item);
    }
}

void SeqList::refresh() {
    const QString current = tree_->currentItem() ? tree_->currentItem()->data(File, kPath).toString() : QString();
    const QSignalBlocker block(tree_);
    tree_->setSortingEnabled(false);
    tree_->clear();
    if (projects_) refreshProjects();
    for (const QFileInfo& info : QDir(folder_).entryInfoList({"*.seq"}, QDir::Files)) {
        auto* item = new Item;
        item->setText(File, info.fileName());
        item->setData(File, kPath, info.absoluteFilePath());
        item->setToolTip(File, info.fileName());
        try {
            const auto doc = SeqDocument::open(info.absoluteFilePath());
            const auto& f = doc->file();
            const QString sound = f.sounds.empty() ? QString() : QString::fromStdString(f.sounds.front().name());
            item->setData(Sound, kSound, sound);
            item->setText(Kind, kindName(f.kind));
            item->setText(Length, QString("%1 s").arg(double(f.length), 0, 'f', 2));
            item->setData(Length, kSeconds, double(f.length));
            item->setTextAlignment(Length, Qt::AlignRight | Qt::AlignVCenter);
            item->setText(Loop, f.loop ? "Loop" : QString());
        } catch (const std::exception& e) {
            item->setDisabled(true);
            item->setText(Sound, "Not a sound sequence");
            item->setToolTip(Sound, QString::fromUtf8(e.what()));
        }
        tree_->addTopLevelItem(item);
    }
    tree_->setSortingEnabled(true);
    markMissing();
    select(current);
}

void SeqList::markMissing() {
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        auto* item = tree_->topLevelItem(i);
        if (item->isDisabled() || projects_) continue;
        const QString sound = item->data(Sound, kSound).toString();
        const bool missing = !sound.isEmpty() && library_.file(sound).isEmpty();
        item->setData(Sound, kMissing, missing);
        item->setText(Sound, sound.isEmpty() ? "(none)" : missing ? "Missing: " + sound : sound);
        item->setToolTip(Sound, missing ? "No sound of this name in the sound folder" : QString());
        QFont font = tree_->font();
        font.setItalic(missing);
        item->setFont(Sound, font);
    }
    filter();
}

void SeqList::filter() {
    const QString text = search_->text().trimmed();
    int shown = 0, missing = 0, files = 0;
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        auto* item = tree_->topLevelItem(i);
        const bool isMissing = item->data(Sound, kMissing).toBool();
        bool match = text.isEmpty();
        for (int c = File; c <= Loop && !match; ++c) match = item->text(c).contains(text, Qt::CaseInsensitive);
        match = match && (isMissing || !onlyMissing_->isChecked());
        item->setHidden(!match);
        shown += match;
        missing += isMissing;
        ++files;
    }
    if (projects_) count_->setText(QString("%1 of %2 projects").arg(shown).arg(files));
    else count_->setText(QString("%1 of %2 files, %3 with a missing sound").arg(shown).arg(files).arg(missing));
}

void SeqList::select(const QString& path) {
    const QSignalBlocker block(tree_);
    for (int i = 0; i < tree_->topLevelItemCount(); ++i)
        if (tree_->topLevelItem(i)->data(File, kPath).toString() == path) {
            tree_->setCurrentItem(tree_->topLevelItem(i));
            return;
        }
    tree_->setCurrentItem(nullptr);
}

void SeqList::menu(const QPoint& at) {
    auto* item = tree_->itemAt(at);
    if (!item || item->isDisabled()) return;
    const QString path = item->data(File, kPath).toString();
    QMenu menu;
    if (!projects_) menu.addAction("Play", this, [&] { emit playRequested(path); });
    menu.addAction("Open in a new tab", this, [&] { emit newTab(path); });
    if (!projects_) menu.addAction("Duplicate", this, [&] { emit duplicateRequested(path); });
    menu.exec(tree_->viewport()->mapToGlobal(at));
}

} // namespace audio_editor
