#pragma once
// Reading .ogg, .wav and .mp3 files into memory.

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace audio_editor {

struct Pcm {
    uint32_t rate = 0;
    std::vector<float> samples;  // left, right, left, ...; a mono sound has both the same
    size_t frames() const { return samples.size() / 2; }
    double seconds() const { return rate ? double(frames()) / rate : 0; }
};

std::shared_ptr<const Pcm> decodeSound(const QString& path);  // throws std::runtime_error
// The same from memory; `name` is for the message.
std::shared_ptr<Pcm> decodeSound(const QByteArray& data, const QString& name);
std::optional<double> soundSeconds(const QString& path);      // nothing if it cannot be read

} // namespace audio_editor
