#pragma once
// Encoding a sound file as MPEG Layer II with ffmpeg, if that is installed: the banks of the game
// hold this, and stay small. Nothing else in the program needs ffmpeg, and it does not come with it.

#include "fmod/fsb/fsb_types.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>
#include <span>

namespace audio_editor {

struct MpegSettings {
    int kbps = 160, rate = 44100, channels = 2;
    bool operator==(const MpegSettings&) const = default;
};

// What most Layer II samples of a bank have; nothing if there are none.
std::optional<MpegSettings> usualEncoding(std::span<const lu::assets::FsbSampleHeader> samples);

QList<int> mpegRates();
// The bitrates that Layer II has for this rate and number of channels.
QList<int> mpegBitrates(int rate, int channels);

// Where ffmpeg is; empty if it is not installed.
QString findFfmpeg();
// The file as an .mp2 stream. Throws std::runtime_error with what ffmpeg says.
QByteArray encodeMpeg(const QString& ffmpeg, const QString& file, const MpegSettings& settings);

} // namespace audio_editor
