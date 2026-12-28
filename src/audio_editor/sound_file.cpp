#include "sound_file.h"

#include "document.h"

#include "miniaudio_config.h"

#include <QFileInfo>

#include <stdexcept>

namespace audio_editor {

namespace {
// From memory, so that any file name works on every system.
struct Decoder {
    QByteArray data;
    ma_decoder d{};
    Decoder(const QByteArray& bytes, const QString& name, ma_uint32 channels) : data(bytes) {
        const ma_decoder_config c = ma_decoder_config_init(ma_format_f32, channels, 0);
        if (ma_decoder_init_memory(data.constData(), size_t(data.size()), &c, &d) != MA_SUCCESS)
            throw std::runtime_error(("Cannot play " + name + ": not a sound this program knows.").toStdString());
    }
    ~Decoder() { ma_decoder_uninit(&d); }
    Decoder(const Decoder&) = delete;
};
}

std::shared_ptr<const Pcm> decodeSound(const QString& path) {
    return decodeSound(readFile(path), QFileInfo(path).fileName());
}

std::shared_ptr<Pcm> decodeSound(const QByteArray& data, const QString& name) {
    Decoder decoder(data, name, 2);
    auto pcm = std::make_shared<Pcm>();
    pcm->rate = decoder.d.outputSampleRate;
    std::vector<float> block(2 * 65536);
    for (;;) {
        ma_uint64 got = 0;
        const ma_result r = ma_decoder_read_pcm_frames(&decoder.d, block.data(), block.size() / 2, &got);
        pcm->samples.insert(pcm->samples.end(), block.begin(), block.begin() + qsizetype(got * 2));
        if (r != MA_SUCCESS || got == 0) break;
    }
    if (pcm->samples.empty()) throw std::runtime_error((name + " has no sound in it.").toStdString());
    return pcm;
}

std::optional<double> soundSeconds(const QString& path) {
    try {
        Decoder decoder(readFile(path), path, 0);
        ma_uint64 frames = 0;
        if (ma_decoder_get_length_in_pcm_frames(&decoder.d, &frames) != MA_SUCCESS || !frames) return {};
        return double(frames) / decoder.d.outputSampleRate;
    } catch (const std::exception&) {
        return {};
    }
}

} // namespace audio_editor
