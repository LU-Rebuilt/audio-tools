#pragma once
// The settings of an FMOD project that can be shown in FMOD Designer's units and changed: where
// each is stored, its unit, and the values it can have.

#include "fmod/fdp/fdp_music.h"
#include "fmod/fev/fev_types.h"

#include <QList>
#include <QPair>
#include <QString>

#include <functional>

namespace audio_editor {

// An object with settings. Parts of it have a place of their own: `part` is a parameter's, a
// layer's or a waveform's, and `sound` a sound's on the layer.
struct FmodObject {
    lu::assets::FevEvent* event = nullptr;
    lu::assets::FevEventCategory* category = nullptr;
    lu::assets::FevSoundDefinition* definition = nullptr;
    lu::assets::FevSoundDefinitionConfig* config = nullptr;  // the definition's
    int part = -1, sound = -1;
    lu::assets::FevReverbDefinition* reverb = nullptr;
    lu::assets::FdpMusic* music = nullptr;                   // for its own settings
    lu::assets::FdpMusicTheme* theme = nullptr;
    lu::assets::FdpMusicSegment* segment = nullptr;
    lu::assets::FdpMusicLink* link = nullptr;
};

enum class Unit { Text, Gain, Loss, Octaves, Decibels, Ms, Seconds, Degrees, Hertz, Millibels, Percent, Choice };

struct Setting {
    QString kind, field;  // of lu-assets' fmod_tree(); a few settings are bits of a field there
    QString name;         // FMOD Designer's
    Unit unit = Unit::Text;
    // What it can be changed to, in the unit shown. Read only without get().
    double lowest = 0, highest = 0;
    bool whole = false;
    QList<QPair<QString, double>> choices;
    std::function<double(const FmodObject&)> get;       // as stored
    std::function<void(const FmodObject&, double)> set;
    QString bitsOf;      // the field of fmod_tree() whose bits it is, when it has no field itself
    uint32_t since = 0;  // the first version of the format that has it

    bool canEdit(uint32_t version) const { return get && version >= since; }

    double shown(double stored) const;
    // The stored value; -infinity decibels, or below the lowest, is silence.
    double stored(double shown) const;
    QString text(double stored) const;
    bool canBeSilent() const { return unit == Unit::Gain || unit == Unit::Loss; }
    QString suffix() const;
};

// Nothing for a field without an entry.
const Setting* findSetting(const QString& kind, const QString& field);
const QList<Setting>& allSettings();

// What is wrong with the object's values as they are together, or nothing.
QString problem(const FmodObject& object);

} // namespace audio_editor
