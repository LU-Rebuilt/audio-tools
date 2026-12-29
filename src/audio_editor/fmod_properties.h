#pragma once
// The settings of an FMOD project's objects, with the names and units of FMOD Designer.

#include "fmod_settings.h"

#include "fmod/diff/fmod_diff.h"

#include <QList>
#include <QString>

namespace audio_editor {

struct Property {
    QString name, value;
    QList<Property> children;
    const Setting* setting = nullptr;  // how to change it, if it can be
    int part = -1, sound = -1;         // of FmodObject
    QString object = {};               // the kind of object that this entry stands for, if any; or what a double click asks for
    int effect = -1;                   // the envelope of one
    int kind = 0, id = 0;              // FmodPlace of another object that this entry and those in it are about
};

// Everything lu-assets' fmod_tree() has about the object. Numbers that Designer has no setting
// for are in a last child, "As stored in the file".
Property describe(const lu::assets::FmodNode& node);

// A value of fmod_tree() as describe() shows it.
QString shownValue(const QString& kind, const QString& field, const QString& value);

// fmod_diff()'s changes with Designer's names and units. Minor are the numbers that describe()
// puts under "As stored in the file": what they mean is listed as a change of its own.
struct ShownChange {
    QString object, setting, before, after;
    bool minor = false;
};
QList<ShownChange> shownChanges(const std::vector<lu::assets::FmodChange>& changes);

} // namespace audio_editor
