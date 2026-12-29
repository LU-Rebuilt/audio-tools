#include "fmod_view.h"

#include "fmod_dialogs.h"
#include "music_map.h"
#include "music_objects.h"
#include "music_player.h"

#include "fmod/fdp/fdp_music_edit.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTreeWidget>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <random>

namespace audio_editor {

using namespace lu::assets;

namespace {

// Of a property's value that can be changed.
constexpr int kSetting = Qt::UserRole, kStored = Qt::UserRole + 1, kSeveral = Qt::UserRole + 20;
constexpr const char* kRaw = "As stored in the file";
constexpr int kSteps = 1000;

QString fileName(const std::string& path) {
    const QString p = QString::fromStdString(path);
    return p.mid(std::max(p.lastIndexOf('/'), p.lastIndexOf('\\')) + 1);
}

QString seconds(double s) { return QString::number(s, 'f', 2) + " s"; }

QString list(const QString& title, const QStringList& lines) {
    if (lines.isEmpty()) return {};
    QString text = "<b>" + title + "</b><ul style=\"margin-top:0; margin-bottom:6px\">";
    for (const QString& l : lines) text += "<li>" + l.toHtmlEscaped() + "</li>";
    return text + "</ul>";
}

// Editors for the values of the properties, by their setting.
class ValueEditor : public QStyledItemDelegate {
public:
    using Commit = std::function<void(const QModelIndex&, double)>;
    ValueEditor(QObject* parent, Commit commit) : QStyledItemDelegate(parent), commit_(std::move(commit)) {}

    static const Setting* setting(const QModelIndex& i) { return static_cast<const Setting*>(i.data(kSetting).value<const void*>()); }

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override {
        const Setting* s = index.column() == 1 ? setting(index) : nullptr;
        if (!s) return nullptr;
        const double stored = index.data(kStored).toDouble();
        if (s->unit == Unit::Choice) {
            auto* box = new QComboBox(parent);
            int now = -1;
            for (const auto& c : s->choices) {
                if (c.second == stored || (now < 0 && c.first == index.data().toString())) now = box->count();
                box->addItem(c.first, c.second);
            }
            // A value without a name stays as long as nothing else is chosen.
            if (now < 0) { box->insertItem(0, index.data().toString(), stored); now = 0; }
            box->setCurrentIndex(now);
            box->setProperty("before", now);
            auto* self = const_cast<ValueEditor*>(this);
            connect(box, &QComboBox::activated, self, [self, box] {
                box->setProperty("touched", true);
                emit self->commitData(box);
                emit self->closeEditor(box);
            });
            return box;
        }
        auto* box = new QDoubleSpinBox(parent);
        const double shown = s->shown(stored);
        // Beyond the range only when the file is.
        double lowest = s->lowest, highest = s->highest;
        if (std::isfinite(shown)) {
            lowest = std::min(lowest, std::floor(shown));
            highest = std::max(highest, std::ceil(shown));
        }
        box->setDecimals(s->whole ? 0 : 4);
        if (s->canBeSilent()) {
            lowest = std::min(lowest, s->lowest) - 1;
            box->setSpecialValueText("silent");
        }
        box->setRange(lowest, highest);
        box->setSingleStep(s->whole || highest - lowest > 10 ? 1 : 0.1);
        box->setSuffix(s->suffix());
        box->setKeyboardTracking(false);
        box->setValue(std::isfinite(shown) ? shown : lowest);
        box->setToolTip(QString("%1 to %2%3").arg(s->lowest).arg(s->highest).arg(s->suffix()));
        // The editor rounds; only another number than the one it began with is an edit.
        box->setProperty("before", box->value());
        connect(box, &QDoubleSpinBox::textChanged, box, [box] { box->setProperty("touched", true); });
        return box;
    }
    void setEditorData(QWidget*, const QModelIndex&) const override {}
    void setModelData(QWidget* editor, QAbstractItemModel*, const QModelIndex& index) const override {
        const Setting* s = setting(index);
        const bool several = index.data(kSeveral).toBool() && editor->property("touched").toBool();
        if (auto* box = qobject_cast<QComboBox*>(editor)) {
            if (several || box->currentIndex() != box->property("before").toInt()) commit_(index, box->currentData().toDouble());
        } else if (auto* number = qobject_cast<QDoubleSpinBox*>(editor)) {
            number->interpretText();
            if (!several && number->value() == number->property("before").toDouble()) return;
            const bool silent = s->canBeSilent() && number->value() == number->minimum();
            commit_(index, s->stored(silent ? -std::numeric_limits<double>::infinity() : number->value()));
        }
    }

private:
    Commit commit_;
};

// The same objects with other values: the entries of the tree point to them.
void takeValues(FmodNode& to, FmodNode& from) {
    to.name = std::move(from.name);
    to.fields = std::move(from.fields);
    for (size_t i = 0; i < std::min(to.children.size(), from.children.size()); ++i) takeValues(to.children[i], from.children[i]);
}

// The names on the way to an entry.
QString wayTo(const QTreeWidgetItem* item, int role) {
    QString way;
    for (; item; item = item->parent()) way = "\n" + item->data(0, role).toString() + way;
    return way;
}

QList<QTreeWidgetItem*> allBelow(const QTreeWidget* tree) {
    QList<QTreeWidgetItem*> all;
    for (QTreeWidgetItemIterator i(const_cast<QTreeWidget*>(tree)); *i; ++i) all << *i;
    return all;
}

void fillMenu(QMenu* menu, const QList<FmodView::Action>& actions) {
    menu->clear();
    for (const auto& a : actions) {
        if (a.text.isEmpty()) {
            menu->addSeparator();
            continue;
        }
        menu->addAction(a.text, a.run)->setEnabled(a.enabled);
    }
    if (actions.isEmpty()) menu->addAction("Nothing to do here")->setEnabled(false);
}

} // namespace

void FmodView::offer(QTreeWidget* tree, const QPoint& at) {
    if (refresh_.isActive()) refresh();
    auto* item = tree->itemAt(at);
    if (!item) return;
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    fillMenu(menu, actions(item));
    menu->popup(tree->viewport()->mapToGlobal(at));
}

FmodView::FmodView(std::unique_ptr<FmodDocument> document, Services& services)
    : DocumentView(std::move(document), services), doc_(static_cast<FmodDocument&>(this->document())), root_(fmod_tree(doc_.fev())) {
    search_ = new QLineEdit;
    search_->setObjectName("Search project");
    search_->setPlaceholderText("Search");
    search_->setClearButtonEnabled(true);
    tree_ = new QTreeWidget;
    tree_->setObjectName("Project");
    tree_->setHeaderHidden(true);
    tree_->setUniformRowHeights(true);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    found_ = new QLabel;
    unsaved_ = new QLabel;
    unsaved_->setObjectName("Unsaved");
    unsaved_->setTextFormat(Qt::PlainText);
    unsaved_->setWordWrap(true);
    auto* left = new QWidget;
    auto* column = new QVBoxLayout(left);
    edit_ = new QPushButton("Edit");
    edit_->setObjectName("Edit");
    edit_->setToolTip("What can be done with the selected entry; a right-click shows the same");
    edit_->setMenu(new QMenu(edit_));
    auto* searchRow = new QHBoxLayout;
    searchRow->addWidget(search_, 1);
    searchRow->addWidget(edit_);
    column->addLayout(searchRow);
    column->addWidget(tree_);
    column->addWidget(found_);
    column->addWidget(unsaved_);

    title_ = new QLabel;
    title_->setTextFormat(Qt::PlainText);
    title_->setWordWrap(true);
    title_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    QFont bold = title_->font();
    bold.setBold(true);
    title_->setFont(bold);

    listen_ = new QGroupBox("Listen");
    auto* player = new QVBoxLayout(listen_);
    play_ = new QPushButton("Play");
    play_->setObjectName("Play");
    loop_ = new QCheckBox("Loop");
    loop_->setObjectName("Loop");
    keyOff_ = new QPushButton("Key off");
    keyOff_->setToolTip("Lets a parameter go on from its sustain point.");
    state_ = new QLabel;
    state_->setObjectName("State");
    state_->setTextFormat(Qt::PlainText);
    state_->setWordWrap(true);
    auto* row = new QHBoxLayout;
    row->addWidget(play_);
    row->addWidget(loop_);
    row->addWidget(keyOff_);
    row->addWidget(state_, 1);
    player->addLayout(row);
    sliderForm_ = new QFormLayout;
    player->addLayout(sliderForm_);
    notes_ = new QLabel;
    notes_->setObjectName("Notes");
    notes_->setWordWrap(true);
    notes_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    noteArea_ = new QScrollArea;
    noteArea_->setWidget(notes_);
    noteArea_->setWidgetResizable(true);
    noteArea_->setFrameShape(QFrame::NoFrame);
    noteArea_->setMinimumHeight(60);
    player->addWidget(noteArea_, 1);
    map_ = new MusicMap;
    mapArea_ = new QScrollArea;
    mapArea_->setWidget(map_);
    mapArea_->setWidgetResizable(true);
    mapArea_->setMinimumHeight(120);
    music_ = new MusicPlayer(doc_, services_.player);

    properties_ = new QTreeWidget;
    properties_->setObjectName("Properties");
    properties_->setHeaderLabels({"Setting", "Value"});
    properties_->setAlternatingRowColors(true);
    properties_->setUniformRowHeights(true);
    properties_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::SelectedClicked | QAbstractItemView::EditKeyPressed |
                                 QAbstractItemView::AnyKeyPressed);
    properties_->setItemDelegate(new ValueEditor(properties_, [this](const QModelIndex& i, double stored) { change(properties_->itemFromIndex(i), stored); }));
    hint_ = new QLabel;
    hint_->setObjectName("Hint");
    hint_->setWordWrap(true);

    sampleButtons_ = new QWidget;
    replace_ = new QPushButton("Replace sound…");
    replace_->setObjectName("Replace");
    replace_->setToolTip("Puts the sound of a .wav, .ogg, .mp3 or .mp2 file in place of this one");
    export_ = new QPushButton("Export as WAV…");
    export_->setObjectName("Export");
    auto* sampleRow = new QHBoxLayout(sampleButtons_);
    sampleRow->setContentsMargins(0, 0, 0, 0);
    sampleRow->addWidget(replace_);
    sampleRow->addWidget(export_);
    sampleRow->addStretch(1);

    auto* right = new QSplitter(Qt::Vertical);
    auto* top = new QWidget;
    auto* topColumn = new QVBoxLayout(top);
    topColumn->addWidget(title_);
    topColumn->addWidget(sampleButtons_);
    topColumn->addWidget(mapArea_, 4);
    topColumn->addWidget(music_);
    topColumn->addWidget(listen_, 1);
    auto* bottom = new QWidget;
    auto* bottomColumn = new QVBoxLayout(bottom);
    bottomColumn->setContentsMargins(0, 0, 0, 0);
    bottomColumn->addWidget(properties_, 1);
    bottomColumn->addWidget(hint_);
    right->addWidget(top);
    right->addWidget(bottom);
    right->setStretchFactor(0, 1);
    right->setStretchFactor(1, 1);
    right->setSizes({1000, 1000});
    auto* all = new QSplitter;
    all->addWidget(left);
    all->addWidget(right);
    all->setStretchFactor(0, 2);
    all->setStretchFactor(1, 3);
    auto* page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->addWidget(all);

    connect(search_, &QLineEdit::textChanged, this, &FmodView::search);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) { show(item); });
    connect(tree_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        if (item->data(0, kPlays).toInt() != int(Plays::Nothing)) play();
    });
    connect(map_, &MusicMap::segmentPicked, this, [this](uint32_t s) { pick({FmodPlace::Segment, int(s)}); });
    connect(map_, &MusicMap::linkPicked, this, [this](uint32_t l) { pick({FmodPlace::Link, int(l)}); });
    connect(map_, &MusicMap::linkDrawn, this, [this](uint32_t from, uint32_t to) { attempt([&] { createLink(doc_, from, to); }); });
    connect(map_, &MusicMap::linkMoved, this, [this](uint32_t link, bool start, uint32_t to) {
        const auto* l = fdp_link(doc_.music(), link);
        if (!l || (start ? fdp_link_start(doc_.music(), link) : l->lnkd.end_segment_id) == to) return;
        attempt([&] { start ? setLinkStart(doc_, link, to) : setLinkEnd(doc_, link, to); });
    });
    connect(map_, &MusicMap::dragged, this, [this](const QPoint& at) { mapArea_->ensureVisible(at.x(), at.y(), 20, 20); });
    connect(music_, &MusicPlayer::starting, this, &FmodView::stopSound);
    connect(music_, &MusicPlayer::failed, this, &DocumentView::failed);
    connect(music_, &MusicPlayer::nowPlaying, map_, &MusicMap::setPlaying);
    connect(play_, &QPushButton::clicked, this, [this] { timer_.isActive() ? stopSound() : playSound(); });
    connect(loop_, &QCheckBox::toggled, this, [this] { if (timer_.isActive()) playSound(); });
    connect(keyOff_, &QPushButton::clicked, this, [this] { if (playback_) playback_->keyOff(); });
    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        // A click with Ctrl or Shift; another entry alone was shown already.
        if (!refreshing_ && (tree_->selectedItems().size() > 1 || properties_->property("several").toBool())) show(tree_->currentItem());
    });
    connect(properties_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* i) {
        if (i && properties_->currentColumn() != 1) properties_->setCurrentItem(i, 1);
    });
    connect(properties_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i, int column) {
        const auto at = i->data(0, kPlace).value<FmodPlace>();
        if (at.ofMusic() && !i->data(0, kKind).toString().isEmpty() && i->data(0, kKind).toString() != "link" && at.part < 0)
            attempt([this, at, what = i->data(0, kKind).toString()] { askMusic(at, what); });
        else if (i->data(0, kKind).toString() == "effect") editCurve(i->data(0, kPlace).value<FmodPlace>(), i->data(0, kEffect).toInt());
        else if (i->text(0) == "Category" && place(tree_->currentItem()).kind == FmodPlace::Event) chooseCategory(selectedEvents());
        else if (column != 1 && (i->flags() & Qt::ItemIsEditable)) properties_->editItem(i, 1);
    });
    connect(edit_->menu(), &QMenu::aboutToShow, this, [this] {
        if (refresh_.isActive()) refresh();
        fillMenu(edit_->menu(), actions(tree_->currentItem()));
    });
    for (auto* t : {tree_, properties_}) {
        t->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(t, &QWidget::customContextMenuRequested, this, [this, t](const QPoint& at) { offer(t, at); });
    }
    connect(replace_, &QPushButton::clicked, this, &FmodView::replaceSound);
    connect(export_, &QPushButton::clicked, this, &FmodView::exportSound);
    askSound = [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Choose a sound", QSettings().value("soundFiles").toString(), "Sounds (*.wav *.ogg *.mp3 *.mp2)");
        if (!p.isEmpty()) QSettings().setValue("soundFiles", QFileInfo(p).absolutePath());
        return p;
    };
    askExport = [this](const QString& name) {
        const QString folder = QSettings().value("soundFiles").toString();
        const QString p = QFileDialog::getSaveFileName(this, "Export as WAV", (folder.isEmpty() ? QString() : folder + "/") + name + ".wav", "Sound (*.wav)");
        if (!p.isEmpty()) QSettings().setValue("soundFiles", QFileInfo(p).absolutePath());
        return p;
    };
    askSwap = [this](const SoundSwap& s) { return audio_editor::askSwap(this, s); };
    askName = [this](auto&&... a) { return audio_editor::askName(this, a...); };
    askChoice = [this](auto&&... a) { return audio_editor::askChoice(this, a...); };
    askWarning = [this](auto&&... a) { return audio_editor::askWarning(this, a...); };
    askCondition = [this](auto&&... a) { return audio_editor::askCondition(this, a...); };
    askSteps = [this](auto&&... a) { return audio_editor::askSteps(this, a...); };
    askUserProperties = [this](auto&&... a) { return audio_editor::askUserProperties(this, a...); };
    askCurve = [this](const CurveQuestion& c) { return audio_editor::askCurve(this, c); };
    askEncoding = [this](const QString& file, const QString& bank, MpegSettings& s) { return audio_editor::askEncoding(this, file, bank, s); };
    askBank = [this](BankQuestion& b) { return audio_editor::askBank(this, b); };
    askAddition = [this](const SoundAddition& a, QString& definition) { return audio_editor::askAddition(this, a, definition); };
    askCheck = [this](const GameCheck& c, bool saving) { return audio_editor::askCheck(this, c, saving); };
    askReview = [this](const QString& to, bool& all) { return audio_editor::askReview(this, doc_, to, all); };

    // Not at once: an edit can come from an editor in the list that is about to be filled again.
    refresh_.setSingleShot(true);
    refresh_.setInterval(0);
    connect(&refresh_, &QTimer::timeout, this, &FmodView::refresh);
    connect(&doc_, &FmodDocument::contentsChanged, this, [this] { refresh_.start(); });
    connect(&doc_, &Document::changed, this, [this] { refresh_.start(); });
    timer_.setInterval(50);
    connect(&timer_, &QTimer::timeout, this, &FmodView::updateState);

    fill();
    search({});
    show(nullptr);
    markFiles();
}

FmodView::~FmodView() {
    if (playback_) services_.player.stop();
}

QTreeWidgetItem* FmodView::entry(QTreeWidgetItem* parent, const QString& text, const FmodNode* node, Plays plays, int index) {
    auto* item = new QTreeWidgetItem(parent, {text});
    item->setToolTip(0, text);
    item->setData(0, kNode, QVariant::fromValue(static_cast<const void*>(node)));
    item->setData(0, kPlays, int(plays));
    item->setData(0, kIndex, index);
    item->setData(0, kKey, text);
    return item;
}

void FmodView::addGroup(QTreeWidgetItem* parent, const FevEventGroup& group, const FmodNode& node) {
    auto* item = entry(parent, QString::fromStdString(group.name), &node);
    item->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Group, groups_++}));
    // fmod_tree() has the groups first, then the events, each in the file's order.
    size_t child = 0;
    for (const auto& g : group.subgroups) addGroup(item, g, node.children.at(child++));
    for (const auto& e : group.events) {
        entry(item, QString::fromStdString(e.name), &node.children.at(child++), Plays::Event, int(events_.size()))
            ->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Event, int(events_.size())}));
        events_.push_back(&e);
    }
}

void FmodView::addCategory(QTreeWidgetItem* parent, const FmodNode& node) {
    auto* item = entry(parent, QString::fromStdString(node.name), &node);
    item->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Category, categories_++}));
    for (const auto& c : node.children) addCategory(item, c);
    item->setExpanded(true);
}

void FmodView::fill() {
    const auto& fev = doc_.fev();
    auto* top = tree_->invisibleRootItem();
    auto* events = entry(top, "Events");
    auto* definitions = entry(top, "Sound definitions");
    auto* categories = entry(top, "Categories");
    auto* banks = entry(top, "Banks");
    auto* reverbs = entry(top, "Reverb definitions");
    reverbs->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Reverb, -1}));
    events->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Group, -1}));
    definitions->setData(0, kFolder, "/");
    banks->setData(0, kBank, "");
    size_t group = 0, definition = 0;
    int reverb = 0;
    bool music = false;
    QHash<QString, QTreeWidgetItem*> folders;
    for (const auto& n : root_.children) {
        if (n.kind == "event group") {
            addGroup(events, fev.event_groups.at(group++), n);
        } else if (n.kind == "category") {
            addCategory(categories, n);
        } else if (n.kind == "sound definition") {
            // Their names are paths: "/folder/name".
            const auto& d = fev.sound_definitions.at(definition);
            const QStringList path = QString::fromStdString(d.name).split('/', Qt::SkipEmptyParts);
            QTreeWidgetItem* parent = definitions;
            QString at;
            for (qsizetype i = 0; i + 1 < path.size(); ++i) {
                at += "/" + path[i];
                if (!folders.contains(at)) {
                    folders[at] = entry(parent, path[i]);
                    folders[at]->setData(0, kFolder, at + "/");
                }
                parent = folders[at];
            }
            auto* item = entry(parent, path.isEmpty() ? QString("(no name)") : path.last(), &n, Plays::Definition, int(definition));
            item->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Definition, int(definition)}));
            for (size_t i = 0; i < d.waveforms.size(); ++i) {
                const auto* t = std::get_if<FevWavetableParams>(&d.waveforms[i].params);
                entry(item, t ? fileName(t->filename) : QString::fromStdString(n.children.at(i).name), &n.children.at(i),
                      t ? Plays::Sample : Plays::Nothing, int(samples_.size()))
                    ->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Definition, int(definition), int(i)}));
                if (t) samples_.push_back({t->bank_name, t->bank_sample_index, t->length_ms, int(definition), int(i)});
            }
            ++definition;
        } else if (n.kind == "bank") {
            auto* item = entry(banks, QString::fromStdString(n.name), &n);
            item->setData(0, kBank, QString::fromStdString(n.name));
            try {
                const auto& header = doc_.banks().header(n.name);
                for (uint32_t i = 0; i < header.samples.size(); ++i) {
                    entry(item, QString::fromStdString(header.samples[i].name), nullptr, Plays::Sample, int(samples_.size()));
                    samples_.push_back({n.name, i, 0});
                }
                item->setText(0, QString("%1 (%2)").arg(item->text(0)).arg(header.samples.size()));
                banks_.append({item, n.name});
            } catch (const std::exception& e) {
                item->setText(0, "Missing: " + item->text(0));
                item->setToolTip(0, QString::fromUtf8(e.what()));
            }
        } else if (n.kind == "reverb") {
            entry(reverbs, QString::fromStdString(n.name), &n)->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Reverb, reverb++}));
        } else if (n.kind == "interactive") {
            addMusic(n);
            music = true;
        }
    }
    if (!music && fev.music_data.unparsed.empty()) entry(top, "Interactive music (none)")->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Music, 0}));
    events->setText(0, QString("Events (%1)").arg(events_.size()));
    definitions->setText(0, QString("Sound definitions (%1)").arg(fev.sound_definitions.size()));
    banks->setText(0, QString("Banks (%1)").arg(fev.banks.size()));
    reverbs->setText(0, QString("Reverb definitions (%1)").arg(fev.reverb_definitions.size()));
    events->setExpanded(true);
    for (int i = 0; i < events->childCount(); ++i) events->child(i)->setExpanded(true);
}

void FmodView::search(const QString& text) {
    const QString wanted = text.trimmed();
    int found = 0;
    // A hit shows the way to it and all that is below it.
    std::function<bool(QTreeWidgetItem*, bool)> look = [&](QTreeWidgetItem* item, bool shown) {
        const bool hit = !wanted.isEmpty() && item->data(0, kNode).isValid() && item->text(0).contains(wanted, Qt::CaseInsensitive);
        found += hit;
        bool below = false;
        for (int i = 0; i < item->childCount(); ++i) below |= look(item->child(i), shown || hit);
        item->setHidden(!wanted.isEmpty() && !shown && !hit && !below);
        if (!wanted.isEmpty()) item->setExpanded(below);
        return hit || below;
    };
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) look(tree_->topLevelItem(i), false);
    if (wanted.isEmpty()) {
        found_->setText(QString::fromStdString(doc_.fev().project_name));
        if (auto* item = tree_->currentItem()) tree_->scrollToItem(item);
    } else {
        found_->setText(QString("%1 found").arg(found));
    }
}

std::shared_ptr<const EventPlan> FmodView::plan(Sounds sounds) {
    const auto* item = tree_->currentItem();
    if (!item) return {};
    const int index = item->data(0, kIndex).toInt();
    switch (Plays(item->data(0, kPlays).toInt())) {
    case Plays::Nothing: return {};
    case Plays::Event: return planEvent(doc_, *events_.at(size_t(index)), sounds);
    case Plays::Definition: return planDefinition(doc_, uint16_t(index), sounds);
    case Plays::Segment: return planSegment(doc_, doc_.music().segments.at(size_t(index)), sounds);
    case Plays::Sample: {
        const auto& s = samples_.at(size_t(index));
        if (sounds == Sounds::Decode) return planSample(doc_.banks().sound(s.bank, s.index, s.ms, loop_->isChecked()), loop_->isChecked());
        auto look = std::make_shared<EventPlan>();
        try {
            if (s.index < doc_.banks().header(s.bank).samples.size()) look->sounds = 1;
            else look->problems << "The bank has no such sample.";
        } catch (const std::exception& e) {
            look->problems << QString::fromUtf8(e.what());
        }
        return look;
    }
    }
    return {};
}

void FmodView::show(QTreeWidgetItem* item) {
    const FmodPlace here = item ? place(item) : FmodPlace{};
    // The music goes on while its parts are looked at.
    here.ofMusic() ? stopSound() : stop();
    state_->clear();
    properties_->clear();
    shown_ = plan(Sounds::Look);
    listen_->setVisible(shown_ != nullptr);
    const Plays plays = item ? Plays(item->data(0, kPlays).toInt()) : Plays::Nothing;
    loop_->setVisible(plays == Plays::Sample);
    title_->setText(!item ? QString::fromStdString(doc_.fev().project_name) : item->text(0));

    const auto* node = item ? static_cast<const FmodNode*>(item->data(0, kNode).value<const void*>()) : &root_;
    const qsizetype count = item ? places().size() : 0;
    properties_->setProperty("several", count > 1);
    if (node) {
        Property p = describe(*node);
        if (item) title_->setText(p.name);
        if (count > 1) {
            // What they have in common.
            title_->setText(QString("%1 selected: %2 and others").arg(count).arg(item->text(0)));
            p.children.removeIf([](const Property& c) { return !c.setting || !c.children.isEmpty(); });
        }
        else if (here.ofMusic()) musicProperties(here, p.children);
        addProperties(properties_->invisibleRootItem(), p.children, here);
    }
    sampleButtons_->setVisible(plays == Plays::Sample && count <= 1);
    hint_->setText(count > 1 ? "A change is made to all selected entries." : "Double-click a value to change it. A right-click shows what else can be done.");
    if (here.kind == FmodPlace::Reverb) hint_->setText("A reverb definition is only heard when the game asks FMOD for it by its name. The project does not say where that is. " + (node ? hint_->text() : QString()));
    if (here.kind == FmodPlace::Scene)
        hint_->setText(here.index == int(FDP_SCENE) ? "FMOD looks here for the theme that a cue plays. The order of the cues does not matter. Double-click one to give it another theme."
                                                    : QString("FMOD only looks at scene %1, so this one does nothing.").arg(FDP_SCENE));
    hint_->setVisible(node != nullptr || here.kind == FmodPlace::Reverb);
    if (plays == Plays::Sample && count <= 1) {
        bool there = false;
        const auto& s = samples_.at(size_t(item->data(0, kIndex).toInt()));
        try {
            const auto& h = doc_.banks().header(s.bank).samples.at(s.index);
            there = true;
            QList<Property> list = {
                {"Name", QString::fromStdString(h.name), {}}, {"Bank", QString::fromStdString(s.bank), {}},
                {"Place in bank", QString::number(s.index), {}},
                {"Encoding", (h.mode & 0x10000000) ? "MPEG Layer III" : (h.mode & 0x200) ? "MPEG Layer II" : (h.mode & 0x10) ? "16-bit PCM" : "not known to this program", {}},
                {"Length", h.default_freq ? seconds(double(h.length_samples) / h.default_freq) : QString("unknown"), {}},
                {"Frequency", QString("%1 Hz").arg(h.default_freq), {}}, {"Channels", QString::number(h.num_channels), {}},
                {"Size", QString("%1 bytes").arg(h.compressed_size), {}},
                {"Loop", QString("%1 to %2 (frames)").arg(h.loop_start).arg(h.loop_end), {}},
                {"Volume", QString::number(double(h.default_vol), 'g', 4), {}}, {"Pan", QString::number(h.default_pan), {}},
                {"Priority", QString::number(h.default_pri), {}}, {"3D min distance", QString::number(double(h.min_distance)), {}},
                {"3D max distance", QString::number(double(h.max_distance)), {}},
                {"Mode", "0x" + QString::number(h.mode, 16), {}}, {"Frequency variation", QString::number(h.var_freq), {}},
                {"Volume variation", QString::number(h.var_vol), {}}, {"Pan variation", QString::number(h.var_pan), {}}};
            if (node) addProperties(properties_->invisibleRootItem(), {{"Sample in the bank", {}, list}}, {});
            else addProperties(properties_->invisibleRootItem(), list, {});
        } catch (const std::exception&) {
            // The notes say what is wrong with the bank.
        }
        replace_->setEnabled(there);
        export_->setEnabled(there);
    }
    for (int i = 0; i < properties_->topLevelItemCount(); ++i) {
        auto* p = properties_->topLevelItem(i);
        p->setExpanded(p->text(0) != kRaw);
        for (int k = 0; k < p->childCount(); ++k) p->child(k)->setExpanded(p->child(k)->text(0) != kRaw);
    }
    properties_->resizeColumnToContents(0);
    properties_->setColumnWidth(0, std::min(properties_->columnWidth(0) + 10, 320));

    showMusic(here);
    if (!shown_) return;
    play_->setEnabled(shown_->sounds > 0);
    buildSliders(*shown_);
    QString notes = list("Missing", shown_->problems) + list("Not played", shown_->notPlayed) + list("Approximated", shown_->approximated) +
                    list("Position in the world", shown_->position);
    if (shown_->nearest > 0)
        notes = QString("<p>Silent up close: its sounds start at a distance of %1.</p>").arg(shown_->nearest, 0, 'f', 1) + notes;
    if (!shown_->sounds && shown_->problems.isEmpty()) notes = "<p>There is no sound in it.</p>" + notes;
    notes_->setText(notes);
    noteArea_->setVisible(!notes.isEmpty() || !here.ofMusic());
    listen_->setTitle(here.ofMusic() ? "Play only this" : "Listen");
    listen_->setSizePolicy(QSizePolicy::Preferred, here.ofMusic() ? QSizePolicy::Maximum : QSizePolicy::Preferred);
}

FmodPlace FmodView::place(const QTreeWidgetItem* item) const { return item->data(0, kPlace).value<FmodPlace>(); }

QList<FmodPlace> FmodView::places() const {
    const auto* item = tree_->currentItem();
    if (!item) return {};
    const FmodPlace here = place(item);
    QList<FmodPlace> all{here};
    if (here.kind == FmodPlace::Nothing || !item->isSelected()) return all;
    for (const auto* i : tree_->selectedItems()) {
        const FmodPlace p = place(i);
        if (i != item && !i->isHidden() && p.kind == here.kind && (p.part < 0) == (here.part < 0)) all << p;
    }
    return all;
}

void FmodView::addProperties(QTreeWidgetItem* parent, const QList<Property>& list, const FmodPlace& place) {
    const auto all = place.kind == FmodPlace::Nothing ? QList<FmodPlace>{} : places();
    for (const auto& p : list) {
        auto* item = new QTreeWidgetItem(parent, {p.name, p.value});
        item->setData(0, kKey, p.name);
        item->setToolTip(1, p.value);
        FmodPlace at = p.kind ? FmodPlace{FmodPlace::Kind(p.kind), p.id} : place;
        if (p.part >= 0) at.part = p.part;
        at.sound = p.sound;
        if (!p.object.isEmpty()) {
            item->setData(0, kKind, p.object);
            item->setData(0, kPlace, QVariant::fromValue(at));
            item->setData(0, kEffect, p.effect);
        }
        const auto value = p.setting ? doc_.value(at, *p.setting) : std::nullopt;
        if (value) {
            item->setFlags(item->flags() | Qt::ItemIsEditable);
            item->setData(1, kSetting, QVariant::fromValue(static_cast<const void*>(p.setting)));
            item->setData(1, kStored, *value);
            item->setData(1, kPlace, QVariant::fromValue(at));
            const bool several = all.size() > 1 && std::any_of(all.begin(), all.end(), [&](const FmodPlace& o) { return doc_.value(o, *p.setting) != value; });
            item->setData(1, kSeveral, several);
            if (several) item->setText(1, p.value + " (others differ)");
        } else if (!p.value.isEmpty() && !(at.ofMusic() && !p.object.isEmpty())) {
            item->setForeground(1, palette().brush(QPalette::Disabled, QPalette::Text));
        }
        addProperties(item, p.children, p.kind ? at : place);
    }
}

void FmodView::change(QTreeWidgetItem* item, double stored) {
    const auto* setting = static_cast<const Setting*>(item->data(1, kSetting).value<const void*>());
    auto all = places();
    if (all.size() == 1) all = {item->data(1, kPlace).value<FmodPlace>()};
    if (const QString wrong = doc_.set(all, *setting, stored); !wrong.isEmpty()) emit failed(wrong);
}

void FmodView::refresh() {
    refresh_.stop();
    stop();
    music_->documentChanged();
    mapStale_ = true;
    const bool moved = structure_ != doc_.structure();
    const QString shownWay = wayTo(tree_->currentItem(), kKey);
    if (!moved) {
        auto now = fmod_tree(doc_.fev());
        takeValues(root_, now);
        for (auto& s : samples_)
            if (s.definition >= 0)
                s.ms = std::get<FevWavetableParams>(doc_.fev().sound_definitions[size_t(s.definition)].waveforms[size_t(s.waveform)].params).length_ms;
    }
    // The list stays as it was looked at.
    const auto before = allBelow(properties_);
    const qsizetype current = before.indexOf(properties_->currentItem());
    const int at = properties_->verticalScrollBar()->value();
    QList<bool> open;
    QHash<QString, bool> openByWay;
    for (auto* i : before) {
        open << i->isExpanded();
        openByWay[wayTo(i, kKey)] = i->isExpanded();
    }
    refreshing_ = true;
    if (moved) rebuild();
    show(tree_->currentItem());
    refreshing_ = false;
    const auto after = allBelow(properties_);
    if (moved || after.size() != open.size()) {
        if (wayTo(tree_->currentItem(), kKey) == shownWay)
            for (auto* i : after)
                if (const auto was = openByWay.constFind(wayTo(i, kKey)); was != openByWay.constEnd()) i->setExpanded(*was);
        properties_->verticalScrollBar()->setValue(at);
    } else {
        for (qsizetype i = 0; i < after.size(); ++i) after[i]->setExpanded(open[i]);
        if (current >= 0) properties_->setCurrentItem(after[current], 1);
        properties_->verticalScrollBar()->setValue(at);
    }
    markFiles();
}

// The tree anew, looking as it did, with the object of the last step selected.
void FmodView::rebuild() {
    structure_ = doc_.structure();
    QSet<QString> open;
    for (auto* i : allBelow(tree_))
        if (i->isExpanded()) open << wayTo(i, kKey);
    // The entry that was looked at, or what was around it.
    QStringList ways;
    for (auto* i = tree_->currentItem(); i; i = i->parent()) ways << wayTo(i, kKey);
    const int at = tree_->verticalScrollBar()->value();
    const QSignalBlocker quiet(tree_);
    tree_->clear();
    events_.clear();
    samples_.clear();
    banks_.clear();
    categories_ = groups_ = 0;
    root_ = fmod_tree(doc_.fev());
    fill();
    search(search_->text());
    const FmodPlace shown = doc_.shown();
    QTreeWidgetItem* current = nullptr;
    qsizetype best = ways.size();
    for (auto* i : allBelow(tree_)) {
        const QString way = wayTo(i, kKey);
        if (search_->text().trimmed().isEmpty()) i->setExpanded(open.contains(way));
        if (shown.kind != FmodPlace::Nothing && shown.kind != FmodPlace::Bank && place(i) == shown) {
            current = i;
            best = -1;
        } else if (const qsizetype k = ways.indexOf(way); k >= 0 && k < best) {
            current = i;
            best = k;
        }
    }
    tree_->verticalScrollBar()->setValue(at);
    if (!current) return;
    for (auto* i = current->parent(); i; i = i->parent()) i->setExpanded(true);
    tree_->setCurrentItem(current);
    tree_->scrollToItem(current);
}

void FmodView::markFiles() {
    QStringList files;
    if (doc_.path().isEmpty() || doc_.projectChanged()) files << (doc_.path().isEmpty() ? doc_.title() : QFileInfo(doc_.path()).fileName());
    for (const auto& [item, bank] : banks_) {
        const bool changed = doc_.banks().isChanged(bank);
        if (changed) files << (doc_.banks().isNew(bank) ? QString::fromStdString(bank) + ".fsb" : QFileInfo(doc_.banks().file(bank)).fileName());
        QString text = item->text(0);
        if (text.endsWith(" *")) text.chop(2);
        item->setText(0, changed ? text + " *" : text);
    }
    unsaved_->setText("Not saved yet: " + files.join(", "));
    unsaved_->setVisible(!files.isEmpty());
}

bool FmodView::confirmSave(const QString& path) {
    allBanks_ = false;
    // Nothing to write, as when the last change was the first one backwards.
    if (doc_.filesToSave(path).isEmpty()) return true;
    const auto found = gameCheck(doc_.fev(), path);
    return (found.problems.isEmpty() || askCheck(found, true)) && askReview(path, allBanks_);
}

void FmodView::check() { askCheck(gameCheck(doc_.fev(), doc_.path()), false); }

void FmodView::save(const QString& path) {
    stop();
    doc_.saveProject(path, allBanks_);
}

void FmodView::replaceSound() {
    const auto* item = tree_->currentItem();
    if (!item || Plays(item->data(0, kPlays).toInt()) != Plays::Sample) return;
    const Sample s = samples_.at(size_t(item->data(0, kIndex).toInt()));
    const QString path = askSound();
    if (path.isEmpty()) return;
    try {
        std::unique_ptr<QTemporaryFile> made;
        const QString file = encoded(path, s.bank, made);
        if (file.isEmpty()) return;
        const SoundSwap swap = doc_.planSwap(s.bank, s.index, file, QFileInfo(path).fileName());
        if (askSwap(swap)) doc_.swap(swap);
    } catch (const std::exception& e) {
        emit failed(QFileInfo(path).fileName() + " cannot be used: " + QString::fromUtf8(e.what()));
    }
}

void FmodView::exportSound() {
    const auto* item = tree_->currentItem();
    if (!item || Plays(item->data(0, kPlays).toInt()) != Plays::Sample) return;
    const Sample s = samples_.at(size_t(item->data(0, kIndex).toInt()));
    try {
        const QByteArray wav = wavFile(doc_.exportSample(s.bank, s.index));
        const QString path = askExport(QString::fromStdString(doc_.banks().header(s.bank).samples.at(s.index).name));
        if (path.isEmpty()) return;
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(wav) != wav.size() || !f.commit()) emit failed("Cannot write " + QFileInfo(path).fileName() + ": " + f.errorString());
    } catch (const std::exception& e) {
        emit failed(QString::fromUtf8(e.what()));
    }
}

void FmodView::buildSliders(const EventPlan& plan) {
    while (sliderForm_->rowCount()) sliderForm_->removeRow(0);
    sliders_.clear();
    bool sustain = false;
    auto add = [&](int parameter, const QString& name, double from, double to, int at = 0) {
        auto* slider = new QSlider(Qt::Horizontal);
        slider->setObjectName(name);
        slider->setRange(0, kSteps);
        auto* text = new QLabel;
        text->setMinimumWidth(fontMetrics().horizontalAdvance("-00000.00"));
        auto* row = new QHBoxLayout;
        row->addWidget(slider, 1);
        row->addWidget(text);
        sliderForm_->addRow(name, row);
        sliders_.push_back({parameter, slider, text});
        auto show = [=](int v) { text->setText(QString::number(from + (to - from) * v / kSteps, 'f', 2)); };
        slider->setValue(at);
        show(at);
        connect(slider, &QSlider::valueChanged, this, [=, this](int v) {
            show(v);
            const double value = from + (to - from) * v / kSteps;
            if (!playback_) return;
            if (parameter == kDirection) playback_->setDirection(value);
            else if (parameter == kDistance) playback_->setDistance(value);
            else playback_->setParameter(parameter, value);
        });
    };
    if (plan.farthest > 0) add(kDistance, "Distance", 0, plan.farthest);
    if (plan.inSpace) {
        add(kDirection, "Direction", -180, 180, kSteps / 2);
        sliders_.back().slider->setToolTip("In degrees: 0 in front of the listener, 90 to the right, -90 to the left");
    }
    for (size_t i = 0; i < plan.parameters.size(); ++i) {
        const auto& p = plan.parameters[i];
        if (!p.distance) add(int(i), p.name, p.minimum, p.maximum);
        sustain |= !p.sustain.empty();
    }
    keyOff_->setVisible(sustain);
}

void FmodView::setParameters() {
    for (const auto& s : sliders_) {
        const double share = double(s.slider->value()) / kSteps;
        if (s.parameter == kDirection) {
            playback_->setDirection(share * 360 - 180);
        } else if (s.parameter == kDistance) {
            playback_->setDistance(share * shown_->farthest);
        } else {
            const auto& p = shown_->parameters[size_t(s.parameter)];
            // One that moves by itself starts over.
            playback_->setParameter(s.parameter, p.velocity != 0 ? p.minimum : p.minimum + share * (p.maximum - p.minimum));
        }
    }
}

void FmodView::play() {
    const auto* item = tree_->currentItem();
    const auto kind = item ? place(item).kind : FmodPlace::Nothing;
    if (kind == FmodPlace::Cue || kind == FmodPlace::Theme) music_->begin();
    else playSound();
}

void FmodView::playSound() {
    if (refresh_.isActive()) refresh();
    if (!shown_) return;
    stop();
    try {
        auto engine = std::make_shared<std::mt19937>(std::random_device{}());
        const auto ready = plan(Sounds::Decode);
        playback_ = std::make_shared<EventPlayback>(ready, lists_, Player::rate(),
                                                    [engine] { return std::uniform_real_distribution<double>(0, 1)(*engine); });
        setParameters();
        services_.player.play(playback_);
    } catch (const std::exception& e) {
        playback_.reset();
        state_->setText(QString::fromUtf8(e.what()));
        return;
    }
    play_->setText("Stop");
    timer_.start();
    updateState();
}

void FmodView::stop() {
    music_->stop();
    stopSound();
}

void FmodView::stopSound() {
    if (!playback_) return;
    // The first stop is the event's own, with its fade; the second one ends it at once.
    if (isVisible() && sender() == play_ && playback_->playing() && shown_ && shown_->fadeOut > 0 && play_->text() == "Stop") {
        playback_->stop();
        play_->setText("Stop now");
        return;
    }
    services_.player.stop();
    playback_.reset();
    timer_.stop();
    play_->setText("Play");
    state_->clear();
}

void FmodView::updateState() {
    if (!playback_) return;
    services_.player.poll();
    const auto s = playback_->state();
    if (!s.playing) {
        play_->setText("Play");
        stop();
        return;
    }
    QString text = seconds(s.seconds);
    if (s.sustained) text += ", held at a sustain point";
    if (s.waiting) text += ", waiting for a parameter";
    else if (s.sounds.size() > 4) text += QString(": %1 and %2 more").arg(s.sounds.mid(0, 4).join(", ")).arg(s.sounds.size() - 4);
    else if (!s.sounds.isEmpty()) text += ": " + s.sounds.join(", ");
    state_->setText(text);
    for (const auto& slider : sliders_) {
        if (slider.parameter < 0) continue;
        const auto& p = shown_->parameters[size_t(slider.parameter)];
        if (p.velocity == 0 || slider.slider->isSliderDown() || p.maximum <= p.minimum) continue;
        const QSignalBlocker block(slider.slider);
        const double value = s.parameters[size_t(slider.parameter)];
        slider.slider->setValue(int((value - p.minimum) / (p.maximum - p.minimum) * kSteps));
        slider.text->setText(QString::number(value, 'f', 2));
    }
}

} // namespace audio_editor
