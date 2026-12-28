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
    void play(std::shared_ptr<AudioSource> source);
    // At once, whatever plays.
    void stop();
    void setVolume(double volume);  // for everything
    static uint32_t rate();
    // Call it now and then: lets go of the device once all is played. The state is that of the
    // mixer; other sources have one of their own.
    Mixer::State poll();
    Mixer& mixer() { return mixer_; }

private:
    struct Device;
    struct Output;
    void start();
    Mixer mixer_;
    std::unique_ptr<Output> output_;
    std::unique_ptr<Device> device_;
};

} // namespace audio_editor
