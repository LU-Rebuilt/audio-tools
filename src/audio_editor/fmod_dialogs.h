#pragma once
// The questions about an FMOD project: another sound for a sample, and what is about to be saved.

#include "fmod_document.h"

class QWidget;

namespace audio_editor {

// True to put the sound in.
bool askSwap(QWidget* parent, const SoundSwap& swap);

// Lists the files and everything that changed. True to save.
bool askReview(QWidget* parent, FmodDocument& document, const QString& to, bool& allBanks);

} // namespace audio_editor
