#pragma once
// When and how loud a sequence plays: plain numbers, no sound output.
//
// The files hold amounts, not rules. Only this is certain, because the shipped lengths add up
// that way: the start time is a wait before the sound. The rest is our choice:
//   - "random" is up to that many percent more or less, drawn again for every pass;
//   - a loop waits after the end of the sound: the restart time, plus 0 to the random time;
//   - between the inner and the outer cone the volume falls in a straight line;
//   - the volume stays between 0 and 100 %, the frequency at 1 % or more.

#include "netdevil/audio/seq/seq_types.h"

#include <functional>

namespace audio_editor {

using Random = std::function<double()>;  // 0 to 1

// One time through the sequence. Times in seconds.
struct Pass {
    double wait = 0;      // silence before the sound
    double sound = 0;     // how long the sound is heard, at this frequency
    double pause = 0;     // silence before the next pass; 0 unless it loops
    double rate = 1;      // of the sound's own frequency
    double volume = 1;
    double total() const { return wait + sound + pause; }
};

// `duration` is the sound's own. The file has to have a sound.
Pass planPass(const lu::assets::SeqFile& file, double duration, const Random& random);

// 1 up to the inner cone, 0 from the outer one on.
double distanceVolume(const lu::assets::SeqFile& file, double distance);

// The length that the shipped files have for a sound: with the wait before it, rounded down to
// 1/100 s. (For stereo sounds many of them have twice that; we do not copy that.)
float lengthFor(double startTime, double duration);

} // namespace audio_editor
