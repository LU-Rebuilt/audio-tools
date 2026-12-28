#pragma once
#include <cstddef>

namespace audio_editor {

// Something that makes sound: the player's thread asks it for the next piece.
class AudioSource {
public:
    virtual ~AudioSource() = default;
    virtual void render(float* stereo, size_t frames) = 0;  // fills all of it
    virtual bool playing() const = 0;
};

} // namespace audio_editor
