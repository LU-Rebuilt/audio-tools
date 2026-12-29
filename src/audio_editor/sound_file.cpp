#include "sound_file.h"

#include "document.h"

#include "miniaudio_config.h"

#include <QFileInfo>

#include <QtEndian>

#include <cstring>
#include <stdexcept>

namespace audio_editor {

namespace {
// From memory, so that any file name works on every system.
struct Decoder {
    QByteArray data;
    ma_decoder d{};
    Decoder(const QByteArray& bytes, const QString& name, ma_uint32 channels, ma_format format = ma_format_f32) : data(bytes) {
        const ma_decoder_config c = ma_decoder_config_init(format, channels, 0);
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

Pcm16 decodeSound16(const QByteArray& data, const QString& name) {
    Decoder decoder(data, name, 0, ma_format_s16);
    Pcm16 pcm;
    pcm.rate = decoder.d.outputSampleRate;
    pcm.channels = uint16_t(decoder.d.outputChannels);
    std::vector<int16_t> block(size_t(pcm.channels) * 65536);
    for (;;) {
        ma_uint64 got = 0;
        const ma_result r = ma_decoder_read_pcm_frames(&decoder.d, block.data(), 65536, &got);
        pcm.samples.insert(pcm.samples.end(), block.begin(), block.begin() + qsizetype(got * pcm.channels));
        if (r != MA_SUCCESS || got == 0) break;
    }
    if (pcm.samples.empty()) throw std::runtime_error((name + " has no sound in it.").toStdString());
    // The first loop of a .wav file's "smpl" chunk.
    if (data.startsWith("RIFF") && data.mid(8, 4) == "WAVE") {
        for (qsizetype at = 12; at + 8 <= data.size();) {
            const quint32 size = qFromLittleEndian<quint32>(data.constData() + at + 4);
            if (data.mid(at, 4) == "smpl" && size >= 60 && at + 8 + 60 <= data.size()) {
                const char* loop = data.constData() + at + 8 + 36;
                pcm.loopStart = qFromLittleEndian<quint32>(loop + 8);
                pcm.loopEnd = qFromLittleEndian<quint32>(loop + 12);
                pcm.hasLoop = qFromLittleEndian<quint32>(data.constData() + at + 8 + 28) > 0 && pcm.loopStart < pcm.loopEnd &&
                              pcm.loopEnd < pcm.frames();
            }
            at += 8 + qsizetype(size) + (size & 1);
        }
    }
    return pcm;
}

QByteArray wavFile(const Pcm16& s) {
    QByteArray out;
    auto u16 = [&](quint32 v) { out.append(char(v)).append(char(v >> 8)); };
    auto u32 = [&](quint32 v) { u16(v); u16(v >> 16); };
    const quint32 size = quint32(s.samples.size() * 2);
    if (s.samples.size() * 2 > 0xffff0000u) throw std::runtime_error("The sound is too long for a .wav file.");
    out.reserve(qsizetype(size) + 112);
    out.append("RIFF");
    u32(4 + 24 + 8 + size + (s.hasLoop ? 68 : 0));
    out.append("WAVEfmt ");
    u32(16);
    u16(1);
    u16(s.channels);
    u32(s.rate);
    u32(s.rate * s.channels * 2);
    u16(s.channels * 2u);
    u16(16);
    out.append("data");
    u32(size);
    for (const int16_t v : s.samples) u16(quint16(v));
    if (s.hasLoop) {
        out.append("smpl");
        u32(60);
        u32(0);
        u32(0);
        u32(s.rate ? 1000000000u / s.rate : 0);
        u32(60);  // the note it is recorded at
        for (int i = 0; i < 3; ++i) u32(0);
        u32(1);
        u32(0);
        u32(0);
        u32(0);
        u32(s.loopStart);
        u32(s.loopEnd);
        u32(0);
        u32(0);
    }
    return out;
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
