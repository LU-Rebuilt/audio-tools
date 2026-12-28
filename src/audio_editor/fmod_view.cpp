#include "fmod_view.h"

#include "fmod_properties.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QTreeWidget>

#include <algorithm>
#include <functional>
#include <random>

namespace audio_editor {

using namespace lu::assets;

namespace {

constexpr int kNode = Qt::UserRole, kPlays = Qt::UserRole + 1, kIndex = Qt::UserRole + 2;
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

void addProperties(QTreeWidgetItem* parent, const QList<Property>& list) {
    for (const auto& p : list) {
        auto* item = new QTreeWidgetItem(parent, {p.name, p.value});
        item->setToolTip(1, p.value);
        addProperties(item, p.children);
    }
}

} // namespace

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
    found_ = new QLabel;
    auto* left = new QWidget;
    auto* column = new QVBoxLayout(left);
    column->addWidget(search_);
    column->addWidget(tree_);
    column->addWidget(found_);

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
    auto* scroll = new QScrollArea;
    scroll->setWidget(notes_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumHeight(60);
    player->addWidget(scroll, 1);

    properties_ = new QTreeWidget;
    properties_->setObjectName("Properties");
    properties_->setHeaderLabels({"Setting", "Value"});
    properties_->setAlternatingRowColors(true);
    properties_->setUniformRowHeights(true);

    auto* right = new QSplitter(Qt::Vertical);
    auto* top = new QWidget;
    auto* topColumn = new QVBoxLayout(top);
    topColumn->addWidget(title_);
    topColumn->addWidget(listen_, 1);
    right->addWidget(top);
    right->addWidget(properties_);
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
    connect(play_, &QPushButton::clicked, this, [this] { timer_.isActive() ? stop() : play(); });
    connect(loop_, &QCheckBox::toggled, this, [this] { if (timer_.isActive()) play(); });
    connect(keyOff_, &QPushButton::clicked, this, [this] { if (playback_) playback_->keyOff(); });
    timer_.setInterval(50);
    connect(&timer_, &QTimer::timeout, this, &FmodView::updateState);

    fill();
    search({});
    show(nullptr);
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
    return item;
}

void FmodView::addGroup(QTreeWidgetItem* parent, const FevEventGroup& group, const FmodNode& node) {
    auto* item = entry(parent, QString::fromStdString(group.name), &node);
    // fmod_tree() has the groups first, then the events, each in the file's order.
    size_t child = 0;
    for (const auto& g : group.subgroups) addGroup(item, g, node.children.at(child++));
    for (const auto& e : group.events) {
        entry(item, QString::fromStdString(e.name), &node.children.at(child++), Plays::Event, int(events_.size()));
        events_.push_back(&e);
    }
}

void FmodView::addCategory(QTreeWidgetItem* parent, const FmodNode& node) {
    auto* item = entry(parent, QString::fromStdString(node.name), &node);
    for (const auto& c : node.children) addCategory(item, c);
    item->setExpanded(true);
}

void FmodView::addMusic(const FmodNode& node) {
    if (node.children.empty()) return;
    auto* music = entry(tree_->invisibleRootItem(), "Interactive music", &node);
    QHash<QString, QTreeWidgetItem*> folders;
    static const QList<QPair<QString, QString>> kinds = {
        {"cue", "Cues"}, {"theme", "Themes"}, {"segment", "Segments"}, {"link", "Links"},
        {"music parameter", "Parameters"}, {"timeline", "Timelines"}, {"scene", "Scenes"}};
    int segment = 0;
    for (const auto& [kind, title] : kinds) {
        int count = 0;
        QTreeWidgetItem* folder = nullptr;
        for (const auto& c : node.children) {
            if (QString::fromStdString(c.kind) != kind) continue;
            if (!folder) folder = entry(music, title);
            ++count;
            if (kind != "segment") {
                entry(folder, QString::fromStdString(c.name), &c);
                continue;
            }
            const auto& s = doc_.music().segments.at(size_t(segment));
            auto* item = entry(folder, QString::fromStdString(c.name), &c, s.samples.empty() ? Plays::Nothing : Plays::Segment, segment++);
            for (size_t i = 0; i < s.samples.size(); ++i) {
                entry(item, i < s.files.size() ? fileName(s.files[i]) : QString("File %1").arg(i + 1), &c.children.at(i), Plays::Sample, int(samples_.size()));
                samples_.push_back({s.samples[i].bank_name, s.samples[i].index, 0});
            }
        }
        if (folder) folder->setText(0, QString("%1 (%2)").arg(title).arg(count));
    }
}

void FmodView::fill() {
    const auto& fev = doc_.fev();
    auto* top = tree_->invisibleRootItem();
    auto* events = entry(top, "Events");
    auto* definitions = entry(top, "Sound definitions");
    auto* categories = entry(top, "Categories");
    auto* banks = entry(top, "Banks");
    QTreeWidgetItem* reverbs = nullptr;
    size_t group = 0, definition = 0;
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
                if (!folders.contains(at)) folders[at] = entry(parent, path[i]);
                parent = folders[at];
            }
            auto* item = entry(parent, path.isEmpty() ? QString("(no name)") : path.last(), &n, Plays::Definition, int(definition++));
            for (size_t i = 0; i < d.waveforms.size(); ++i) {
                const auto* t = std::get_if<FevWavetableParams>(&d.waveforms[i].params);
                entry(item, t ? fileName(t->filename) : QString::fromStdString(n.children.at(i).name), &n.children.at(i),
                      t ? Plays::Sample : Plays::Nothing, int(samples_.size()));
                if (t) samples_.push_back({t->bank_name, t->bank_sample_index, t->length_ms});
            }
        } else if (n.kind == "bank") {
            auto* item = entry(banks, QString::fromStdString(n.name), &n);
            try {
                const auto& header = doc_.banks().header(n.name);
                for (uint32_t i = 0; i < header.samples.size(); ++i) {
                    entry(item, QString::fromStdString(header.samples[i].name), nullptr, Plays::Sample, int(samples_.size()));
                    samples_.push_back({n.name, i, 0});
                }
                item->setText(0, QString("%1 (%2)").arg(item->text(0)).arg(header.samples.size()));
            } catch (const std::exception& e) {
                item->setText(0, "Missing: " + item->text(0));
                item->setToolTip(0, QString::fromUtf8(e.what()));
            }
        } else if (n.kind == "reverb") {
            if (!reverbs) reverbs = entry(top, "Reverb definitions");
            entry(reverbs, QString::fromStdString(n.name), &n);
        } else if (n.kind == "interactive") {
            addMusic(n);
        }
    }
    events->setText(0, QString("Events (%1)").arg(events_.size()));
    definitions->setText(0, QString("Sound definitions (%1)").arg(fev.sound_definitions.size()));
    banks->setText(0, QString("Banks (%1)").arg(fev.banks.size()));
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
    stop();
    state_->clear();
    properties_->clear();
    shown_ = plan(Sounds::Look);
    listen_->setVisible(shown_ != nullptr);
    const Plays plays = item ? Plays(item->data(0, kPlays).toInt()) : Plays::Nothing;
    loop_->setVisible(plays == Plays::Sample);
    title_->setText(!item ? QString::fromStdString(doc_.fev().project_name) : item->text(0));

    const auto* node = item ? static_cast<const FmodNode*>(item->data(0, kNode).value<const void*>()) : &root_;
    if (node) {
        const Property p = describe(*node);
        if (item) title_->setText(p.name);
        addProperties(properties_->invisibleRootItem(), p.children);
    }
    if (plays == Plays::Sample) {
        const auto& s = samples_.at(size_t(item->data(0, kIndex).toInt()));
        try {
            const auto& h = doc_.banks().header(s.bank).samples.at(s.index);
            QList<Property> list = {
                {"Name", QString::fromStdString(h.name), {}}, {"Bank", QString::fromStdString(s.bank), {}},
                {"Place in bank", QString::number(s.index), {}},
                {"Encoding", (h.mode & 0x200) ? "MPEG" : (h.mode & 0x10) ? "PCM, 16 bit" : "not known to this program", {}},
                {"Length", h.default_freq ? seconds(double(h.length_samples) / h.default_freq) : QString("unknown"), {}},
                {"Frequency", QString("%1 Hz").arg(h.default_freq), {}}, {"Channels", QString::number(h.num_channels), {}},
                {"Size", QString("%1 bytes").arg(h.compressed_size), {}},
                {"Loop", QString("%1 to %2 (frames)").arg(h.loop_start).arg(h.loop_end), {}},
                {"Volume", QString::number(double(h.default_vol), 'g', 4), {}}, {"Pan", QString::number(h.default_pan), {}},
                {"Priority", QString::number(h.default_pri), {}}, {"3D min distance", QString::number(double(h.min_distance)), {}},
                {"3D max distance", QString::number(double(h.max_distance)), {}},
                {"Mode", "0x" + QString::number(h.mode, 16), {}}, {"Frequency variation", QString::number(h.var_freq), {}},
                {"Volume variation", QString::number(h.var_vol), {}}, {"Pan variation", QString::number(h.var_pan), {}}};
            if (node) addProperties(properties_->invisibleRootItem(), {{"Sample in the bank", {}, list}});
            else addProperties(properties_->invisibleRootItem(), list);
        } catch (const std::exception&) {
            // The notes say what is wrong with the bank.
        }
    }
    for (int i = 0; i < properties_->topLevelItemCount(); ++i) {
        auto* p = properties_->topLevelItem(i);
        p->setExpanded(p->text(0) != "As stored in the file");
        for (int k = 0; k < p->childCount(); ++k) p->child(k)->setExpanded(p->child(k)->text(0) != "As stored in the file");
    }
    properties_->resizeColumnToContents(0);
    properties_->setColumnWidth(0, std::min(properties_->columnWidth(0) + 10, 320));

    if (!shown_) return;
    play_->setEnabled(shown_->sounds > 0);
    buildSliders(*shown_);
    QString notes = list("Missing", shown_->problems) + list("Not played", shown_->notPlayed) + list("Approximated", shown_->approximated) +
                    list("Position in the world (not heard, except the volume over the distance)", shown_->position);
    if (shown_->nearest > 0)
        notes = QString("<p>Silent up close: its sounds start at a distance of %1.</p>").arg(shown_->nearest, 0, 'f', 1) + notes;
    if (!shown_->sounds && shown_->problems.isEmpty()) notes = "<p>There is no sound in it.</p>" + notes;
    notes_->setText(notes);
}

void FmodView::buildSliders(const EventPlan& plan) {
    while (sliderForm_->rowCount()) sliderForm_->removeRow(0);
    sliders_.clear();
    bool sustain = false;
    auto add = [&](int parameter, const QString& name, double from, double to) {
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
        show(0);
        connect(slider, &QSlider::valueChanged, this, [=, this](int v) {
            show(v);
            const double value = from + (to - from) * v / kSteps;
            if (!playback_) return;
            if (parameter < 0) playback_->setDistance(value);
            else playback_->setParameter(parameter, value);
        });
    };
    if (plan.farthest > 0) add(-1, "Distance", 0, plan.farthest);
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
        if (s.parameter < 0) {
            playback_->setDistance(share * shown_->farthest);
        } else {
            const auto& p = shown_->parameters[size_t(s.parameter)];
            // One that moves by itself starts over.
            playback_->setParameter(s.parameter, p.velocity != 0 ? p.minimum : p.minimum + share * (p.maximum - p.minimum));
        }
    }
}

void FmodView::play() {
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
