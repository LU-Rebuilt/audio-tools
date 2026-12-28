#pragma once
// The sound device. It is opened at the first play, so the program runs without one.

#include "mixer.h"

namespace audio_editor {

class Player {
public:
    // With LU_AUDIO_OUTPUT=none in the environment everything runs in real time, but silently
    // and without a device: for tests and pictures.
    Player();
    ~Player();

    // Throws std::runtime_error if there is no device.
    void play(std::shared_ptr<const Pcm> sound, const lu::assets::SeqFile& file);
    void stop();
    // Call it now and then: lets go of the device once all is played.
    Mixer::State poll();
    Mixer& mixer() { return mixer_; }

private:
    struct Device;
    Mixer mixer_;
    std::unique_ptr<Device> device_;
};

} // namespace audio_editor
