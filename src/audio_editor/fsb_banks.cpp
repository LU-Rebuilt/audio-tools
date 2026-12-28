#include "fsb_banks.h"

#include "document.h"

#include "fmod/fsb/fsb_reader.h"

#include <QDir>
#include <QFile>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <tuple>

namespace audio_editor {

using namespace lu::assets;

namespace {
constexpr size_t kKeepBanks = 3, kKeepSounds = 400u << 20;

std::runtime_error problem(const QString& text) { return std::runtime_error(text.toStdString()); }

bool encrypted(const std::vector<uint8_t>& d) { return d.size() < 4 || std::memcmp(d.data(), "FSB", 3) != 0; }

std::vector<uint8_t> readStart(const QString& path, qint64 size) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) throw problem("Cannot read " + QFileInfo(path).fileName() + ": " + f.errorString());
    const QByteArray b = size < 0 ? f.readAll() : f.read(size);
    return {b.begin(), b.end()};
}

void decrypt(std::vector<uint8_t>& d, const QString& path) {
    if (encrypted(d) && fsb_decrypt_any(d).empty())
        throw problem(QFileInfo(path).fileName() + " is not a sound bank, or encrypted with an unknown key.");
}
}

FsbBanks::FsbBanks(const QString& folder) : folder_(folder) {
    for (const QFileInfo& f : QDir(folder).entryInfoList({"*.fsb"}, QDir::Files))
        files_.insert(f.completeBaseName().toLower(), f.absoluteFilePath());
}

QString FsbBanks::file(const std::string& bank) const { return files_.value(QString::fromStdString(bank).toLower()); }

const FsbFile& FsbBanks::header(const std::string& bank) {
    if (const auto it = headers_.find(bank); it != headers_.end()) return it->second;
    const QString path = file(bank);
    if (path.isEmpty()) throw problem("The bank " + QString::fromStdString(bank) + ".fsb is not beside the project.");
    auto start = readStart(path, 48);
    decrypt(start, path);
    if (start.size() < 48) throw problem(QFileInfo(path).fileName() + " is cut off.");
    uint32_t headers = 0;
    std::memcpy(&headers, start.data() + 8, 4);
    auto bytes = readStart(path, 48 + qint64(headers));
    decrypt(bytes, path);
    return headers_[bank] = fsb_parse(bytes);
}

const std::vector<uint8_t>& FsbBanks::data(const std::string& bank) {
    header(bank);  // says what is wrong
    auto it = data_.find(bank);
    if (it == data_.end()) {
        if (data_.size() >= kKeepBanks)
            data_.erase(std::min_element(data_.begin(), data_.end(),
                                         [](const auto& a, const auto& b) { return a.second.used < b.second.used; }));
        auto bytes = readStart(file(bank), -1);
        decrypt(bytes, file(bank));
        it = data_.emplace(bank, Data{std::move(bytes), 0}).first;
    }
    it->second.used = ++clock_;
    return it->second.bytes;
}

std::shared_ptr<const BankSound> FsbBanks::sound(const std::string& bank, uint32_t index, uint32_t lengthMs, bool looped) {
    const auto key = std::make_tuple(bank, index, lengthMs, looped);
    if (const auto it = sounds_.find(key); it != sounds_.end()) return it->second;
    const FsbFile& fsb = header(bank);
    if (index >= fsb.samples.size())
        throw problem(QString("The bank %1 has no sample %2.").arg(QString::fromStdString(bank)).arg(index));
    const FsbSampleHeader& h = fsb.samples[index];
    const QString name = QString::fromStdString(h.name);
    const auto audio = fsb_sample_data(fsb, data(bank), index);
    const int channels = std::max<int>(h.num_channels, 1);

    auto pcm = std::make_shared<Pcm>();
    pcm->rate = h.default_freq ? h.default_freq : 44100;
    pcm->samples.assign(size_t(h.length_samples) * 2, 0.0f);
    const size_t frames = pcm->frames();
    // Channel pairs beyond the first go on top of it.
    auto put = [&](size_t frame, int side, float v) { if (frame < frames) pcm->samples[frame * 2 + size_t(side)] += v; };
    if (h.mode & 0x200) {
        const auto streams = fsb_mpeg_streams(audio, uint16_t(channels));
        const float share = 1.0f / float(streams.size());
        for (const auto& s : streams) {
            const auto part = decodeSound(QByteArray(reinterpret_cast<const char*>(s.data()), qsizetype(s.size())), name);
            for (size_t i = 0; i < std::min(frames, part->frames()); ++i)
                for (int c = 0; c < 2; ++c) put(i, c, part->samples[i * 2 + size_t(c)] * share);
        }
    } else if (h.mode & 0x10) {
        const float share = 1.0f / (32768.0f * float((channels + 1) / 2));
        for (size_t i = 0; i < frames && (i + 1) * size_t(channels) * 2 <= audio.size(); ++i)
            for (int c = 0; c < channels; ++c) {
                const uint8_t* b = &audio[(i * size_t(channels) + size_t(c)) * 2];
                const float v = float(int16_t(b[0] | b[1] << 8)) * share;
                put(i, c & 1, v);
                if (c == channels - 1 && !(c & 1)) put(i, 1, v);  // no partner: on both sides
            }
    } else {
        throw problem("The sample " + name + " has an encoding this program cannot play.");
    }
    if (!frames) throw problem("The sample " + name + " is empty.");

    auto sound = std::make_shared<BankSound>();
    sound->name = name;
    sound->end = std::clamp<size_t>(fsb_source(h, lengthMs, looped).frames, 1, frames);
    sound->loopStart = std::min<size_t>(h.loop_start, frames - 1);
    sound->loopEnd = std::min<size_t>(size_t(h.loop_end) + 1, frames);
    if (sound->loopEnd <= sound->loopStart) { sound->loopStart = 0; sound->loopEnd = frames; }
    sound->pcm = pcm;
    const size_t bytes = pcm->samples.size() * sizeof(float);
    if (soundBytes_ + bytes > kKeepSounds) { sounds_.clear(); soundBytes_ = 0; }  // what plays stays alive by itself
    soundBytes_ += bytes;
    return sounds_[key] = sound;
}

} // namespace audio_editor
