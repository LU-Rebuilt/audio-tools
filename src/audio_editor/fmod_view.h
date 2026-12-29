#pragma once
// An FMOD project: its objects in a tree, their settings to change, and playing them.

#include "document_view.h"
#include "event_playback.h"
#include "fmod_document.h"
#include "fmod_properties.h"
#include "fmod_questions.h"
#include "game_check.h"

#include "fmod/diff/fmod_diff.h"

#include <QTemporaryFile>
#include <QTimer>

#include <functional>

class QCheckBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QTreeWidget;
class QTreeWidgetItem;
class QScrollArea;

namespace audio_editor {

class MusicMap;
class MusicPlayer;

class FmodView : public DocumentView {
    Q_OBJECT
public:
    FmodView(std::unique_ptr<FmodDocument> document, Services& services);
    ~FmodView() override;

    void play() override;
    void stop() override;
    void soundsChanged() override {}  // its sounds are in its banks

    bool confirmSave(const QString& path) override;
    void save(const QString& path) override;
    bool canCheck() const override { return true; }
    void check() override;

    QTreeWidget* tree() const { return tree_; }
    MusicMap* map() const { return map_; }
    MusicPlayer* music() const { return music_; }
    void replaceSound();
    void exportSound();

    // The questions, so that tests can answer them.
    std::function<QString()> askSound;                          // a sound file to read
    std::function<QString(const QString& name)> askExport;      // where to write one
    std::function<bool(const SoundSwap&)> askSwap;
    std::function<bool(const QString& to, bool& allBanks)> askReview;
    std::function<bool(const GameCheck&, bool saving)> askCheck;  // what the game would trip over
    std::function<std::optional<QString>(const QString& title, const QString& label, const QString& now, const QString& note)> askName;
    std::function<int(const QString& title, const QString& label, const QStringList& list, int now)> askChoice;
    std::function<bool(const QString& title, const QString& text, const QStringList& list, const QString& button)> askWarning;
    std::function<std::optional<std::vector<lu::assets::FdpMusicCondition>>(const QString& title, const lu::assets::FdpMusic& music, const std::vector<lu::assets::FdpMusicCondition>& now)> askCondition;
    std::function<std::optional<uint32_t>(const QString& title, int beats, uint32_t now)> askSteps;
    std::function<std::optional<std::vector<lu::assets::FevUserProperty>>(const QString& title, const std::vector<lu::assets::FevUserProperty>& now)> askUserProperties;
    std::function<std::optional<std::vector<lu::assets::FevEffectEnvelopePoint>>(const CurveQuestion&)> askCurve;
    std::function<Encode(const QString& file, const QString& bank, MpegSettings&)> askEncoding;
    std::function<bool(BankQuestion&)> askBank;
    std::function<bool(const SoundAddition&, QString& definition)> askAddition;
    QString ffmpeg = findFfmpeg();  // empty: not installed

    // What can be done with an entry of the project's tree or of the list of settings. One
    // without a text is a line between others.
    struct Action { QString text; std::function<void()> run; bool enabled = true; };
    QList<Action> actions(const QTreeWidgetItem* item);

private:
    // Data of the entries. Those of the settings have the last three too.
    enum Role { kNode = Qt::UserRole, kPlays, kIndex, kPlace, kKey, kFolder, kBank, kKind, kEffect };
    // What an entry of the tree plays.
    enum class Plays { Nothing, Event, Definition, Segment, Sample };
    QTreeWidgetItem* entry(QTreeWidgetItem* parent, const QString& text, const lu::assets::FmodNode* node = nullptr,
                           Plays plays = Plays::Nothing, int index = 0);
    void addGroup(QTreeWidgetItem* parent, const lu::assets::FevEventGroup& group, const lu::assets::FmodNode& node);
    void addCategory(QTreeWidgetItem* parent, const lu::assets::FmodNode& node);
    void addMusic(const lu::assets::FmodNode& node);
    void fill();
    void rebuild();
    void offer(QTreeWidget* tree, const QPoint& at);
    void attempt(const std::function<void()>& run);
    QList<Action> projectActions(const QTreeWidgetItem* item);
    QList<Action> partActions(const FmodPlace& place, const QString& kind, int effect);
    // music_view.cpp
    void musicProperties(const FmodPlace& place, QList<Property>& list) const;
    void showMusic(const FmodPlace& place);
    void pick(const FmodPlace& place);
    int chooseSample(const QString& title, std::string& bank, uint32_t& sample);  // -1: none
    void askMusic(const FmodPlace& place, const QString& what);
    QList<Action> musicActions(const FmodPlace& place);
    void playSound();  // not the music
    void stopSound();
    void editCurve(const FmodPlace& place, int effect);
    QList<int> selectedEvents() const;
    void chooseCategory(const QList<int>& events);
    // Whether there is a category that events can be in; offers to create one.
    bool needCategory();
    void removeCategory(int category);
    void editUserProperties(const FmodPlace& place);
    void addSound(const std::string& bank);
    void addBank();
    // The file to read for a bank: this one, or one made of it. Empty: the user does not want to.
    QString encoded(const QString& file, const std::string& bank, std::unique_ptr<QTemporaryFile>& made);
    QStringList groupPaths() const;
    QStringList definitionPaths() const;
    int chooseDefinition(const QString& title, int now = -1);
    void search(const QString& text);
    void show(QTreeWidgetItem* item);
    std::shared_ptr<const EventPlan> plan(Sounds sounds);
    void buildSliders(const EventPlan& plan);
    void setParameters();
    void updateState();
    void addProperties(QTreeWidgetItem* parent, const QList<Property>& list, const FmodPlace& place);
    void refresh();
    void markFiles();
    void change(QTreeWidgetItem* item, double stored);
    FmodPlace place(const QTreeWidgetItem* item) const;
    // The entries that a change is for: the current one, and all others selected of its kind.
    QList<FmodPlace> places() const;

    struct Sample { std::string bank; uint32_t index; uint32_t ms; int definition = -1, waveform = -1; };
    struct Slider { int parameter; QSlider* slider; QLabel* text; };  // of a parameter, or one of these
    static constexpr int kDistance = -1, kDirection = -2;

    FmodDocument& doc_;
    lu::assets::FmodNode root_;
    std::vector<const lu::assets::FevEvent*> events_;
    std::vector<Sample> samples_;

    QLineEdit* search_;
    QTreeWidget* tree_;
    QLabel* found_;
    QLabel* unsaved_;
    QLabel* title_;
    QGroupBox* listen_;
    QPushButton* play_;
    QPushButton* keyOff_;
    QCheckBox* loop_;
    QLabel* state_;
    QLabel* notes_;
    QScrollArea* noteArea_;
    QScrollArea* mapArea_;
    MusicMap* map_;
    MusicPlayer* music_;
    bool mapStale_ = false;
    QFormLayout* sliderForm_;
    QTreeWidget* properties_;
    QLabel* hint_;
    QWidget* sampleButtons_;
    QPushButton* replace_;
    QPushButton* export_;
    QPushButton* edit_;
    QList<QPair<QTreeWidgetItem*, std::string>> banks_;
    bool allBanks_ = false, refreshing_ = false;
    int categories_ = 0, groups_ = 0, structure_ = 0;
    QTimer refresh_;
    std::vector<Slider> sliders_;
    std::shared_ptr<const EventPlan> shown_;
    std::shared_ptr<EventPlayback> playback_;
    std::shared_ptr<PlayLists> lists_ = std::make_shared<PlayLists>();
    QTimer timer_;
};

} // namespace audio_editor
