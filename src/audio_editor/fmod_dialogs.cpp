#include "fmod_dialogs.h"

#include "fmod_changes.h"
#include "fmod_properties.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace audio_editor {

namespace {

QLabel* line(const QString& text) {
    auto* l = new QLabel(text);
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    return l;
}

QString megabytes(uint64_t bytes) { return QString::number(double(bytes) / 1e6, 'f', bytes < 10000000 ? 2 : 0) + " MB"; }

QTreeWidgetItem* group(QTreeWidget* tree, const QString& title, bool open = true) {
    auto* item = new QTreeWidgetItem(tree, {title});
    item->setFirstColumnSpanned(true);
    item->setExpanded(open);
    QFont bold = item->font(0);
    bold.setBold(true);
    item->setFont(0, bold);
    return item;
}

} // namespace

bool askSwap(QWidget* parent, const SoundSwap& s) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Replace sound");
    dialog.setObjectName("Replace sound");
    auto* column = new QVBoxLayout(&dialog);
    column->addWidget(line(QString("%1 gets the sound of %2. Its name and all other settings stay.").arg(s.name, s.file)));
    auto* tree = new QTreeWidget;
    tree->setHeaderHidden(true);
    tree->setWordWrap(true);
    auto list = [&](const QString& title, const QStringList& lines, bool open = true) {
        if (lines.isEmpty()) return;
        auto* g = group(tree, title, open);
        for (const QString& l : lines) (new QTreeWidgetItem(g, {l}))->setToolTip(0, l);
        g->setExpanded(open);
    };
    list("Differs from the sound before", s.differences.isEmpty() ? QStringList{"nothing but the sound itself"} : s.differences);
    list("Notes", s.notes);
    list(QString("Used by (%1)").arg(s.users.size()), s.users.isEmpty() ? QStringList{"nothing in this project"} : s.users);
    column->addWidget(tree, 1);
    if (s.wholeBank)
        column->addWidget(line(QString("This file becomes 16-bit PCM, and the game's FMOD cannot play PCM and MPEG in one bank. So all sounds of the bank %1 have to "
                                       "be stored as 16-bit PCM: they sound the same, but the bank grows from %2 to %3. An .mp3 or .mp2 file with a constant "
                                       "bitrate goes in without that.")
                                   .arg(QString::fromStdString(s.bank), megabytes(s.bankBefore), megabytes(s.bankAfter))));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* yes = buttons->addButton(s.wholeBank ? "Store the whole bank as PCM" : "Replace", QDialogButtonBox::AcceptRole);
    if (!s.wholeBank) yes->setDefault(true);
    else buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    column->addWidget(buttons);
    dialog.resize(640, 420);
    return dialog.exec() == QDialog::Accepted;
}

bool askCheck(QWidget* parent, const GameCheck& c, bool saving) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Check for the game");
    dialog.setObjectName("Check for the game");
    auto* column = new QVBoxLayout(&dialog);
    const bool silence = std::any_of(c.problems.begin(), c.problems.end(), [](const GameProblem& p) { return p.silence; });
    auto* result = line(c.problems.isEmpty() ? "Nothing found that the game would trip over."
                        : silence            ? "With this the game has no sound at all, not only in these events."
                                             : "The game can have trouble with this.");
    result->setObjectName("Result");
    column->addWidget(result);
    if (!c.problems.isEmpty()) {
        auto* tree = new QTreeWidget;
        tree->setObjectName("Problems");
        tree->setHeaderHidden(true);
        tree->setWordWrap(true);
        for (const auto& p : c.problems) {
            auto* g = group(tree, QString("%1 (%2)").arg(p.text).arg(p.where.size()));
            for (const QString& w : p.where) (new QTreeWidgetItem(g, {w}))->setToolTip(0, w);
            g->setToolTip(0, p.text);
            g->setExpanded(p.where.size() <= 20);
        }
        column->addWidget(tree, 1);
    }
    column->addWidget(line(QString("Looked at: %1 events%2.").arg(c.events).arg(c.beside ? QString(", and the GUIDs in %1 other .fev files around it").arg(c.beside) : QString())));
    if (!saving)
        column->addWidget(line("The game loads a fixed list of .fev files. One with a new name is never loaded, and without one of the list there is no sound at all. "
                               "It knows events by their GUID: a new one is heard once something in the game names its GUID."));
    auto* buttons = new QDialogButtonBox(saving ? QDialogButtonBox::Cancel : QDialogButtonBox::Close);
    if (saving) buttons->addButton("Save anyway", QDialogButtonBox::AcceptRole)->setAutoDefault(false);
    auto* no = buttons->button(saving ? QDialogButtonBox::Cancel : QDialogButtonBox::Close);
    no->setDefault(true);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    column->addWidget(buttons);
    no->setFocus();
    dialog.resize(640, c.problems.isEmpty() ? 0 : 420);
    return dialog.exec() == QDialog::Accepted;
}

bool askReview(QWidget* parent, FmodDocument& doc, const QString& to, bool& allBanks) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Save " + QFileInfo(to).fileName());
    dialog.setObjectName("Save project");
    auto* column = new QVBoxLayout(&dialog);
    auto* tree = new QTreeWidget;
    tree->setObjectName("Changes");
    tree->setHeaderLabels({"What", "Setting", "Before", "After"});
    tree->setAlternatingRowColors(true);

    auto* files = group(tree, "Files");
    auto* overwrites = line({});
    overwrites->setObjectName("Overwrites");
    auto* save = new QPushButton;
    auto fillFiles = [&] {
        qDeleteAll(files->takeChildren());
        bool over = false, copies = false;
        for (const auto& f : doc.filesToSave(to, allBanks)) {
            const bool changed = f.bank.empty() || doc.banks().isChanged(f.bank);
            new QTreeWidgetItem(files, {QFileInfo(f.to).fileName(), f.exists ? "overwritten" : changed ? "new" : "copied",
                                        f.backup.isEmpty() ? QString() : "kept as " + QFileInfo(f.backup).fileName()});
            over |= f.exists;
            copies |= !f.backup.isEmpty();
        }
        const bool game = over && inGameFolder(to);
        QString text;
        if (game) text = "These files are in a game folder. ";
        if (copies) text += "The files as they are now are kept beside the new ones.";
        else if (over) text += "There is a copy from before the first change already; the files as they are now are not kept.";
        // The game's list has names, not whatever is there.
        if (doc.path().isEmpty() || QFileInfo(to).fileName().compare(QFileInfo(doc.path()).fileName(), Qt::CaseInsensitive))
            text += QString(text.isEmpty() ? "" : " ") + "The game loads a fixed list of .fev files, and none with another name. Put new events into one that it has.";
        overwrites->setText(text);
        overwrites->setVisible(!text.isEmpty());
        save->setText(game ? "Overwrite the game's files" : "Save");
        save->setDefault(!game);
        save->setAutoDefault(!game);
        files->setExpanded(true);
    };

    const ProjectChanges changes = doc.projectChanged() ? projectChanges(doc.savedProject(), doc.fev()) : ProjectChanges{};
    QList<ShownChange> main, minor;
    for (const auto& c : changes.settings) (c.minor ? minor : main).append(c);
    for (const auto type : {ObjectChange::Created, ObjectChange::Deleted, ObjectChange::Renamed, ObjectChange::Moved}) {
        QTreeWidgetItem* g = nullptr;
        int count = 0;
        auto add = [&](const QStringList& columns) {
            if (!g) g = group(tree, {});
            auto* item = new QTreeWidgetItem(g, columns);
            for (int i = 0; i < 4; ++i) item->setToolTip(i, item->text(i));
            ++count;
        };
        for (const auto& c : changes.objects)
            if (c.type == type) add({c.object, c.kind, c.before, c.after});
        // The sounds in the banks belong to them.
        for (const auto& b : doc.fev().banks) {
            if (type == ObjectChange::Created)
                for (const uint32_t i : doc.banks().added(b.name)) {
                    const auto h = doc.banks().current(b.name, i).header;
                    add({QString::fromStdString(b.name + " / " + h.name), "sound in a bank", {}, describeSample(h)});
                }
            if (type == ObjectChange::Deleted)
                for (const auto& s : doc.banks().removed(b.name)) add({QString::fromStdString(b.name + " / " + s.header.name), "sound in a bank", describeSample(s.header), {}});
        }
        if (!g) continue;
        const QString word = wordFor(type);
        g->setText(0, QString("%1 (%2)").arg(word.left(1).toUpper() + word.mid(1)).arg(count));
        g->setExpanded(true);
    }
    auto list = [&](const QString& title, const QList<ShownChange>& changes, bool open) {
        if (changes.isEmpty()) return;
        auto* g = group(tree, QString("%1 (%2)").arg(title).arg(changes.size()), open);
        for (const auto& c : changes) {
            auto* item = new QTreeWidgetItem(g, {c.object, c.setting, c.before, c.after});
            for (int i = 0; i < 4; ++i) item->setToolTip(i, item->text(i));
        }
        g->setExpanded(open);
    };
    list("Settings", main, true);
    auto sounds = [&](const QString& title, bool reencoded) {
        QTreeWidgetItem* g = nullptr;
        int count = 0;
        for (const auto& s : doc.sampleChanges()) {
            if (s.reencoded != reencoded) continue;
            if (!g) g = group(tree, {});
            g->setText(0, title.arg(++count));
            auto* item = new QTreeWidgetItem(g, {QString::fromStdString(s.bank) + " / " + QString::fromStdString(s.before.name), "Sound",
                                                 describeSample(s.before), describeSample(s.after)});
            for (int i = 0; i < 4; ++i) item->setToolTip(i, item->text(i));
        }
        if (g) g->setExpanded(!reencoded);
    };
    sounds("Sounds (%1)", false);
    sounds("Minor: the same sounds, stored as PCM like the new one (%1)", true);
    list("Minor: the same changes as the file stores them", minor, false);
    // What follows from new names and places is in here, line by line.
    if (!changes.objects.isEmpty()) list("Minor: everything that differs between the two files", shownChanges(doc.changes()), false);
    column->addWidget(tree, 1);

    auto* all = new QCheckBox("Copy the banks that did not change into the folder too");
    all->setObjectName("All banks");
    bool elsewhere = false;
    for (const auto& b : doc.fev().banks) {
        const QString file = doc.banks().file(b.name);
        elsewhere |= !file.isEmpty() && QFileInfo(file).absolutePath() != QFileInfo(to).absolutePath();
    }
    all->setVisible(elsewhere);
    all->setChecked(allBanks);
    QObject::connect(all, &QCheckBox::toggled, &dialog, [&](bool on) { allBanks = on; fillFiles(); });
    column->addWidget(all);
    column->addWidget(overwrites);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    buttons->addButton(save, QDialogButtonBox::AcceptRole);
    fillFiles();
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    column->addWidget(buttons);
    dialog.resize(960, 540);
    tree->setColumnWidth(0, 340);
    tree->setColumnWidth(1, 150);
    tree->setColumnWidth(2, 230);
    // Return saves, except over a game's files.
    (inGameFolder(to) ? buttons->button(QDialogButtonBox::Cancel) : save)->setFocus();
    return dialog.exec() == QDialog::Accepted;
}

} // namespace audio_editor
