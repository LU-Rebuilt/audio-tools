#pragma once
// What the game would make of a project: lu-assets' fev_game_check.h says how it finds events.

#include "fmod_document.h"

#include "fmod/fev/fev_game_check.h"

namespace audio_editor {

// The other projects that the game loads along with this one: those in its folder, or in all of
// NDAudio when it is in there. Not the copies that saving made, nor the same speech in another
// language. Files that did not change since the last time are not read again.
struct ProjectsBeside {
    std::vector<lu::assets::FevLoadedBeside> projects;  // named by their place in the folder
    QStringList broken;                                 // cannot be read, with the reason
};
ProjectsBeside projectsBeside(const QString& path);

struct GameProblem {
    QString text;
    QStringList where;
    bool silence = true;  // of all of the game's sounds; else it is only a risk
};
struct GameCheck {
    QList<GameProblem> problems;
    int events = 0, beside = 0;  // looked at
};
// `path`: where the project is or goes; empty for nowhere.
GameCheck gameCheck(const lu::assets::FevFile& project, const QString& path);

} // namespace audio_editor
