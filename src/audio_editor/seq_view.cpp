#include "seq_view.h"

#include "float_spin_box.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QStringListModel>

#include <algorithm>

namespace audio_editor {

using lu::assets::SeqFile;
using lu_widgets::FloatSpinBox;

SeqView::SeqView(std::unique_ptr<SeqDocument> document, Services& services)
    : DocumentView(std::move(document), services), doc_(static_cast<SeqDocument&>(this->document())) {
    auto* page = new QWidget;
    auto* column = new QVBoxLayout(page);
    column->addWidget(buildPlayer());
    column->addWidget(buildSound());
    column->addWidget(buildSequence());
    column->addStretch();
    auto* scroll = new QScrollArea;
    scroll->setWidget(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->addWidget(scroll);

    connect(&doc_, &Document::changed, this, &SeqView::refresh);
    timer_.setInterval(50);
    connect(&timer_, &QTimer::timeout, this, &SeqView::updateState);
    soundsChanged();
}

FloatSpinBox* SeqView::makeFloat(const QString& name, const QString& tip, bool negative, Field field) {
    auto* box = new FloatSpinBox;
    box->setObjectName(name);
    box->setAccessibleName(name);
    box->setWhatsThis(tip);
    if (!negative) box->setMinimum(0);
    box->setMaximumWidth(130);
    connect(box, &FloatSpinBox::float_edited, this, [this, box, name, field] {
        SeqFile next = doc_.file();
        float* f = field(next);
        if (!f) return;
        if (name == "Start time") {
            doc_.setStartTime(box->get_float(), services_.library.seconds(soundName()));
            return;
        }
        *f = box->get_float();
        doc_.edit(name, next);
    });
    floats_.push_back({box, field});
    return box;
}

FloatSpinBox* SeqView::addFloat(QFormLayout* form, const QString& label, const QString& unit, const QString& tip,
                                bool negative, Field field) {
    auto* box = makeFloat(label, tip, negative, std::move(field));
    auto* row = new QHBoxLayout;
    row->addWidget(box);
    row->addWidget(new QLabel(unit));
    row->addStretch();
    auto* title = new QLabel(label);
    title->setToolTip(tip);
    title->setBuddy(box);
    form->addRow(title, row);
    return box;
}

QWidget* SeqView::buildSound() {
    auto* group = new QGroupBox("Sound");
    auto* form = new QFormLayout(group);
    sound_ = new QLineEdit;
    sound_->setObjectName("Sound");
    sound_->setMaxLength(63);
    sound_->setPlaceholderText("Name of a sound, without folder or extension");
    auto* names = new QCompleter(new QStringListModel(this), this);
    names->setCaseSensitivity(Qt::CaseInsensitive);
    names->setFilterMode(Qt::MatchContains);
    sound_->setCompleter(names);
    connect(sound_, &QLineEdit::editingFinished, this, [this] { setSound(sound_->text().trimmed()); });
    auto* choose = new QPushButton("Choose…");
    connect(choose, &QPushButton::clicked, this, &SeqView::chooseSound);
    auto* row = new QHBoxLayout;
    row->addWidget(sound_);
    row->addWidget(choose);
    form->addRow("Sound", row);
    soundInfo_ = new QLabel;
    soundInfo_->setObjectName("Sound info");
    soundInfo_->setWordWrap(true);
    form->addRow(QString(), soundInfo_);

    auto of = [](float lu::assets::SeqSound::*member) -> Field {
        return [member](SeqFile& f) { return f.sounds.empty() ? nullptr : &(f.sounds.front().*member); };
    };
    using S = lu::assets::SeqSound;
    addFloat(form, "Start time", "s", "How long to wait before the sound starts.", false, of(&S::start_time));
    addFloat(form, "Frequency base", "%", "Speed and pitch of the sound; 100 is as recorded.", false, of(&S::frequency));
    addFloat(form, "Frequency random amount", "%", "How far the frequency changes by chance.", false, of(&S::frequency_random));
    addFloat(form, "Volume base", "%", "How loud the sound is; 100 is as recorded.", false, of(&S::volume));
    addFloat(form, "Volume random amount", "%", "How far the volume changes by chance.", false, of(&S::volume_random));
    extra_ = new QLabel;
    extra_->setWordWrap(true);
    form->addRow(extra_);
    return group;
}

QWidget* SeqView::buildSequence() {
    auto* group = new QGroupBox("Sequence");
    auto* form = new QFormLayout(group);
    kind_ = new QComboBox;
    kind_->setObjectName("Kind");
    kind_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    kind_->setToolTip("Sound: heard without a place. Placed sound: has a place in the world. Music script: may have one. "
                      "The original loader keeps only \"Music script\"; for the others whoever plays the file decides.");
    connect(kind_, &QComboBox::activated, this, [this](int i) {
        SeqFile next = doc_.file();
        next.kind = kind_->itemData(i).toUInt();
        doc_.edit("Kind", next);
    });
    auto* kindRow = new QHBoxLayout;
    kindRow->addWidget(kind_);
    kindRow->addStretch();
    form->addRow("Kind", kindRow);

    auto* place = new QHBoxLayout;
    for (int i = 0; i < 3; ++i) {
        const QString axis(QChar('X' + i));
        place->addWidget(new QLabel(axis));
        place->addWidget(makeFloat("Position " + axis, "Counts for placed sounds and music scripts.", true,
                                   [i](SeqFile& f) { return &f.position[size_t(i)]; }));
    }
    place->addStretch();
    auto* placeTitle = new QLabel("Position");
    placeTitle->setToolTip("Place in the world. Counts for placed sounds and music scripts.");
    form->addRow(placeTitle, place);

    auto* length = makeFloat("Length", "Start time and sound together.", false, [](SeqFile& f) { return &f.length; });
    useLength_ = new QPushButton("From the sound");
    useLength_->setObjectName("From the sound");
    connect(useLength_, &QPushButton::clicked, this, [this] {
        const auto seconds = services_.library.seconds(soundName());
        if (!seconds || doc_.file().sounds.empty()) return;
        SeqFile next = doc_.file();
        next.length = lengthFor(next.sounds.front().start_time, *seconds);
        doc_.edit("Length", next);
    });
    auto* lengthRow = new QHBoxLayout;
    lengthRow->addWidget(length);
    lengthRow->addWidget(new QLabel("s"));
    lengthRow->addWidget(useLength_);
    lengthRow->addStretch();
    auto* lengthTitle = new QLabel("Length");
    lengthTitle->setToolTip("Start time and sound together. It changes with the sound you choose.");
    form->addRow(lengthTitle, lengthRow);

    loop_ = new QCheckBox("Looping sequence");
    loop_->setObjectName("Looping sequence");
    connect(loop_, &QCheckBox::clicked, this, [this](bool on) {
        SeqFile next = doc_.file();
        next.loop = on ? 1 : 0;
        doc_.edit("Looping sequence", next);
    });
    form->addRow(QString(), loop_);
    addFloat(form, "Looping delay restart time", "s", "How long a loop waits before it starts again.", false,
             [](SeqFile& f) { return &f.loop_restart_delay; });
    addFloat(form, "Looping delay random time", "s", "How much longer it may wait, by chance.", false,
             [](SeqFile& f) { return &f.loop_random_delay; });
    addFloat(form, "Inner sound cone", "units", "Up to this distance the sound has its full volume.", false,
             [](SeqFile& f) { return &f.inner_cone; });
    addFloat(form, "Outer sound cone", "units", "From this distance on it is not heard.", false,
             [](SeqFile& f) { return &f.outer_cone; });
    return group;
}

QWidget* SeqView::buildPlayer() {
    auto* group = new QGroupBox("Listen");
    auto* column = new QVBoxLayout(group);
    auto* row = new QHBoxLayout;
    play_ = new QPushButton("Play");
    play_->setObjectName("Play");
    connect(play_, &QPushButton::clicked, this, [this] { timer_.isActive() ? stop() : play(); });
    state_ = new QLabel;
    state_->setObjectName("State");
    row->addWidget(play_);
    row->addWidget(state_, 1);
    column->addLayout(row);

    auto* place = new QHBoxLayout;
    atDistance_ = new QCheckBox("At a distance");
    atDistance_->setObjectName("At a distance");
    distance_ = new QSlider(Qt::Horizontal);
    distance_->setObjectName("Distance");
    distance_->setRange(0, 1000);
    distanceText_ = new QLabel;
    distanceText_->setMinimumWidth(fontMetrics().horizontalAdvance("0000.0 units: 100 % volume"));
    connect(atDistance_, &QCheckBox::toggled, this, &SeqView::updateDistance);
    connect(distance_, &QSlider::valueChanged, this, &SeqView::updateDistance);
    place->addWidget(atDistance_);
    place->addWidget(distance_, 1);
    place->addWidget(distanceText_);
    column->addLayout(place);

    auto* note = new QLabel("The files hold only numbers. How chance changes them, when a loop pauses, and how the volume "
                            "falls between the cones is this program's choice, not taken from the game.");
    note->setWordWrap(true);
    note->setEnabled(false);
    column->addWidget(note);
    return group;
}

QString SeqView::soundName() const {
    const auto& s = doc_.file().sounds;
    return s.empty() ? QString() : QString::fromStdString(s.front().name());
}

void SeqView::soundsChanged() {
    static_cast<QStringListModel*>(sound_->completer()->model())->setStringList(services_.library.names());
    refresh();
}

void SeqView::refresh() {
    SeqFile f = doc_.file();
    for (const auto& b : floats_) {
        const float* v = b.field(f);
        b.box->setEnabled(v != nullptr);
        b.box->set_float(v ? *v : 0);
    }
    const QString name = soundName();
    sound_->setText(name);

    auto& lib = services_.library;
    const QStringList files = lib.files(name);
    const auto seconds = lib.seconds(name);
    const QDir root(lib.root());
    if (name.isEmpty()) {
        soundInfo_->setText("No sound yet.");
    } else if (files.isEmpty()) {
        soundInfo_->setText("<b>Missing.</b> No sound of this name in the sound folder (Sound &gt; Sound folder…).");
    } else {
        QString text = root.relativeFilePath(files[0]).toHtmlEscaped();
        text += seconds ? QString(", %1 s").arg(*seconds, 0, 'f', 2) : QString(", <b>cannot be read</b>");
        for (int i = 1; i < files.size(); ++i)
            text += "<br>Same name, not used: " + root.relativeFilePath(files[i]).toHtmlEscaped();
        soundInfo_->setText(text);
    }
    useLength_->setEnabled(seconds.has_value());
    extra_->setVisible(f.sounds.size() > 1);
    extra_->setText(QString("The file has %1 more sound records. The original loader reads only the first; they are kept.")
                        .arg(int(f.sounds.size()) - 1));

    kind_->clear();
    for (uint32_t k : {1u, 2u, 3u, 0u}) kind_->addItem(kindName(k), k);
    if (f.kind > 3) kind_->addItem(kindName(f.kind), f.kind);
    kind_->setCurrentIndex(kind_->findData(f.kind));
    loop_->setChecked(f.loop != 0);

    play_->setEnabled(!files.isEmpty() || timer_.isActive());
    if (mine_) {
        if (name != playing_) stop();
        else services_.player.mixer().update(f);
    }
    updateDistance();
}

void SeqView::setSound(const QString& name) {
    if (name == soundName()) return;
    try {
        doc_.setSound(name, services_.library.seconds(name));
    } catch (const std::exception& e) {
        refresh();
        soundInfo_->setText(QString::fromUtf8(e.what()).toHtmlEscaped());
    }
}

void SeqView::chooseSound() {
    auto& lib = services_.library;
    const QString now = lib.file(soundName());
    const QString path = QFileDialog::getOpenFileName(this, "Choose a sound", now.isEmpty() ? lib.root() : now,
                                                      "Sounds (*.ogg *.wav *.mp3)");
    if (path.isEmpty()) return;
    const QString name = QFileInfo(path).completeBaseName();
    if (lib.files(name).isEmpty()) lib.refresh();  // perhaps it is new
    setSound(name);
    if (!lib.files(name).contains(QFileInfo(path).absoluteFilePath()))
        soundInfo_->setText(soundInfo_->text() + "<br>The file you chose is outside the sound folder. A sequence holds only "
                                                 "the name, so copy the sound into that folder.");
}

void SeqView::play() {
    const QString path = services_.library.file(soundName());
    if (path.isEmpty()) {
        state_->setText(soundName().isEmpty() ? "No sound to play." : "The sound is missing.");
        return;
    }
    try {
        const auto sound = decodeSound(path);
        mine_ = true;
        updateDistance();
        services_.player.play(sound, doc_.file());
    } catch (const std::exception& e) {
        stop();
        state_->setText(QString::fromUtf8(e.what()));
        return;
    }
    playing_ = soundName();
    play_->setText("Stop");
    timer_.start();
    updateState();
}

void SeqView::stop() {
    if (mine_) services_.player.stop();
    mine_ = false;
    timer_.stop();
    play_->setText("Play");
    play_->setEnabled(!services_.library.file(soundName()).isEmpty());
    state_->clear();
}

void SeqView::updateDistance() {
    const auto& f = doc_.file();
    const bool on = atDistance_->isChecked();
    distance_->setEnabled(on);
    const double farthest = std::clamp(std::max(double(f.inner_cone), double(f.outer_cone)) * 1.1, 1.0, 1e6);
    const double d = distance_->value() / 1000.0 * farthest;
    distanceText_->setText(on ? QString("%1 units: %2 % volume").arg(d, 0, 'f', 1).arg(distanceVolume(f, d) * 100, 0, 'f', 0)
                              : QString());
    if (mine_) services_.player.mixer().setDistance(on ? std::optional<double>(d) : std::nullopt);
}

void SeqView::updateState() {
    const auto s = services_.player.poll();
    if (!s.playing) {
        stop();
        return;
    }
    const auto& p = s.pass;
    QString text = p.pause > 0 || doc_.file().loop ? QString("Round %1: ").arg(s.number) : QString();
    if (s.seconds < p.wait) text += QString("starts in %1 s").arg(p.wait - s.seconds, 0, 'f', 1);
    else if (s.seconds < p.wait + p.sound)
        text += QString("%1 of %2 s").arg(s.seconds - p.wait, 0, 'f', 1).arg(p.sound, 0, 'f', 1);
    else text += QString("again in %1 s").arg(std::max(0.0, p.total() - s.seconds), 0, 'f', 1);
    state_->setText(text + QString(", frequency %1 %, volume %2 %").arg(p.rate * 100, 0, 'f', 0).arg(p.volume * 100, 0, 'f', 0));
}

} // namespace audio_editor
