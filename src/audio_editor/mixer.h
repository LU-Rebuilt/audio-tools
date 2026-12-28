#pragma once
// Plays one sequence into a buffer. No sound device, so it can be tested.

#include "audio_source.h"
#include "seq_timing.h"
#include "sound_file.h"

#include <mutex>
#include <optional>

namespace audio_editor {

class Mixer : public AudioSource {
public:
    explicit Mixer(uint32_t rate) : rate_(rate) {}

    struct State {
        bool playing = false;
        int number = 0;       // of the pass, from 1
        double seconds = 0;   // since the pass began
        Pass pass;
    };

    void play(std::shared_ptr<const Pcm> sound, const lu::assets::SeqFile& file, Random random);
    void stop();
    // Later changes to the file: the cones at once, the rest from the next pass on.
    void update(const lu::assets::SeqFile& file);
    void setDistance(std::optional<double> distance);  // nothing: as if standing next to it
    void setVolume(double volume);
    State state() const;

    void render(float* stereo, size_t frames) override;
    bool playing() const override { return state().playing; }

private:
    void begin();
    double target() const;

    mutable std::mutex mutex_;
    const uint32_t rate_;
    std::shared_ptr<const Pcm> sound_;
    lu::assets::SeqFile file_;
    Random random_;
    std::optional<double> distance_;
    double volume_ = 1;
    bool playing_ = false;
    int number_ = 0;
    Pass pass_;
    uint64_t elapsed_ = 0, wait_ = 0, pause_ = 0;  // output frames
    double position_ = 0;  // in the sound, in its frames
    double gain_ = 0;      // follows target() without clicks
};

} // namespace audio_editor
