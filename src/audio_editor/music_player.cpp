#include "music_player.h"

#include "music_objects.h"

#include "fmod/fdp/fdp_music_edit.h"

#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <random>

namespace audio_editor {

using namespace lu::assets;

namespace {
constexpr uint32_t kTheme = 0x80000000u;  // cues that only the player has: one for each theme

QString seconds(double s) { return QString::number(s, 'f', 1) + " s"; }
}

MusicPlayer::MusicPlayer(FmodDocument& document, Player& player, QWidget* parent) : QGroupBox("Play the music", parent), doc_(document), player_(player) {
    setObjectName("Music player");
    auto* column = new QVBoxLayout(this);
    auto button = [&](const QString& text, const QString& tip) {
        auto* b = new QPushButton(text);
        b->setObjectName(text);
        b->setToolTip(tip);
        return b;
    };
    begin_ = button("Begin", "Makes the selected cue or theme active, as the game does. Several can be active: the last one that began is the target.");
    end_ = button("End", "Ends the selected cue or theme: the one that began before it is the target again");
    prompt_ = button("Prompt", "Begins it and ends it at once, for short pieces that play beside the music");
    stop_ = button("Stop all", "Silence at once, and no cue is active any more");
    auto* row = new QHBoxLayout;
    for (auto* b : {begin_, end_, prompt_, stop_}) row->addWidget(b);
    row->addStretch(1);
    column->addLayout(row);
    form_ = new QFormLayout;
    column->addLayout(form_);
    state_ = new QLabel;
    state_->setObjectName("Music state");
    state_->setTextFormat(Qt::PlainText);
    state_->setWordWrap(true);
    column->addWidget(state_);
    missing_ = new QLabel;
    missing_->setObjectName("Music missing");
    missing_->setTextFormat(Qt::PlainText);
    missing_->setWordWrap(true);
    missing_->hide();
    column->addWidget(missing_);
    connect(begin_, &QPushButton::clicked, this, &MusicPlayer::begin);
    connect(end_, &QPushButton::clicked, this, &MusicPlayer::end);
    connect(prompt_, &QPushButton::clicked, this, &MusicPlayer::prompt);
    connect(stop_, &QPushButton::clicked, this, &MusicPlayer::stop);
    timer_.setInterval(50);
    connect(&timer_, &QTimer::timeout, this, &MusicPlayer::update);
    documentChanged();
}

MusicPlayer::~MusicPlayer() {
    if (playback_) player_.stop();
}

void MusicPlayer::documentChanged() {
    stop();
    music_.reset();
    QList<QPair<uint32_t, double>> were;
    for (const auto& [id, box] : parameters_) were.append({id, box->value()});
    while (form_->rowCount()) form_->removeRow(0);
    parameters_.clear();
    for (const auto& [id, name] : doc_.music().parameters) {
        auto* box = new QDoubleSpinBox;
        box->setObjectName(QString::fromStdString(name));
        box->setRange(-1000000, 1000000);
        box->setDecimals(2);
        box->setToolTip("The game sets it. It is 0 until then.");
        for (const auto& [k, v] : were)
            if (k == id) box->setValue(v);
        connect(box, &QDoubleSpinBox::valueChanged, this, [this, id = id](double v) {
            if (playback_) playback_->setParameter(id, float(v));
        });
        form_->addRow("Parameter " + QString::fromStdString(name), box);
        parameters_.append({id, box});
    }
    setObject(object_);
}

void MusicPlayer::setParameter(uint32_t parameter, double value) {
    for (const auto& [id, box] : parameters_)
        if (id == parameter) box->setValue(value);
}

uint32_t MusicPlayer::cue() const { return object_.kind == FmodPlace::Theme ? kTheme | uint32_t(object_.index) : uint32_t(object_.index); }

void MusicPlayer::setObject(const FmodPlace& place) {
    object_ = place;
    const bool can = place.kind == FmodPlace::Theme || place.kind == FmodPlace::Cue;
    for (auto* b : {begin_, end_, prompt_}) b->setEnabled(can);
    update();
}

void MusicPlayer::ready() {
    if (!music_) {
        auto m = std::make_shared<FdpMusic>(doc_.music());
        if (m->scenes.empty()) m->scenes.push_back({1, {}});
        for (const auto& t : m->themes) m->scenes[0].cue_instances.push_back({kTheme | t.thmd.theme_id, t.thmd.theme_id});
        music_ = m;
    }
    if (!playback_) {
        emit starting();
        auto engine = std::make_shared<std::mt19937>(std::random_device{}());
        playback_ = std::make_shared<MusicPlayback>(music_, Player::rate(), [engine] { return std::uniform_real_distribution<double>(0, 1)(*engine); });
        for (const auto& [id, box] : parameters_) playback_->setParameter(id, float(box->value()));
        missing_->hide();
        missing_->clear();
    }
    // All that can play from here on, before it is asked for.
    const uint32_t theme = object_.kind == FmodPlace::Theme ? uint32_t(object_.index) : fdp_cue_theme(*music_, uint32_t(object_.index));
    MusicSounds sounds;
    QStringList missing;
    for (const uint32_t id : segmentsFrom(*music_, theme)) {
        const auto* s = fdp_segment(*music_, id);
        if (!s) continue;
        for (const auto& f : s->samples) try {
                sounds[{f.bank_name, f.index}] = doc_.banks().sound(f.bank_name, f.index);
            } catch (const std::exception& e) {
                if (const QString why = QString::fromUtf8(e.what()); !missing.contains(why)) missing << why;
            }
    }
    playback_->addSounds(sounds);
    if (!missing.isEmpty()) {
        missing_->setText("Missing: " + missing.join("; "));
        missing_->show();
    }
}

void MusicPlayer::begin() {
    if (!begin_->isEnabled()) return;
    const bool fresh = !playback_;
    try {
        ready();
        playback_->beginCue(cue());
        if (fresh) player_.play(playback_);
    } catch (const std::exception& e) {
        const QString why = QString::fromUtf8(e.what());
        stop();
        emit failed(why);
        return;
    }
    timer_.start();
    update();
}

void MusicPlayer::end() {
    if (playback_) playback_->endCue(cue());
    update();
}

void MusicPlayer::prompt() {
    if (!prompt_->isEnabled()) return;
    const bool fresh = !playback_;
    try {
        ready();
        playback_->promptCue(cue());
        if (fresh) player_.play(playback_);
    } catch (const std::exception& e) {
        const QString why = QString::fromUtf8(e.what());
        stop();
        emit failed(why);
        return;
    }
    timer_.start();
    update();
}

void MusicPlayer::stop() {
    timer_.stop();
    if (playback_) player_.stop();
    playback_.reset();
    update();
}

void MusicPlayer::update() {
    stop_->setEnabled(playback_ != nullptr);
    if (!playback_) {
        end_->setEnabled(false);
        const auto* theme = object_.kind == FmodPlace::Theme ? fdp_theme(doc_.music(), uint32_t(object_.index))
                          : object_.kind == FmodPlace::Cue ? fdp_theme(doc_.music(), fdp_cue_theme(doc_.music(), uint32_t(object_.index))) : nullptr;
        state_->setText(object_.kind != FmodPlace::Theme && object_.kind != FmodPlace::Cue ? QString("Select a cue or a theme to play it.")
                        : !theme ? QString("The cue plays no theme. Links and start segments can ask whether it is active.")
                        : theme->thmd.start_sequence_ids.empty() ? QString("The theme has no start segment, so it is silent.") : QString());
        emit nowPlaying({}, 0);
        return;
    }
    player_.poll();
    const auto s = playback_->state();
    const auto name = [&](uint32_t c) { return c & kTheme ? "theme " + themeName(doc_.music(), c & ~kTheme) : cueName(doc_.music(), c); };
    QStringList lines, cues;
    std::map<uint32_t, double> now;
    uint32_t link = 0;
    for (const auto& p : s.playing) {
        QString t = QString("%1%2: %3 of %4").arg(p.concurrent ? "beside it, " : "", segmentName(doc_.music(), p.segment), seconds(p.seconds), seconds(p.length));
        if (p.volume < 1) t += QString(", at %1 %").arg(int(p.volume * 100));
        if (p.next) t += QString(", then %1 in %2").arg(segmentName(doc_.music(), p.next), seconds(p.nextIn));
        lines << t;
        now[p.segment] = p.length > 0 ? p.seconds / p.length : 0;
        if (!p.concurrent && p.next) link = p.link;
    }
    if (s.playing.empty()) lines << "Silence";
    if (s.waiting) lines << "Waiting to begin: theme " + themeName(doc_.music(), s.waiting);
    for (const uint32_t c : s.cues) cues << name(c);
    lines << (cues.isEmpty() ? QString("No active cue: the music goes on to its conclusion.") : "Active: " + cues.join(", "));
    state_->setText(lines.join("\n"));
    const bool can = object_.kind == FmodPlace::Theme || object_.kind == FmodPlace::Cue;
    end_->setEnabled(can && std::find(s.cues.begin(), s.cues.end(), cue()) != s.cues.end());
    emit nowPlaying(now, link);
}

} // namespace audio_editor
