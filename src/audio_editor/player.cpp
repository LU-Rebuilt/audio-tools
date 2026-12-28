#include "player.h"

#include "miniaudio_config.h"

#include <QByteArray>

#include <chrono>
#include <random>
#include <stdexcept>

namespace audio_editor {

namespace {
constexpr uint32_t kRate = 48000;
using Clock = std::chrono::steady_clock;
}

struct Player::Device {
    ma_context context{};
    ma_device device{};
    Clock::time_point lastPlayed;

    explicit Device(Mixer& mixer) {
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
        c.pUserData = &mixer;
        c.dataCallback = [](ma_device* d, void* out, const void*, ma_uint32 frames) {
            static_cast<Mixer*>(d->pUserData)->render(static_cast<float*>(out), frames);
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

Player::Player() : mixer_(kRate) {}
Player::~Player() = default;

void Player::play(std::shared_ptr<const Pcm> sound, const lu::assets::SeqFile& file) {
    if (!device_) device_ = std::make_unique<Device>(mixer_);
    auto engine = std::make_shared<std::mt19937>(std::random_device{}());
    mixer_.play(std::move(sound), file, [engine] { return std::uniform_real_distribution<double>(0, 1)(*engine); });
    device_->lastPlayed = Clock::now();
    if (!ma_device_is_started(&device_->device) && ma_device_start(&device_->device) != MA_SUCCESS) {
        mixer_.stop();
        device_.reset();
        throw std::runtime_error("The sound output cannot be started.");
    }
}

void Player::stop() { mixer_.stop(); }

Mixer::State Player::poll() {
    const auto state = mixer_.state();
    if (state.playing && device_) device_->lastPlayed = Clock::now();
    // The device still plays its last buffers for a moment.
    if (!state.playing && device_ && Clock::now() - device_->lastPlayed > std::chrono::seconds(2)) device_.reset();
    return state;
}

} // namespace audio_editor
