#include "sound_encoder.h"

#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <tuple>

namespace audio_editor {

QList<int> mpegRates() { return {16000, 22050, 24000, 32000, 44100, 48000}; }

QList<int> mpegBitrates(int rate, int channels) {
    if (rate < 32000) return {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    // MPEG-1 has the lowest for one channel only, and the highest for two.
    if (channels == 1) return {32, 48, 56, 64, 80, 96, 112, 128, 160, 192};
    return {64, 96, 112, 128, 160, 192, 224, 256, 320, 384};
}

std::optional<MpegSettings> usualEncoding(std::span<const lu::assets::FsbSampleHeader> samples) {
    std::map<std::tuple<int, int, int>, int> count;
    for (const auto& s : samples) {
        if (!(s.mode & 0x200) || (s.mode & 0x10000000) || !s.length_samples || !mpegRates().contains(int(s.default_freq))) continue;
        const double kbps = double(s.compressed_size) * 8 * s.default_freq / s.length_samples / 1000;
        int nearest = 0;
        for (const int b : mpegBitrates(int(s.default_freq), s.num_channels))
            if (!nearest || std::abs(b - kbps) < std::abs(nearest - kbps)) nearest = b;
        ++count[{nearest, int(s.default_freq), int(s.num_channels)}];
    }
    if (count.empty()) return {};
    const auto most = std::max_element(count.begin(), count.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    return MpegSettings{std::get<0>(most), std::get<1>(most), std::get<2>(most)};
}

QString findFfmpeg() { return QStandardPaths::findExecutable("ffmpeg"); }

QByteArray encodeMpeg(const QString& ffmpeg, const QString& file, const MpegSettings& s) {
    QProcess p;
    p.start(ffmpeg, {"-nostdin", "-hide_banner", "-loglevel", "error", "-i", file, "-map", "0:a:0", "-map_metadata", "-1", "-c:a", "mp2", "-b:a",
                     QString("%1k").arg(s.kbps), "-ar", QString::number(s.rate), "-ac", QString::number(s.channels), "-f", "mp2", "pipe:1"});
    const bool done = p.waitForStarted(10000) && p.waitForFinished(120000);
    if (!done) {
        p.kill();
        p.waitForFinished(5000);
        throw std::runtime_error("ffmpeg does not finish: " + p.errorString().toStdString());
    }
    const QByteArray out = p.readAllStandardOutput();
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() || out.isEmpty())
        throw std::runtime_error("ffmpeg cannot encode it: " + QString::fromUtf8(p.readAllStandardError()).trimmed().toStdString());
    return out;
}

} // namespace audio_editor
