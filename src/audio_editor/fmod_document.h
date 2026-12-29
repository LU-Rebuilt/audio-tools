#pragma once
// An FMOD project as the game has it: a .fev with its .fsb banks beside it.

#include "document.h"
#include "fmod_settings.h"
#include "fsb_banks.h"

#include "fmod/diff/fmod_diff.h"
#include "fmod/fdp/fdp_music.h"
#include "fmod/fev/fev_types.h"
#include "fmod/fsb/fsb_swap.h"

#include <QStringList>

#include <functional>

namespace audio_editor {

// An object of the project by its place, counted through all groups or categories in the order
// of the file. `part` and `sound` are FmodObject's. Groups count with the one around them first.
// Those of the interactive music have their number in the file for a place, which stays the same.
struct FmodPlace {
    enum Kind { Nothing, Event, Category, Definition, Group, Bank, Reverb, Music, Cue, Theme, Segment, Link, MusicParameter, Timeline, Scene } kind = Nothing;
    int index = 0;
    int part = -1, sound = -1;
    bool operator==(const FmodPlace&) const = default;
    bool ofMusic() const { return kind >= Music; }
};

// Another sound for a sample, before it is put in.
struct SoundSwap {
    std::string bank;
    uint32_t index = 0;
    QString name, file;               // the sample's, the new sound's
    lu::assets::FsbSound sound;
    // 16-bit PCM for a bank of MPEG: FMOD cannot play both in one, so all its samples become PCM.
    bool wholeBank = false;
    uint64_t bankBefore = 0, bankAfter = 0;  // bytes of audio
    QStringList differences, notes;
    QStringList users;                // what plays the sample
};

struct SavedFile {
    QString from, to;         // from: where a bank is now
    std::string bank;         // empty: the project
    bool exists = false;      // it is overwritten
    QString backup;           // the copy made of the old one first, unless there is one already
};

class FmodDocument : public Document {
    Q_OBJECT
public:
    static std::unique_ptr<FmodDocument> open(const QString& path);

    const lu::assets::FevFile& fev() const { return fev_; }
    const lu::assets::FdpMusic& music() const { return music_; }
    // The length FMOD Designer gives a segment: its longest file's, rounded to whole beats.
    // Throws std::runtime_error when a bank is missing.
    float segmentLength(const lu::assets::FdpMusicSegment& segment);
    FsbBanks& banks() { return banks_; }

    // The play mode by its meaning; newer files number them differently. Nothing for one that
    // only newer versions of FMOD have.
    std::optional<lu::assets::FevPlayMode> playMode(const lu::assets::FevSoundDefinitionConfig& config) const;

    // A setting's value as stored; nothing if this file does not have it, or cannot change it.
    std::optional<double> value(const FmodPlace& place, const Setting& setting) const;
    // The same value for all these objects, as one step to undo. Nothing else changes: sound
    // definitions that share their settings with others get their own. Returns what is wrong
    // with the value, and then does nothing.
    QString set(const QList<FmodPlace>& places, const Setting& setting, double stored);

    // Creates, deletes, moves or renames objects, as one step to undo (fmod_objects.h has the
    // operations). `change` gets a copy of the project and can change banks(); then the counts
    // and tables of the file are brought in line. It returns the object to show afterwards.
    // `before`: the one to show after undo. When it throws, nothing changes.
    using Change = std::function<FmodPlace(lu::assets::FevFile&)>;
    using Samples = std::vector<std::tuple<std::string, uint32_t, BankSample>>;  // bank, place
    // `samples` are put in first, for those at their places.
    void edit(const QString& what, const FmodPlace& before, const Change& change, const Samples& samples = {});
    // Counts up when places can have changed. shown() is the object the last such step was about.
    int structure() const { return structure_; }
    FmodPlace shown() const { return focus_; }

    size_t eventCount() const { return events_.size(); }
    const lu::assets::FevEvent& event(int index) const { return *events_.at(size_t(index)); }
    QString eventPath(int index) const { return eventPaths_.at(size_t(index)); }
    size_t groupCount() const { return groups_.size(); }
    const lu::assets::FevEventGroup& group(int index) const { return *groups_.at(size_t(index)); }
    QString groupPath(int index) const { return groupPaths_.at(size_t(index)); }
    size_t categoryCount() const { return categories_.size(); }
    const lu::assets::FevEventCategory& category(int index) const { return *categories_.at(size_t(index)); }
    // As events name it: "SFX/Creatures"; the first one is "master".
    QString categoryPath(int index) const { return categoryPaths_.at(size_t(index)); }

    // Reads a sound file for a sample. MPEG audio stays as it is when the bank can have it,
    // everything else becomes 16-bit PCM. Throws std::exception with the reason.
    // `shownName`: when `file` was made from another one.
    SoundSwap planSwap(const std::string& bank, uint32_t index, const QString& file, const QString& shownName = {});
    void swap(const SoundSwap& swap);
    // All other MPEG samples of a bank as 16-bit PCM.
    Samples asPcm(const std::string& bank, std::optional<uint32_t> but = {});
    // The events, sound definitions and music segments that play a sample.
    QStringList users(const std::string& bank, uint32_t index);

    // A sample as a .wav file can hold it: as long as its source was, with a loop marked there.
    Pcm16 exportSample(const std::string& bank, uint32_t index);

    // What differs from the files, for people to read.
    std::vector<lu::assets::FmodChange> changes() const;
    struct SampleChange { std::string bank; uint32_t index; lu::assets::FsbSampleHeader before, after; bool reencoded; };
    std::vector<SampleChange> sampleChanges() const;
    lu::assets::FevFile savedProject() const;  // as the file has it
    bool projectChanged() const { return bytes() != saved_; }

    // The files that save() would write. In another folder the banks that did not change stay
    // where they are, unless `allBanks`.
    QList<SavedFile> filesToSave(const QString& to, bool allBanks = false) const;
    void saveProject(const QString& to, bool allBanks);
    void save(const QString& to) override { saveProject(to, false); }

    QByteArray bytes() const override;  // of the .fev
    QString saveFilter() const override { return "FMOD project (*.fev)"; }
    QString suffix() const override { return "fev"; }
    std::unique_ptr<Document> duplicate() const override;

signals:
    void contentsChanged();  // by an edit, undo or redo

private:
    friend class FmodEdit;
    friend class StructureEdit;
    struct Pieces;
    struct State;
    FmodDocument(const QString& path, lu::assets::FevFile fev, FsbBanks banks, const QByteArray& saved);
    void put(const Pieces& pieces);
    void put(const State& state);
    void listObjects();
    void readMusic();
    FmodObject object(const FmodPlace& place) const;
    static FmodObject object(const FmodPlace& place, lu::assets::FdpMusic& music);
    QString setMusic(const QList<FmodPlace>& places, const Setting& setting, double stored);

    lu::assets::FevFile fev_;
    lu::assets::FdpMusic music_;
    FsbBanks banks_;
    QByteArray saved_;  // the .fev as the file has it
    std::vector<lu::assets::FevEvent*> events_;
    std::vector<QString> eventPaths_;
    std::vector<lu::assets::FevEventGroup*> groups_;
    std::vector<QString> groupPaths_;
    std::vector<lu::assets::FevEventCategory*> categories_;
    std::vector<QString> categoryPaths_;
    int structure_ = 0;
    FmodPlace focus_;
};

// A sound file as a bank can store it: MPEG as it is if `plays` says the bank can have it, else
// 16-bit PCM. Says in `notes` what was done. Throws std::exception with the reason.
lu::assets::FsbSound soundFor(const QString& file, const QString& shownName, const std::function<bool(const lu::assets::FsbSound&)>& plays,
                              QStringList& notes);

// Whether a folder belongs to an installed game, so that files in it are not overwritten by accident.
bool inGameFolder(const QString& path);

// A sample's encoding, length, frequency and channels in one line.
QString describeSample(const lu::assets::FsbSampleHeader& header);

} // namespace audio_editor
