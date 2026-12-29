#pragma once
// What became of an FMOD project's objects since the file was read: which are new, gone, have
// another name or another place, and which settings of the others changed.

#include "fmod_properties.h"

#include "fmod/fev/fev_types.h"

namespace audio_editor {

struct ObjectChange {
    enum Type { Created, Deleted, Renamed, Moved } type = Created;
    QString kind, object;   // "event", its path (of a new one: the new path)
    QString before, after;  // names or paths
};
QString wordFor(ObjectChange::Type type);

struct ProjectChanges {
    QList<ObjectChange> objects;
    QList<ShownChange> settings;  // of objects that both have, under their new names
};

// Events are the same when they have the same GUID. Groups are recognized by their events, sound
// definitions by their sounds or settings, the others by what they hold and where they are.
ProjectChanges projectChanges(const lu::assets::FevFile& before, const lu::assets::FevFile& after);

} // namespace audio_editor
