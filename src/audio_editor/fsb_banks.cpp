#include "fsb_banks.h"

#include "document.h"

#include "fmod/fsb/fsb_reader.h"
#include "fmod/fsb/fsb_swap.h"
#include "fmod/fsb/fsb_writer.h"

#include <QDir>
#include <QFile>

#include <algorithm>
#include <cstring>
#include <numeric>
#include <span>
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

// The key it was encrypted with, or nothing.
std::string_view decrypt(std::vector<uint8_t>& d, const QString& path) {
    if (!encrypted(d)) return {};
    const auto key = fsb_decrypt_any(d);
    if (key.empty()) throw problem(QFileInfo(path).fileName() + " is not a sound bank, or encrypted with an unknown key.");
    return key;
}

QPair<QDateTime, qint64> stamp(const QString& path) {
    const QFileInfo f(path);
    return {f.lastModified(), f.size()};
}

FsbSampleReplacement replacement(const BankSample& s) { return {s.header, *s.audio}; }

bool same(const FsbSampleHeader& a, const FsbSampleHeader& b) {
    return a.name == b.name && a.length_samples == b.length_samples && a.compressed_size == b.compressed_size && a.loop_start == b.loop_start &&
           a.loop_end == b.loop_end && a.mode == b.mode && a.default_freq == b.default_freq && a.default_vol == b.default_vol &&
           a.default_pan == b.default_pan && a.default_pri == b.default_pri && a.num_channels == b.num_channels &&
           a.min_distance == b.min_distance && a.max_distance == b.max_distance && a.var_freq == b.var_freq && a.var_vol == b.var_vol &&
           a.var_pan == b.var_pan && a.extra_header_data == b.extra_header_data;
}
}

FsbBanks::FsbBanks(const QString& folder) : folder_(folder) {
    for (const QFileInfo& f : QDir(folder).entryInfoList({"*.fsb"}, QDir::Files))
        files_.insert(f.completeBaseName().toLower(), f.absoluteFilePath());
}

QString FsbBanks::file(const std::string& bank) const { return files_.value(QString::fromStdString(bank).toLower()); }

std::string FsbBanks::lower(const std::string& bank) { return QString::fromStdString(bank).toLower().toStdString(); }

const FsbFile& FsbBanks::header(const std::string& bank) {
    const std::string name = lower(bank);
    if (const auto it = headers_.find(name); it != headers_.end()) return it->second;
    FsbFile fsb;
    if (const auto it = fresh_.find(name); it != fresh_.end()) {
        fsb = it->second.file;
    } else {
        const QString path = file(bank);
        if (path.isEmpty()) throw problem("The bank " + QString::fromStdString(bank) + ".fsb is not beside the project.");
        if (!stamps_.count(name)) stamps_[name] = stamp(path);
        auto start = readStart(path, 48);
        decrypt(start, path);
        if (start.size() < 48) throw problem(QFileInfo(path).fileName() + " is cut off.");
        uint32_t headers = 0;
        std::memcpy(&headers, start.data() + 8, 4);
        auto bytes = readStart(path, 48 + qint64(headers));
        decrypt(bytes, path);
        fsb = fsb_parse(bytes);
    }
    if (!order_.count(name)) {
        Order all(fsb.samples.size());
        std::iota(all.begin(), all.end(), 0u);
        next_[name] = uint32_t(all.size());
        order_[name] = fileOrder_[name] = std::move(all);
    }
    std::map<uint32_t, size_t> places;
    for (size_t i = 0; i < fileOrder_[name].size(); ++i) places[fileOrder_[name][i]] = i;
    std::vector<FsbSampleHeader> samples;
    const auto& now = now_[name];
    for (const uint32_t i : order_[name]) {
        const auto s = now.find(i);
        samples.push_back(s != now.end() ? s->second.header : fsb.samples.at(places.at(i)));
    }
    fsb.samples = std::move(samples);
    return headers_[name] = std::move(fsb);
}

const FsbBanks::Data& FsbBanks::data(const std::string& bank) {
    header(bank);  // says what is wrong
    const std::string name = lower(bank);
    if (const auto it = fresh_.find(name); it != fresh_.end()) return it->second;
    auto it = data_.find(name);
    if (it == data_.end()) {
        if (data_.size() >= kKeepBanks)
            data_.erase(std::min_element(data_.begin(), data_.end(),
                                         [](const auto& a, const auto& b) { return a.second.used < b.second.used; }));
        Data d;
        d.bytes = readStart(file(bank), -1);
        d.key = decrypt(d.bytes, file(bank));
        d.file = fsb_parse(d.bytes);
        it = data_.emplace(name, std::move(d)).first;
    }
    it->second.used = ++clock_;
    return it->second;
}

std::span<const uint8_t> FsbBanks::audioInFile(const Data& d, const std::string& name, uint32_t id) const {
    const Order& order = fileOrder_.at(name);
    return fsb_sample_data(d.file, d.bytes, size_t(std::find(order.begin(), order.end(), id) - order.begin()));
}

BankSample FsbBanks::sample(const std::string& bank, uint32_t index) {
    const auto& fsb = header(bank);
    if (index >= fsb.samples.size())
        throw problem(QString("The bank %1 has no sample %2.").arg(QString::fromStdString(bank)).arg(index));
    const std::string name = lower(bank);
    if (const auto b = now_.find(name); b != now_.end())
        if (const auto s = b->second.find(id(name, index)); s != b->second.end()) return s->second;
    const auto audio = audioInFile(data(bank), name, id(name, index));
    return {fsb.samples[index], std::make_shared<const std::vector<uint8_t>>(audio.begin(), audio.end()), false, {}};
}

BankSample FsbBanks::keep(const std::string& bank, uint32_t index) {
    const BankSample s = sample(bank, index);
    const std::string name = lower(bank);
    const uint32_t i = id(name, index);
    const Order& file = fileOrder_.at(name);
    now_[name].try_emplace(i, s);
    if (std::find(file.begin(), file.end(), i) != file.end()) inFile_[name].try_emplace(i, s);
    return s;
}

void FsbBanks::setSample(const std::string& bank, uint32_t index, const BankSample& sample) {
    keep(bank, index);
    const std::string name = lower(bank);
    const uint32_t i = id(name, index);
    now_[name][i] = sample;
    if (const auto it = headers_.find(name); it != headers_.end()) it->second.samples.at(index) = sample.header;
    std::erase_if(sounds_, [&](const auto& s) {
        const bool gone = std::get<0>(s.first) == name && std::get<1>(s.first) == i;
        if (gone) soundBytes_ -= s.second->pcm->samples.size() * sizeof(float);
        return gone;
    });
}

void FsbBanks::setOrders(const std::map<std::string, Order>& orders) {
    for (const auto& [name, order] : orders)
        if (const auto it = order_.find(name); it != order_.end() && it->second != order) {
            it->second = order;
            headers_.erase(name);
        }
}

void FsbBanks::insertSample(const std::string& bank, uint32_t at, const BankSample& sample) {
    header(bank);
    const std::string name = lower(bank);
    const uint32_t i = next_[name]++;
    now_[name][i] = sample;
    Order& order = order_[name];
    order.insert(order.begin() + std::min<size_t>(at, order.size()), i);
    headers_.erase(name);
}

void FsbBanks::removeSample(const std::string& bank, uint32_t at) {
    keep(bank, at);  // for undo, also after the file was saved without it
    const std::string name = lower(bank);
    order_[name].erase(order_[name].begin() + at);
    headers_.erase(name);
}

std::vector<uint32_t> FsbBanks::changed(const std::string& bank) const {
    std::vector<uint32_t> places;
    const std::string name = lower(bank);
    const auto now = now_.find(name), file = inFile_.find(name);
    if (now == now_.end() || file == inFile_.end()) return places;
    const Order& order = order_.at(name);
    for (uint32_t place = 0; place < order.size(); ++place) {
        const auto a = now->second.find(order[place]), b = file->second.find(order[place]);
        if (a != now->second.end() && b != file->second.end() && a->second.audio != b->second.audio) places.push_back(place);
    }
    return places;
}

std::vector<uint32_t> FsbBanks::added(const std::string& bank) const {
    std::vector<uint32_t> places;
    const std::string name = lower(bank);
    if (!order_.count(name)) return places;
    const Order &order = order_.at(name), &file = fileOrder_.at(name);
    for (uint32_t place = 0; place < order.size(); ++place)
        if (std::find(file.begin(), file.end(), order[place]) == file.end()) places.push_back(place);
    return places;
}

std::string FsbBanks::addedSource(const std::string& bank, uint32_t place) const {
    const std::string name = lower(bank);
    const auto now = now_.find(name);
    if (now == now_.end()) return {};
    const auto s = now->second.find(id(name, place));
    return s == now->second.end() ? std::string() : s->second.source;
}

std::vector<BankSample> FsbBanks::removed(const std::string& bank) const {
    std::vector<BankSample> gone;
    const std::string name = lower(bank);
    if (!order_.count(name)) return gone;
    const Order& order = order_.at(name);
    for (const uint32_t i : fileOrder_.at(name))
        if (std::find(order.begin(), order.end(), i) == order.end()) gone.push_back(now_.at(name).at(i));
    return gone;
}

bool FsbBanks::isChanged(const std::string& bank) const {
    const std::string name = lower(bank);
    if (fresh_.count(name)) return true;
    return order_.count(name) && (order_.at(name) != fileOrder_.at(name) || !changed(bank).empty());
}

void FsbBanks::create(const std::string& bank) {
    const std::string name = lower(bank);
    // Encrypted as the banks of the game are.
    Data d;
    d.key = FSB_LU_KEY;
    d.bytes = fsb_build(fsb_new_bank(), {}, fsb_bank_checksum({}));
    d.file = fsb_parse(d.bytes);
    fresh_[name] = std::move(d);
    order_[name].clear();
    fileOrder_[name].clear();
    next_.try_emplace(name, 0);
    headers_.erase(name);
}

BankSample FsbBanks::inFile(const std::string& bank, uint32_t index) const {
    const std::string name = lower(bank);
    return inFile_.at(name).at(id(name, index));
}

BankSample FsbBanks::current(const std::string& bank, uint32_t index) const {
    const std::string name = lower(bank);
    return now_.at(name).at(id(name, index));
}

std::vector<uint8_t> FsbBanks::bytes(const std::string& bank, std::array<uint32_t, 2> checksum) {
    const auto& d = data(bank);
    const std::string name = lower(bank);
    if (!isNew(bank) && stamp(file(bank)) != stamps_.at(name))
        throw problem(QFileInfo(file(bank)).fileName() + " was changed by another program since it was opened.");
    std::vector<uint8_t> plain;
    if (order_.at(name) != fileOrder_.at(name)) {
        std::vector<FsbSampleReplacement> samples;
        const auto& now = now_[name];
        for (const uint32_t i : order_.at(name)) {
            if (const auto s = now.find(i); s != now.end()) {
                samples.push_back(replacement(s->second));
                continue;
            }
            const auto audio = audioInFile(d, name, i);
            const auto place = size_t(std::find(fileOrder_[name].begin(), fileOrder_[name].end(), i) - fileOrder_[name].begin());
            samples.push_back({d.file.samples.at(place), {audio.begin(), audio.end()}});
        }
        plain = fsb_build(d.file, samples, checksum);
    } else if (const auto places = changed(bank); !places.empty()) {
        std::vector<std::optional<FsbSampleReplacement>> replace(d.file.samples.size());
        for (const uint32_t i : places) replace.at(i) = replacement(current(bank, i));
        plain = fsb_replace_samples(d.file, d.bytes, replace);
    } else {
        plain = d.bytes;
    }
    return d.key.empty() ? plain : fsb_encrypt(plain, d.key);
}

bool FsbBanks::holds(const std::string& bank, const QString& path) {
    auto written = readStart(path, -1);
    if (encrypted(written) == data(bank).key.empty()) return false;
    decrypt(written, path);
    const FsbFile fsb = fsb_parse(written);
    const std::string name = lower(bank);
    const auto now = header(bank).samples;
    const auto& base = data(bank);
    const bool same_list = order_.at(name) == fileOrder_.at(name);
    if (fsb.data_missing_bytes != (same_list ? base.file.data_missing_bytes : 0) || fsb.samples.size() != now.size()) return false;
    const auto& mine = now_[name];
    for (uint32_t i = 0; i < now.size(); ++i) {
        if (!same(fsb.samples[i], now[i])) return false;
        const auto kept = mine.find(id(name, i));
        const std::span<const uint8_t> audio = kept != mine.end() ? std::span<const uint8_t>(*kept->second.audio) : audioInFile(base, name, id(name, i));
        const auto there = fsb_sample_data(fsb, written, i);
        if (!std::equal(audio.begin(), audio.end(), there.begin(), there.end())) return false;
    }
    return true;
}

void FsbBanks::saved(const std::string& bank, const QString& path) {
    const std::string name = lower(bank);
    files_[QString::fromStdString(name)] = path;
    if (order_.count(name)) {
        fileOrder_[name] = order_[name];
        Samples& there = inFile_[name];
        there.clear();
        for (const uint32_t i : order_[name])
            if (const auto s = now_[name].find(i); s != now_[name].end()) there[i] = s->second;
    }
    fresh_.erase(name);
    data_.erase(name);
    headers_.erase(name);
    stamps_.erase(name);
}

std::shared_ptr<const BankSound> FsbBanks::sound(const std::string& bank, uint32_t index, uint32_t lengthMs, bool looped) {
    const FsbFile& fsb = header(bank);
    if (index >= fsb.samples.size())
        throw problem(QString("The bank %1 has no sample %2.").arg(QString::fromStdString(bank)).arg(index));
    const auto key = std::make_tuple(lower(bank), id(lower(bank), index), lengthMs, looped);
    if (const auto it = sounds_.find(key); it != sounds_.end()) return it->second;
    const FsbSampleHeader h = fsb.samples[index];
    const QString name = QString::fromStdString(h.name);
    const BankSample stored = sample(bank, index);
    const std::vector<uint8_t>& audio = *stored.audio;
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
    sound->mono = channels == 1;
    sound->pcm = pcm;
    const size_t bytes = pcm->samples.size() * sizeof(float);
    if (soundBytes_ + bytes > kKeepSounds) { sounds_.clear(); soundBytes_ = 0; }  // what plays stays alive by itself
    soundBytes_ += bytes;
    return sounds_[key] = sound;
}

Pcm16 FsbBanks::allFrames(const std::string& bank, uint32_t index) {
    const BankSample s = sample(bank, index);
    const FsbSampleHeader& h = s.header;
    const QString name = QString::fromStdString(h.name);
    Pcm16 out;
    out.rate = h.default_freq;
    out.channels = std::max<uint16_t>(h.num_channels, 1);
    out.samples.assign(size_t(h.length_samples) * out.channels, 0);
    if (h.mode & 0x200) {
        size_t first = 0;  // channel of this stream
        for (const auto& stream : fsb_mpeg_streams(*s.audio, out.channels)) {
            const auto part = decodeSound16(QByteArray(reinterpret_cast<const char*>(stream.data()), qsizetype(stream.size())), name);
            for (size_t i = 0; i < std::min(out.frames(), part.frames()); ++i)
                for (size_t c = 0; c < part.channels && first + c < out.channels; ++c)
                    out.samples[i * out.channels + first + c] = part.samples[i * part.channels + c];
            first += part.channels;
        }
    } else if (h.mode & 0x10) {
        for (size_t i = 0; i < out.samples.size() && i * 2 + 1 < s.audio->size(); ++i)
            out.samples[i] = int16_t((*s.audio)[i * 2] | (*s.audio)[i * 2 + 1] << 8);
    } else {
        throw problem("The sample " + name + " has an encoding this program cannot read.");
    }
    if (out.samples.empty()) throw problem("The sample " + name + " is empty.");
    return out;
}

Pcm16 FsbBanks::pcm16(const std::string& bank, uint32_t index, uint32_t lengthMs, bool looped) {
    Pcm16 out = allFrames(bank, index);
    const FsbSource source = fsb_source(sample(bank, index).header, lengthMs, looped);
    out.samples.resize(std::clamp<size_t>(source.frames, 1, out.frames()) * out.channels);
    if (source.has_loop && source.loop_end < out.frames()) {
        out.hasLoop = true;
        out.loopStart = source.loop_start;
        out.loopEnd = source.loop_end;
    }
    return out;
}

} // namespace audio_editor
