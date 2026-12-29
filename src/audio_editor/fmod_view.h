#pragma once
// An FMOD project: its objects in a tree, their settings to change, and playing them.

#include "document_view.h"
#include "event_playback.h"
#include "fmod_document.h"
#include "fmod_properties.h"

#include "fmod/diff/fmod_diff.h"

#include <QTimer>

#include <functional>

class QCheckBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QTreeWidget;
class QTreeWidgetItem;

namespace audio_editor {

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

    QTreeWidget* tree() const { return tree_; }
    void replaceSound();
    void exportSound();

    // The questions, so that tests can answer them.
    std::function<QString()> askSound;                          // a sound file to read
    std::function<QString(const QString& name)> askExport;      // where to write one
    std::function<bool(const SoundSwap&)> askSwap;
    std::function<bool(const QString& to, bool& allBanks)> askReview;

private:
    // What an entry of the tree plays.
    enum class Plays { Nothing, Event, Definition, Segment, Sample };
    QTreeWidgetItem* entry(QTreeWidgetItem* parent, const QString& text, const lu::assets::FmodNode* node = nullptr,
                           Plays plays = Plays::Nothing, int index = 0);
    void addGroup(QTreeWidgetItem* parent, const lu::assets::FevEventGroup& group, const lu::assets::FmodNode& node);
    void addCategory(QTreeWidgetItem* parent, const lu::assets::FmodNode& node);
    void addMusic(const lu::assets::FmodNode& node);
    void fill();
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
    struct Slider { int parameter; QSlider* slider; QLabel* text; };  // parameter -1: the distance

    FmodDocument& doc_;
    lu::assets::FmodNode root_;
    std::vector<const lu::assets::FevEvent*> events_;
    std::vector<Sample> samples_;

    QLineEdit* search_;
    QTreeWidget* tree_;
    QLabel* found_;
    QLabel* unsaved_;
    QLabel* title_;
    QWidget* listen_;
    QPushButton* play_;
    QPushButton* keyOff_;
    QCheckBox* loop_;
    QLabel* state_;
    QLabel* notes_;
    QFormLayout* sliderForm_;
    QTreeWidget* properties_;
    QLabel* hint_;
    QWidget* sampleButtons_;
    QPushButton* replace_;
    QPushButton* export_;
    QList<QPair<QTreeWidgetItem*, std::string>> banks_;
    bool allBanks_ = false, refreshing_ = false;
    int categories_ = 0;
    QTimer refresh_;
    std::vector<Slider> sliders_;
    std::shared_ptr<const EventPlan> shown_;
    std::shared_ptr<EventPlayback> playback_;
    std::shared_ptr<PlayLists> lists_ = std::make_shared<PlayLists>();
    QTimer timer_;
};

} // namespace audio_editor
