#include "mixer.h"

#include <algorithm>
#include <cmath>

namespace audio_editor {

void Mixer::play(std::shared_ptr<const Pcm> sound, const lu::assets::SeqFile& file, Random random) {
    std::lock_guard lock(mutex_);
    playing_ = false;
    if (!sound || !sound->frames() || !sound->rate || file.sounds.empty()) return;
    sound_ = std::move(sound);
    file_ = file;
    random_ = std::move(random);
    number_ = 0;
    position_ = 0;
    begin();
    gain_ = target();
    playing_ = true;
}

void Mixer::stop() {
    std::lock_guard lock(mutex_);
    playing_ = false;
}

void Mixer::update(const lu::assets::SeqFile& file) {
    std::lock_guard lock(mutex_);
    if (!file.sounds.empty()) file_ = file;
}

void Mixer::setDistance(std::optional<double> distance) {
    std::lock_guard lock(mutex_);
    distance_ = distance;
}

void Mixer::setVolume(double volume) {
    std::lock_guard lock(mutex_);
    volume_ = volume;
}

Mixer::State Mixer::state() const {
    std::lock_guard lock(mutex_);
    return {playing_, number_, double(elapsed_) / rate_, pass_};
}

void Mixer::begin() {
    pass_ = planPass(file_, sound_->seconds(), random_);
    wait_ = uint64_t(std::llround(pass_.wait * rate_));
    pause_ = uint64_t(std::llround(pass_.pause * rate_));
    elapsed_ = 0;
    ++number_;
}

double Mixer::target() const { return volume_ * (distance_ ? distanceVolume(file_, *distance_) : 1); }

void Mixer::render(float* out, size_t frames) {
    std::lock_guard lock(mutex_);
    std::fill(out, out + frames * 2, 0.0f);
    if (!playing_) return;
    const double goal = target(), follow = 1 - std::exp(-1.0 / (0.01 * rate_));  // about 10 ms
    const size_t count = sound_->frames();
    const float* in = sound_->samples.data();
    double step = pass_.rate * sound_->rate / rate_;
    for (size_t i = 0; i < frames; ++i) {
        gain_ += (goal - gain_) * follow;
        if (position_ >= double(count)) {
            if (!file_.loop) {
                playing_ = false;
                return;
            }
            if (pause_) {
                --pause_;
                ++elapsed_;
                continue;
            }
            // A loop without a pause goes on between two frames, so that no gap is heard.
            position_ = pass_.pause > 0 ? 0 : std::fmod(position_, double(count));
            begin();
            if (wait_) position_ = 0;
            step = pass_.rate * sound_->rate / rate_;
        }
        if (wait_) {
            --wait_;
        } else {
            const size_t a = size_t(position_);
            const float part = float(position_ - double(a));
            const bool seamless = file_.loop && pass_.pause == 0 && pass_.wait == 0;
            for (int c = 0; c < 2; ++c) {
                const float next = a + 1 < count ? in[(a + 1) * 2 + c] : seamless ? in[c] : 0.0f;
                out[i * 2 + c] = float((in[a * 2 + c] + (next - in[a * 2 + c]) * part) * pass_.volume * gain_);
            }
            position_ += step;
        }
        ++elapsed_;
    }
}

} // namespace audio_editor
