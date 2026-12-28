#include "seq_timing.h"

#include <algorithm>
#include <cmath>

namespace audio_editor {

namespace {
// Values of a damaged file must not stop the player.
double sane(double v, double low, double high) { return std::isfinite(v) ? std::clamp(v, low, high) : low; }
constexpr double kDay = 86400;
}

Pass planPass(const lu::assets::SeqFile& file, double duration, const Random& random) {
    const auto& s = file.sounds.at(0);
    auto around = [&](double base, double amount) { return (base + (random() * 2 - 1) * amount) / 100; };
    Pass p;
    p.rate = sane(around(s.frequency, s.frequency_random), 0.01, 100);
    p.volume = sane(around(s.volume, s.volume_random), 0, 1);
    p.wait = sane(s.start_time, 0, kDay);
    p.sound = duration / p.rate;
    if (file.loop) p.pause = sane(file.loop_restart_delay, 0, kDay) + random() * sane(file.loop_random_delay, 0, kDay);
    return p;
}

double distanceVolume(const lu::assets::SeqFile& file, double distance) {
    if (distance <= file.inner_cone) return 1;
    if (!(distance < file.outer_cone)) return 0;
    return (file.outer_cone - distance) / (double(file.outer_cone) - file.inner_cone);
}

float lengthFor(double startTime, double duration) {
    return static_cast<float>(std::floor((startTime + duration) * 100 + 1e-4) / 100);
}

} // namespace audio_editor
