#pragma once
// Listening to a project's interactive music: cues begin and end, parameters change, and the
// panel says what plays and what comes next.

#include "fmod_document.h"
#include "music_playback.h"
#include "player.h"

#include <QGroupBox>
#include <QTimer>

class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QPushButton;

namespace audio_editor {

class MusicPlayer : public QGroupBox {
    Q_OBJECT
public:
    MusicPlayer(FmodDocument& document, Player& player, QWidget* parent = nullptr);
    ~MusicPlayer() override;

    // The cue or theme that the buttons are for; a theme plays as a cue of its own would.
    void setObject(const FmodPlace& place);
    void begin();
    void end();
    void prompt();
    void stop();
    bool playing() const { return playback_ != nullptr; }
    MusicPlayback* playback() const { return playback_.get(); }
    void setParameter(uint32_t parameter, double value);
    void documentChanged();  // starts over with the next play

signals:
    void starting();         // before anything sounds: other sounds have to stop
    void failed(const QString& why);
    void nowPlaying(const std::map<uint32_t, double>& segments, uint32_t link);

private:
    uint32_t cue() const;
    void ready();
    void update();

    FmodDocument& doc_;
    Player& player_;
    FmodPlace object_;
    std::shared_ptr<const lu::assets::FdpMusic> music_;  // with a cue for each theme
    std::shared_ptr<MusicPlayback> playback_;
    QPushButton *begin_, *end_, *prompt_, *stop_;
    QFormLayout* form_;
    QList<QPair<uint32_t, QDoubleSpinBox*>> parameters_;
    QLabel *state_, *missing_;
    QTimer timer_;
};

} // namespace audio_editor
