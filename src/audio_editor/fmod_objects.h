#pragma once
// Creating, copying, renaming, moving and deleting the objects of an FMOD project. Each function
// is one step to undo, and throws std::runtime_error with the reason when it cannot be done.
// New objects have FMOD Designer's defaults (lu-assets' fev_edit.h says where they are from).
//
// Places are those before the call. The objects that the others point to by number or name
// (sound definitions, samples, parameters, categories) take these along.

#include "fmod_document.h"

namespace audio_editor {

// What is wrong with a new name, or nothing. Names are part of paths, which "/" separates.
QString wrongName(const QString& name);

// ── event groups and events ─────────────────────────────────────────────────

// `parent` -1: at the top. A new or moved object comes last in its group.
void createGroup(FmodDocument& doc, int parent, const QString& name);
void renameGroup(FmodDocument& doc, int group, const QString& name);
void duplicateGroup(FmodDocument& doc, int group);
void moveGroup(FmodDocument& doc, int group, int parent);
void deleteGroup(FmodDocument& doc, int group);

// A simple event plays one sound definition; definition -1: a multi-track event with an empty layer.
// It gets the category that most events around it have, never "master": one event there and the
// game has no sound at all (lu-assets' fev_game_check.h). The same goes for copies of events in
// "master". Without another category these functions refuse, see hasCategory().
void createEvent(FmodDocument& doc, int group, const QString& name, int definition);
void renameEvent(FmodDocument& doc, int event, const QString& name);
void duplicateEvent(FmodDocument& doc, int event);
void moveEvents(FmodDocument& doc, const QList<int>& events, int group);
void deleteEvents(FmodDocument& doc, const QList<int>& events);
// Up or down in the list they are in: an event, group, category, or a part of an event or sound definition.
bool canMoveBy(const FmodDocument& doc, const FmodPlace& place, const QString& kind, int effect, int by);
void moveBy(FmodDocument& doc, const FmodPlace& place, const QString& kind, int effect, int by);

void setCategory(FmodDocument& doc, const QList<int>& events, int category);  // not "master"
// Of an event or a group.
void setUserProperties(FmodDocument& doc, const FmodPlace& place, const std::vector<lu::assets::FevUserProperty>& properties);

// ── the parts of an event ───────────────────────────────────────────────────

void createParameter(FmodDocument& doc, int event, const QString& name);
void renameParameter(FmodDocument& doc, int event, int parameter, const QString& name);
void makePrimary(FmodDocument& doc, int event, int parameter);
void deleteParameter(FmodDocument& doc, int event, int parameter);

void createLayer(FmodDocument& doc, int event);
void duplicateLayer(FmodDocument& doc, int event, int layer);
void deleteLayer(FmodDocument& doc, int event, int layer);
void setLayerParameter(FmodDocument& doc, int event, int layer, int parameter);  // -1: none

void createSound(FmodDocument& doc, int event, int layer, int definition);
void duplicateSound(FmodDocument& doc, int event, int layer, int sound);
void moveSound(FmodDocument& doc, int event, int layer, int sound, int toLayer);
void setSoundDefinition(FmodDocument& doc, int event, int layer, int sound, int definition);
void deleteSound(FmodDocument& doc, int event, int layer, int sound);

// `type`: place in fev_effect_types(). `envelope`: any one of the effect's.
void createEffect(FmodDocument& doc, int event, int layer, int type, int parameter);
void deleteEffect(FmodDocument& doc, int event, int layer, int envelope);
void setEffectParameter(FmodDocument& doc, int event, int layer, int envelope, int parameter);
void setEffectMuted(FmodDocument& doc, int event, int layer, int envelope, bool muted);
void setCurve(FmodDocument& doc, int event, int layer, int envelope, const std::vector<lu::assets::FevEffectEnvelopePoint>& points);
// Whether a frequency's curve goes evenly from the lowest to the highest, or by octaves.
void setCurveScale(FmodDocument& doc, int event, int layer, int envelope, bool octaves);
// Why the layers of an event cannot have an effect of this type, or nothing.
QString wrongEffect(const lu::assets::FevEvent& event, int type);
// Why this program does not change a curve, or nothing.
QString fixedCurve(const FmodDocument& doc, int event, int layer, int envelope);

// ── sound definitions ───────────────────────────────────────────────────────

// Names are whole paths, "/folder/name". A folder is there as long as something is in it.
void createDefinition(FmodDocument& doc, const QString& path, const std::vector<lu::assets::FevWaveform>& waveforms);
void renameDefinition(FmodDocument& doc, int definition, const QString& path);
void duplicateDefinition(FmodDocument& doc, int definition);
void moveDefinitions(FmodDocument& doc, const QList<int>& definitions, const QString& folder);
// "/a/b/" to "/c/": everything in it. Also merges it into a folder that is there.
void renameFolder(FmodDocument& doc, const QString& from, const QString& to);
void deleteDefinitions(FmodDocument& doc, const QList<int>& definitions);
QList<int> definitionsIn(const FmodDocument& doc, const QString& folder);
QStringList definitionUsers(const FmodDocument& doc, const QList<int>& definitions);

void createWaveform(FmodDocument& doc, int definition, const std::string& bank, uint32_t sample);
void createSilence(FmodDocument& doc, int definition);
void createOscillator(FmodDocument& doc, int definition, lu::assets::FevOscillatorType shape, double hertz);
void createProgrammerSound(FmodDocument& doc, int definition);  // the game supplies it
void deleteWaveform(FmodDocument& doc, int definition, int waveform);
// A waveform playing a sample of a bank, with the length and file name the project notes.
lu::assets::FevWaveform waveformFor(FmodDocument& doc, const std::string& bank, uint32_t sample);

// ── categories ──────────────────────────────────────────────────────────────

void createCategory(FmodDocument& doc, int parent, const QString& name);
void renameCategory(FmodDocument& doc, int category, const QString& name);
// Its events get the category `to`, or if that is -1 the one around it, which cannot be "master".
void deleteCategory(FmodDocument& doc, int category, int to = -1);
// The categories that events can be in: all but "master". `but`: without this one and those in it.
QList<int> eventCategories(const FmodDocument& doc, int but = -1);
inline bool hasCategory(const FmodDocument& doc) { return !eventCategories(doc).isEmpty(); }
// The one that most events have, of these.
int usualCategory(const FmodDocument& doc, const QList<int>& of);
bool inMaster(const FmodDocument& doc, int event);
// "master" and "music" have to stay as they are: FMOD Designer does not let go of them either.
bool isFixedCategory(const FmodDocument& doc, int category);
QStringList categoryUsers(const FmodDocument& doc, int category);

// ── reverb definitions ──────────────────────────────────────────────────────

// `preset`: place in fev_reverb_presets().
void createReverb(FmodDocument& doc, const QString& name, int preset);
void renameReverb(FmodDocument& doc, int reverb, const QString& name);
void duplicateReverb(FmodDocument& doc, int reverb);
void setReverbPreset(FmodDocument& doc, int reverb, int preset);  // its settings; it keeps its name
void deleteReverb(FmodDocument& doc, int reverb);

// ── banks and samples ───────────────────────────────────────────────────────

// A sound for a new sample, before it is put in.
struct SoundAddition {
    std::string bank;
    bool newBank = false;
    lu::assets::FevBankLoadMode mode = lu::assets::FevBankLoadMode::DECOMPRESS_INTO_MEMORY;  // of a new bank
    QString name, file;           // the sample's name, the file's
    std::string source;           // what the project notes as its file
    lu::assets::FsbSound sound;
    bool wholeBank = false;       // as SoundSwap's
    uint64_t bankBefore = 0, bankAfter = 0;
    QStringList notes;
};
// `encoding`: with ffmpeg, as the bank's other samples; see sound_encoder.h.
SoundAddition planAddition(FmodDocument& doc, const std::string& bank, const QString& file, const QString& shownName = {});
SoundAddition planBank(FmodDocument& doc, const QString& name, lu::assets::FevBankLoadMode mode, const QString& file, const QString& shownName = {});
// `definition`: the path of a new sound definition that plays it; empty for none.
void addSound(FmodDocument& doc, const SoundAddition& addition, const QString& definition);
// Only one that nothing plays, and not a bank's last one.
void deleteSample(FmodDocument& doc, const std::string& bank, uint32_t sample);
// Takes a bank that nothing uses out of the project. Its file stays.
void deleteBank(FmodDocument& doc, const std::string& bank);
// Other projects in the folder with the same bank: they number its samples as they are now.
QStringList projectsWithBank(const FmodDocument& doc, const std::string& bank);

} // namespace audio_editor
