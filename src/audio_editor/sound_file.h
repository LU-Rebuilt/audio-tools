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

// Samples as they are in a 16-bit file, with all their channels.
struct Pcm16 {
    uint32_t rate = 0;
    uint16_t channels = 0;
    std::vector<int16_t> samples;
    bool hasLoop = false;
    uint32_t loopStart = 0, loopEnd = 0;  // frames; the end belongs to the loop
    size_t frames() const { return channels ? samples.size() / channels : 0; }
};
// 16-bit samples come out as they are in the file. A .wav file's loop is read too.
Pcm16 decodeSound16(const QByteArray& data, const QString& name);  // throws std::runtime_error
QByteArray wavFile(const Pcm16& sound);

std::optional<double> soundSeconds(const QString& path);      // nothing if it cannot be read

} // namespace audio_editor
