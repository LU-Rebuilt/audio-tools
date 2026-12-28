#pragma once
// The settings of an FMOD project's objects, with the names and units of FMOD Designer.

#include "fmod/diff/fmod_diff.h"

#include <QList>
#include <QString>

namespace audio_editor {

struct Property {
    QString name, value;
    QList<Property> children;
};

// Everything lu-assets' fmod_tree() has about the object. Numbers that Designer has no setting
// for are in a last child, "As stored in the file".
Property describe(const lu::assets::FmodNode& node);

} // namespace audio_editor
