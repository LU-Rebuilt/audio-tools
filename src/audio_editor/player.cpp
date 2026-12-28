#include "player.h"

#include "miniaudio_config.h"

#include <QByteArray>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <random>
#include <stdexcept>

namespace audio_editor {

namespace {
constexpr uint32_t kRate = 48000;
using Clock = std::chrono::steady_clock;
}

// What the device's thread plays: the mixer, or a source that was handed over.
struct Player::Output {
    Mixer& mixer;
    std::mutex mutex;
    std::shared_ptr<AudioSource> source;
    double volume = 1;

    void render(float* out, size_t frames) {
        std::lock_guard lock(mutex);
        if (!source) return mixer.render(out, frames);
        source->render(out, frames);
        for (size_t i = 0; i < frames * 2; ++i) out[i] = std::clamp(float(out[i] * volume), -1.0f, 1.0f);
    }
    // The old source goes outside the lock: it may hold much memory.
    void set(std::shared_ptr<AudioSource> next) {
        std::lock_guard lock(mutex);
        source.swap(next);
    }
};

struct Player::Device {
    ma_context context{};
    ma_device device{};
    Clock::time_point lastPlayed;

    explicit Device(Output& output) {
        const ma_backend none = ma_backend_null;
        const bool silent = qgetenv("LU_AUDIO_OUTPUT") == "none";
        ma_context_config cc = ma_context_config_init();
        if (ma_context_init(silent ? &none : nullptr, silent ? 1 : 0, &cc, &context) != MA_SUCCESS)
            throw std::runtime_error("No sound output found.");
        // Without a real output miniaudio takes its silent one, and nobody would know why nothing
        // is heard.
        if (!silent && context.backend == ma_backend_null) {
            ma_context_uninit(&context);
            throw std::runtime_error("No sound output found.");
        }
        ma_device_config c = ma_device_config_init(ma_device_type_playback);
        c.playback.format = ma_format_f32;
        c.playback.channels = 2;
        c.sampleRate = kRate;
        c.pUserData = &output;
        c.dataCallback = [](ma_device* d, void* out, const void*, ma_uint32 frames) {
            static_cast<Output*>(d->pUserData)->render(static_cast<float*>(out), frames);
        };
        if (ma_device_init(&context, &c, &device) != MA_SUCCESS) {
            ma_context_uninit(&context);
            throw std::runtime_error("The sound output cannot be opened.");
        }
    }
    ~Device() {
        ma_device_uninit(&device);
        ma_context_uninit(&context);
    }
};

Player::Player() : mixer_(kRate), output_(new Output{mixer_, {}, {}}) {}
Player::~Player() = default;

uint32_t Player::rate() { return kRate; }

void Player::setVolume(double volume) {
    mixer_.setVolume(volume);
    std::lock_guard lock(output_->mutex);
    output_->volume = volume;
}

void Player::play(std::shared_ptr<const Pcm> sound, const lu::assets::SeqFile& file) {
    auto engine = std::make_shared<std::mt19937>(std::random_device{}());
    output_->set({});
    mixer_.play(std::move(sound), file, [engine] { return std::uniform_real_distribution<double>(0, 1)(*engine); });
    start();
}

void Player::play(std::shared_ptr<AudioSource> source) {
    mixer_.stop();
    output_->set(std::move(source));
    start();
}

void Player::start() {
    try {
        if (!device_) device_ = std::make_unique<Device>(*output_);
        device_->lastPlayed = Clock::now();
        if (!ma_device_is_started(&device_->device) && ma_device_start(&device_->device) != MA_SUCCESS)
            throw std::runtime_error("The sound output cannot be started.");
    } catch (...) {
        stop();
        device_.reset();
        throw;
    }
}

void Player::stop() {
    mixer_.stop();
    output_->set({});
}

Mixer::State Player::poll() {
    const auto state = mixer_.state();
    if (!device_) return state;
    bool playing = state.playing;
    {
        std::lock_guard lock(output_->mutex);
        playing |= output_->source && output_->source->playing();
    }
    if (playing) device_->lastPlayed = Clock::now();
    // The device still plays its last buffers for a moment.
    else if (Clock::now() - device_->lastPlayed > std::chrono::seconds(2)) device_.reset();
    return state;
}

} // namespace audio_editor
