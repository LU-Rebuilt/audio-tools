#include "fmod_document.h"

#include "safe_files.h"

#include "fmod/fdp/fdp_music_edit.h"
#include "fmod/fev/fev_edit.h"
#include "fmod/fev/fev_reader.h"
#include "fmod/fev/fev_sample_use.h"
#include "fmod/fev/fev_writer.h"
#include "fmod/fsb/fsb_reader.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QUndoCommand>

#include <algorithm>
#include <map>
#include <stdexcept>

namespace audio_editor {

using namespace lu::assets;

namespace {

std::runtime_error failure(const QString& text) { return std::runtime_error(text.toStdString()); }

std::span<const uint8_t> view(const QByteArray& d) { return {reinterpret_cast<const uint8_t*>(d.constData()), size_t(d.size())}; }

QString seconds(double s) { return QString::number(s, 'f', 3) + " s"; }
double seconds(const FsbSampleHeader& h) { return h.default_freq ? double(h.length_samples) / h.default_freq : 0; }

QString channels(int n) { return n == 1 ? QString("mono") : n == 2 ? QString("stereo") : QString("%1 channels").arg(n); }

// A category's own settings, without the categories below it.
struct CategoryValues {
    float volume, pitch;
    int32_t maxStreams;
    FevMaxPlaybackBehavior behavior;
};

} // namespace

// The parts of a document that an edit changes, as they were or will be.
struct FmodDocument::Pieces {
    std::map<int, FevEvent> events;
    std::map<int, CategoryValues> categories;
    std::map<int, FevSoundDefinition> definitions;
    std::map<int, FevReverbDefinition> reverbs;
    std::optional<std::vector<FevSoundDefinitionConfig>> configs;
    std::optional<FevMusicData> music;
    std::vector<std::tuple<std::string, uint32_t, BankSample>> samples;
};

class FmodEdit : public QUndoCommand {
public:
    FmodEdit(FmodDocument* doc, const QString& what, FmodDocument::Pieces before, FmodDocument::Pieces after)
        : QUndoCommand(what), doc_(doc), before_(std::move(before)), after_(std::move(after)) {}
    void undo() override { doc_->put(before_); }
    void redo() override { doc_->put(after_); }

private:
    FmodDocument* doc_;
    FmodDocument::Pieces before_, after_;
};

FmodDocument::FmodDocument(const QString& path, FevFile fev, FsbBanks banks, const QByteArray& saved)
    : Document(path, QFileInfo(path).completeBaseName() + " copy"), fev_(std::move(fev)), banks_(std::move(banks)), saved_(saved) {
    listObjects();
    readMusic();
}

void FmodDocument::listObjects() {
    events_.clear();
    eventPaths_.clear();
    groups_.clear();
    groupPaths_.clear();
    categories_.clear();
    categoryPaths_.clear();
    auto groups = [this](auto& self, std::vector<FevEventGroup>& list, const QString& path) -> void {
        for (auto& g : list) {
            const QString here = path + QString::fromStdString(g.name);
            groups_.push_back(&g);
            groupPaths_.push_back(here);
            self(self, g.subgroups, here + "/");
            for (auto& e : g.events) {
                events_.push_back(&e);
                eventPaths_.push_back(here + "/" + QString::fromStdString(e.name));
            }
        }
    };
    groups(groups, fev_.event_groups, {});
    auto categories = [this](auto& self, FevEventCategory& c, const QString& path) -> void {
        categories_.push_back(&c);
        categoryPaths_.push_back(path);
        for (auto& s : c.subcategories) {
            const QString name = QString::fromStdString(s.name);
            self(self, s, &c == &fev_.root_category ? name : path + "/" + name);
        }
    };
    categories(categories, fev_.root_category, QString::fromStdString(fev_.root_category.name));
}

void FmodDocument::readMusic() {
    // Music that cannot be read is no reason to hide the events; the properties say so.
    if (fev_.music_data.unparsed.empty()) music_ = fdp_music_model(fev_);
}

std::unique_ptr<FmodDocument> FmodDocument::open(const QString& path) {
    const QByteArray data = readFile(path);
    return std::unique_ptr<FmodDocument>(new FmodDocument(path, fev_parse(view(data)), FsbBanks(QFileInfo(path).absolutePath()), data));
}

std::optional<FevPlayMode> FmodDocument::playMode(const FevSoundDefinitionConfig& config) const {
    if (fev_.version < 0x00410000) return config.play_mode;
    FevPlayMode mode;
    if (fev_play_mode_from_v41(static_cast<uint32_t>(config.play_mode), mode)) return mode;
    return {};
}

QByteArray FmodDocument::bytes() const {
    const auto d = fev_write(fev_);
    return {reinterpret_cast<const char*>(d.data()), qsizetype(d.size())};
}

std::unique_ptr<Document> FmodDocument::duplicate() const {
    std::unique_ptr<FmodDocument> copy(new FmodDocument(path_, fev_, banks_, saved_));
    copy->path_.clear();
    copy->undoStack().resetClean();
    return copy;
}

void FmodDocument::put(const Pieces& p) {
    for (const auto& [i, e] : p.events) *events_.at(size_t(i)) = e;
    for (const auto& [i, v] : p.categories) {
        auto& c = *categories_.at(size_t(i));
        c.volume = v.volume;
        c.pitch = v.pitch;
        c.max_streams = v.maxStreams;
        c.max_playback_behavior = v.behavior;
    }
    if (p.configs) fev_.sound_definition_configs = *p.configs;
    for (const auto& [i, d] : p.definitions) fev_.sound_definitions.at(size_t(i)) = d;
    for (const auto& [i, r] : p.reverbs) fev_.reverb_definitions.at(size_t(i)) = r;
    if (p.music) {
        fev_.music_data = *p.music;
        readMusic();
    }
    for (const auto& [bank, index, sample] : p.samples) banks_.setSample(bank, index, sample);
    emit contentsChanged();
}

// The whole project, small enough to keep many of them.
struct FmodDocument::State {
    QByteArray project;  // qCompress()ed
    std::map<std::string, FsbBanks::Order> orders;
    Samples samples;  // by their places before the edit
    FmodPlace focus;
};

class StructureEdit : public QUndoCommand {
public:
    StructureEdit(FmodDocument* doc, const QString& what, FmodDocument::State before, FmodDocument::State after)
        : QUndoCommand(what), doc_(doc), before_(std::move(before)), after_(std::move(after)) {}
    void undo() override {
        doc_->banks_.setOrders(before_.orders);
        doc_->put(before_);
    }
    void redo() override {
        doc_->banks_.setOrders(before_.orders);
        doc_->put(after_);
    }

private:
    FmodDocument* doc_;
    FmodDocument::State before_, after_;
};

void FmodDocument::put(const State& s) {
    for (const auto& [bank, index, sample] : s.samples) banks_.setSample(bank, index, sample);
    banks_.setOrders(s.orders);
    fev_ = fev_parse(view(qUncompress(s.project)));
    listObjects();
    readMusic();
    focus_ = s.focus;
    ++structure_;
    emit contentsChanged();
}

void FmodDocument::edit(const QString& what, const FmodPlace& before, const Change& change, const Samples& samples) {
    State old, now;
    for (const auto& [bank, index, sample] : samples) old.samples.emplace_back(bank, index, banks_.keep(bank, index));
    now.samples = samples;
    old.focus = before;
    old.orders = banks_.orders();
    FevFile fev = fev_;
    try {
        for (const auto& [bank, index, sample] : samples) banks_.setSample(bank, index, sample);
        now.focus = change(fev);
        fev_finish_edit(fev, fev_);
        // What cannot be written, or read again, is no edit.
        const auto written = fev_write(fev);
        if (fev_write(fev_parse(written)) != written) throw failure("The project would not be the same after saving it.");
        now.project = qCompress(written.data(), qsizetype(written.size()), 1);
    } catch (...) {
        banks_.setOrders(old.orders);
        for (const auto& [bank, index, sample] : old.samples) banks_.setSample(bank, index, sample);
        throw;
    }
    old.project = qCompress(bytes(), 1);
    now.orders = banks_.orders();
    // Banks that were read only now had their file's samples.
    for (const auto& [bank, order] : now.orders)
        if (!old.orders.count(bank)) old.orders[bank] = banks_.orderInFile(bank);
    if (old.project == now.project && old.orders == now.orders && samples.empty()) return;
    undoStack().push(new StructureEdit(this, what, std::move(old), std::move(now)));
}

// The objects are only read through it, except by set() in copies of its own.
FmodObject FmodDocument::object(const FmodPlace& p) const {
    FmodObject o;
    o.part = p.part;
    o.sound = p.sound;
    const size_t i = size_t(p.index);
    switch (p.kind) {
    case FmodPlace::Nothing: case FmodPlace::Group: case FmodPlace::Bank: break;
    case FmodPlace::Music: case FmodPlace::Cue: case FmodPlace::Theme: case FmodPlace::Segment: case FmodPlace::Link:
    case FmodPlace::MusicParameter: case FmodPlace::Timeline: case FmodPlace::Scene: return object(p, const_cast<FdpMusic&>(music_));
    case FmodPlace::Event: o.event = events_.at(i); break;
    case FmodPlace::Category: o.category = categories_.at(i); break;
    case FmodPlace::Reverb: if (p.index >= 0) o.reverb = &const_cast<FevFile&>(fev_).reverb_definitions.at(i); break;
    case FmodPlace::Definition: {
        auto& fev = const_cast<FevFile&>(fev_);
        o.definition = &fev.sound_definitions.at(i);
        if (o.definition->config_index < fev.sound_definition_configs.size()) o.config = &fev.sound_definition_configs[o.definition->config_index];
        break;
    }
    }
    return o;
}

FmodObject FmodDocument::object(const FmodPlace& p, FdpMusic& music) {
    FmodObject o;
    const auto id = uint32_t(p.index);
    if (p.kind == FmodPlace::Music) o.music = &music;
    if (p.kind == FmodPlace::Theme) o.theme = fdp_theme(music, id);
    if (p.kind == FmodPlace::Segment) o.segment = fdp_segment(music, id);
    if (p.kind == FmodPlace::Link) o.link = fdp_link(music, id);
    return o;
}

float FmodDocument::segmentLength(const FdpMusicSegment& s) {
    double longest = 0;
    for (const auto& f : s.samples) longest = std::max(longest, seconds(banks_.sample(f.bank_name, f.index).header));
    return float(fdp_segment_seconds(longest, double(s.sgmd.beats_per_minute), false));
}

namespace {

// Whether the setting is one of this object's.
bool fits(const Setting& s, const FmodPlace& p, const FmodObject& o) {
    const auto below = [](int i, size_t n) { return i >= 0 && size_t(i) < n; };
    if (s.kind == "event") return o.event;
    if (s.kind == "parameter") return o.event && below(p.part, o.event->parameters.size());
    if (s.kind == "layer") return o.event && below(p.part, o.event->layers.size());
    if (s.kind == "sound") return o.event && below(p.part, o.event->layers.size()) && below(p.sound, o.event->layers[size_t(p.part)].sound_instances.size());
    if (s.kind == "category") return o.category;
    if (s.kind == "sound definition") return o.config;
    if (s.kind == "waveform")
        return o.definition && below(p.part, o.definition->waveforms.size()) &&
               (s.field == "weight" || std::holds_alternative<FevOscillatorParams>(o.definition->waveforms[size_t(p.part)].params));
    if (s.kind == "reverb") return o.reverb;
    if (s.kind == "interactive") return o.music && o.music->has_settings;
    if (s.kind == "theme") return o.theme;
    if (s.kind == "segment") return o.segment;
    if (s.kind == "link") return o.link;
    return false;
}

} // namespace

std::optional<double> FmodDocument::value(const FmodPlace& place, const Setting& s) const {
    const FmodObject o = object(place);
    if (!s.canEdit(fev_.version) || !fits(s, place, o)) return {};
    // Only complex events store these.
    if (o.event && o.event->event_type == FevEventType::SIMPLE && (s.kind == "layer" || s.kind == "parameter")) return {};
    if (s.kind == "sound definition" && s.field == "play mode") {
        const auto mode = playMode(*o.config);
        // A newer file can have one that this program knows no name for.
        return mode ? double(static_cast<uint32_t>(*mode)) : -1.0;
    }
    return s.get(o);
}

QString FmodDocument::set(const QList<FmodPlace>& places, const Setting& s, double stored) {
    if (stored == 0) stored = 0;  // no negative zero
    if (!places.isEmpty() && places[0].ofMusic()) return setMusic(places, s, stored);
    const bool playModes = s.kind == "sound definition" && s.field == "play mode";
    if (playModes && fev_.version >= 0x00410000) stored = fev_play_mode_to_v41(static_cast<FevPlayMode>(uint32_t(stored)));
    Pieces before, after;
    QString wrong;
    // Changes a copy; true if that made a difference.
    auto change = [&](const FmodObject& old, const FmodObject& copy) {
        const double was = s.get(old);
        s.set(copy, stored);
        if (s.get(copy) == was) return false;
        if (wrong.isEmpty() && problem(old).isEmpty()) wrong = problem(copy);
        return true;
    };
    std::map<uint32_t, std::vector<int>> byConfig;
    for (const auto& p : places) {
        FmodObject old = object(p), copy = old;
        if (!value(p, s)) return "One of the selected objects does not have this setting.";
        if (old.event) {
            FevEvent e = *old.event;
            copy.event = &e;
            if (!change(old, copy)) continue;
            // Where sounds lie decides how they fade into each other, and whether it is a simple event.
            if (s.kind == "sound" && (s.field == "start" || s.field == "length")) fev_tidy_event(e);
            before.events.emplace(p.index, *old.event);
            after.events.emplace(p.index, std::move(e));
        } else if (old.category) {
            auto values = [](const FevEventCategory& c) { return CategoryValues{c.volume, c.pitch, c.max_streams, c.max_playback_behavior}; };
            FevEventCategory c;
            c.volume = old.category->volume;
            c.pitch = old.category->pitch;
            c.max_streams = old.category->max_streams;
            c.max_playback_behavior = old.category->max_playback_behavior;
            copy.category = &c;
            if (!change(old, copy)) continue;
            before.categories.emplace(p.index, values(*old.category));
            after.categories.emplace(p.index, values(c));
        } else if (old.reverb) {
            FevReverbDefinition r = *old.reverb;
            copy.reverb = &r;
            if (!change(old, copy)) continue;
            fev_tidy_reverb(r);
            before.reverbs.emplace(p.index, *old.reverb);
            after.reverbs.emplace(p.index, std::move(r));
        } else if (s.kind == "waveform") {
            FevSoundDefinition d = *old.definition;
            copy.definition = &d;
            if (!change(old, copy)) continue;
            before.definitions.emplace(p.index, *old.definition);
            after.definitions.emplace(p.index, std::move(d));
        } else {
            auto& list = byConfig[old.definition->config_index];
            if (std::find(list.begin(), list.end(), p.index) == list.end()) list.push_back(p.index);
        }
    }
    // Sound definitions with the same settings share them in the file.
    if (!byConfig.empty()) {
        std::vector<FevSoundDefinitionConfig> configs = fev_.sound_definition_configs;
        for (const auto& [index, definitions] : byConfig) {
            FevSoundDefinitionConfig was = fev_.sound_definition_configs[index], now = was;
            FmodObject old, copy;
            old.config = &was;
            copy.config = &now;
            if (!change(old, copy)) continue;
            const auto all = std::count_if(fev_.sound_definitions.begin(), fev_.sound_definitions.end(),
                                           [i = index](const FevSoundDefinition& d) { return d.config_index == i; });
            if (size_t(all) == definitions.size()) {
                configs[index] = now;
                continue;
            }
            auto same = std::find(configs.begin(), configs.end(), now);
            if (same == configs.end()) same = configs.insert(same, now);
            for (const int i : definitions) {
                FevSoundDefinition d = fev_.sound_definitions[size_t(i)];
                before.definitions.emplace(i, d);
                d.config_index = uint32_t(same - configs.begin());
                after.definitions.emplace(i, std::move(d));
            }
        }
        if (configs != fev_.sound_definition_configs) {
            before.configs = fev_.sound_definition_configs;
            after.configs = std::move(configs);
        }
    }
    if (!wrong.isEmpty()) return wrong;
    if (after.events.empty() && after.categories.empty() && after.definitions.empty() && after.reverbs.empty() && !after.configs) return {};
    undoStack().push(new FmodEdit(this, s.name, std::move(before), std::move(after)));
    return {};
}

QString FmodDocument::setMusic(const QList<FmodPlace>& places, const Setting& s, double stored) {
    FdpMusic music = music_;
    bool changed = false;
    for (const auto& p : places) {
        if (!value(p, s)) return "One of the selected objects does not have this setting.";
        const FmodObject o = object(p, music);
        const double was = s.get(o);
        s.set(o, stored);
        if (s.get(o) == was) continue;
        changed = true;
        if (s.kind != "segment" || s.field != "tempo (BPM)") continue;
        try {
            o.segment->sgmd.length_seconds = segmentLength(*o.segment);
        } catch (const std::exception& e) {
            return QString("The length of the segment follows from its files and its tempo. ") + e.what();
        }
    }
    if (!changed) return {};
    Pieces before, after;
    before.music = fev_.music_data;
    after.music = fdp_music_data(music);
    undoStack().push(new FmodEdit(this, s.name, std::move(before), std::move(after)));
    return {};
}

QString describeSample(const FsbSampleHeader& h) {
    const QString encoding = (h.mode & 0x200) ? ((h.mode & 0x10000000) ? "MPEG Layer III" : "MPEG Layer II") : (h.mode & 0x10) ? "16-bit PCM" : "unknown encoding";
    return QString("%1, %2, %3 Hz, %4").arg(encoding, seconds(seconds(h))).arg(h.default_freq).arg(channels(h.num_channels));
}

QStringList FmodDocument::users(const std::string& bank, uint32_t index) {
    const auto use = fev_sample_use(fev_, bank, index, banks_.sample(bank, index).header);
    QStringList out;
    const QSet<size_t> definitions(use.definitions.begin(), use.definitions.end());
    for (size_t i = 0; i < events_.size(); ++i) {
        bool plays = false;
        for (const auto& l : events_[i]->layers)
            for (const auto& s : l.sound_instances) plays |= definitions.contains(s.sound_definition_index);
        if (plays) out << "Event " + eventPaths_[i];
    }
    for (const size_t d : use.definitions) out << "Sound definition " + QString::fromStdString(fev_.sound_definitions[d].name);
    for (const uint32_t s : use.segments) out << QString("Music segment %1").arg(s);
    return out;
}

FsbSound soundFor(const QString& file, const QString& shownName, const std::function<bool(const FsbSound&)>& plays, QStringList& notes) {
    const QByteArray data = readFile(file);
    const bool container = data.startsWith("RIFF") || data.startsWith("OggS");
    if (!container) {
        try {
            FsbSound s = fsb_sound_from_mpeg(view(data));
            if (plays(s)) {
                notes << "The MPEG audio is kept as it is. Encoders put some milliseconds of silence before the sound: a loop can have a gap.";
                return s;
            }
            notes << "The bank holds 16-bit PCM, and FMOD cannot play both in one bank. The MPEG audio is decoded.";
        } catch (const FsbError& e) {
            notes << QString("Its MPEG audio is decoded, because %1.").arg(e.what());
        }
    }
    const Pcm16 pcm = decodeSound16(data, shownName);
    FsbSound s = fsb_sound_from_pcm16(pcm.samples, pcm.channels, pcm.rate);
    if (pcm.hasLoop) {
        s.loop_start = pcm.loopStart;
        s.loop_end = pcm.loopEnd;
        notes << QString("The loop marked in the file is used: frames %1 to %2.").arg(pcm.loopStart).arg(pcm.loopEnd);
    }
    return s;
}

SoundSwap FmodDocument::planSwap(const std::string& bank, uint32_t index, const QString& file, const QString& shownName) {
    SoundSwap p;
    p.bank = bank;
    p.index = index;
    p.file = shownName.isEmpty() ? QFileInfo(file).fileName() : shownName;
    const FsbSampleHeader old = banks_.sample(bank, index).header;
    p.name = QString::fromStdString(old.name);
    const auto samples = banks_.header(bank).samples;
    auto plays = [&](const FsbSound& s) {
        auto all = samples;
        all[index] = fsb_header_for(old, s);
        return fsb_mix_plays(all);
    };
    p.sound = soundFor(file, p.file, plays, p.notes);
    p.wholeBank = !plays(p.sound);

    const FsbSampleHeader now = fsb_header_for(old, p.sound);
    if (now.num_channels != old.num_channels) p.differences << "Channels: " + channels(old.num_channels) + " before, " + channels(now.num_channels) + " now";
    if (now.default_freq != old.default_freq) p.differences << QString("Frequency: %1 Hz before, %2 Hz now").arg(old.default_freq).arg(now.default_freq);
    // MPEG frames make a sound up to 1152 samples longer.
    if (std::abs(seconds(now) - seconds(old)) > 0.0005) p.differences << "Length: " + seconds(seconds(old)) + " before, " + seconds(seconds(now)) + " now";
    if ((now.mode ^ old.mode) & 0x10040210) p.differences << "Encoding: " + describeSample(old).section(", ", 0, 0) + " before, " + describeSample(now).section(", ", 0, 0) + " now";
    for (size_t i = 0; i < samples.size(); ++i) {
        p.bankBefore += samples[i].compressed_size;
        p.bankAfter += i == index ? now.compressed_size : p.wholeBank ? uint64_t(samples[i].length_samples) * samples[i].num_channels * 2 : samples[i].compressed_size;
    }
    if (p.wholeBank && p.bankAfter > (1u << 30))
        throw failure("It would become 16-bit PCM, and with it the whole bank, which would then be larger than 1 GB. An .mp3 or .mp2 file with a constant bitrate goes in as it is.");
    p.users = users(bank, index);
    return p;
}

FmodDocument::Samples FmodDocument::asPcm(const std::string& bank, std::optional<uint32_t> but) {
    Samples out;
    const auto samples = banks_.header(bank).samples;
    for (uint32_t i = 0; i < samples.size(); ++i) {
        if (i == but || !(samples[i].mode & 0x200)) continue;
        const Pcm16 pcm = banks_.allFrames(bank, i);
        FsbSound s = fsb_sound_from_pcm16(pcm.samples, pcm.channels, pcm.rate);
        s.loop_start = samples[i].loop_start;
        s.loop_end = samples[i].loop_end;
        const BankSample old = banks_.sample(bank, i);
        out.emplace_back(bank, i, BankSample{fsb_header_for(old.header, s), std::make_shared<const std::vector<uint8_t>>(s.audio), true, old.source});
    }
    return out;
}

void FmodDocument::swap(const SoundSwap& p) {
    Pieces before, after;
    if (p.wholeBank)
        for (auto& [bank, i, sample] : asPcm(p.bank, p.index)) {
            before.samples.emplace_back(bank, i, banks_.keep(bank, i));
            after.samples.emplace_back(bank, i, std::move(sample));
        }
    const BankSample old = banks_.keep(p.bank, p.index);
    before.samples.emplace_back(p.bank, p.index, old);
    after.samples.emplace_back(p.bank, p.index,
                               BankSample{fsb_header_for(old.header, p.sound), std::make_shared<const std::vector<uint8_t>>(p.sound.audio), false, old.source});

    // The lengths that the project notes.
    FevFile next = fev_;
    fev_set_sample_length(next, p.bank, p.index, banks_.sample(p.bank, p.index).header, p.sound.frames, p.sound.rate,
                          [&](const std::string& bank, uint32_t i) {
                              if (i == p.index && QString::fromStdString(bank).compare(QString::fromStdString(p.bank), Qt::CaseInsensitive) == 0)
                                  return double(p.sound.frames) / p.sound.rate;
                              return seconds(banks_.sample(bank, i).header);
                          });
    for (size_t i = 0; i < next.sound_definitions.size(); ++i) {
        const auto& a = fev_.sound_definitions[i].waveforms;
        const auto& b = next.sound_definitions[i].waveforms;
        bool same = true;
        for (size_t k = 0; k < a.size(); ++k) {
            const auto* x = std::get_if<FevWavetableParams>(&a[k].params);
            const auto* y = std::get_if<FevWavetableParams>(&b[k].params);
            same &= !x || x->length_ms == y->length_ms;
        }
        if (same) continue;
        before.definitions.emplace(int(i), fev_.sound_definitions[i]);
        after.definitions.emplace(int(i), next.sound_definitions[i]);
    }
    if (!fev_sample_use(fev_, p.bank, p.index, banks_.sample(p.bank, p.index).header).segments.empty()) {
        before.music = fev_.music_data;
        after.music = std::move(next.music_data);
    }
    undoStack().push(new FmodEdit(this, "Sound of " + p.name, std::move(before), std::move(after)));
}

Pcm16 FmodDocument::exportSample(const std::string& bank, uint32_t index) {
    // What plays it says how long it was, and whether its loop points follow the file's.
    const auto use = fev_sample_use(fev_, bank, index, banks_.sample(bank, index).header);
    const QString name = QString::fromStdString(bank);
    uint32_t ms = 0;
    for (const size_t d : use.definitions)
        for (const auto& w : fev_.sound_definitions[d].waveforms)
            if (const auto* t = std::get_if<FevWavetableParams>(&w.params))
                if (t->bank_sample_index == index && name.compare(QString::fromStdString(t->bank_name), Qt::CaseInsensitive) == 0) ms = t->length_ms;
    bool looped = false;
    for (const auto* e : events_)
        for (const auto& l : e->layers)
            for (const auto& s : l.sound_instances)
                looped |= (uint32_t(s.loop_mode) & 0xff) != 1 && std::find(use.definitions.begin(), use.definitions.end(), s.sound_definition_index) != use.definitions.end();
    return banks_.pcm16(bank, index, ms, looped);
}

std::vector<FmodChange> FmodDocument::changes() const {
    if (!projectChanged()) return {};
    return fmod_diff(fmod_tree(savedProject()), fmod_tree(fev_));
}

FevFile FmodDocument::savedProject() const { return fev_parse(view(saved_)); }

std::vector<FmodDocument::SampleChange> FmodDocument::sampleChanges() const {
    std::vector<SampleChange> out;
    for (const auto& b : fev_.banks)
        for (const uint32_t i : banks_.changed(b.name)) {
            const BankSample now = banks_.current(b.name, i);
            out.push_back({b.name, i, banks_.inFile(b.name, i).header, now.header, now.reencoded});
        }
    return out;
}

QList<SavedFile> FmodDocument::filesToSave(const QString& to, bool allBanks) const {
    QList<SavedFile> files;
    auto add = [&](const QString& from, const QString& target, const std::string& bank) {
        SavedFile f;
        f.from = from;
        f.to = target;
        f.bank = bank;
        f.exists = QFileInfo::exists(target);
        if (f.exists && !QFileInfo::exists(backupPath(target))) f.backup = backupPath(target);
        files.append(f);
    };
    const QFileInfo target(to);
    const bool samePlace = !path_.isEmpty() && QFileInfo(path_).absoluteFilePath() == target.absoluteFilePath();
    if (!samePlace || projectChanged()) add(path_, target.absoluteFilePath(), {});
    const QDir folder(target.absolutePath());
    const QStringList there = folder.entryList({"*.fsb"}, QDir::Files);
    QSet<QString> seen;
    for (const auto& b : fev_.banks) {
        const QString from = banks_.file(b.name), name = QString::fromStdString(b.name).toLower();
        if ((from.isEmpty() && !banks_.isNew(b.name)) || seen.contains(name)) continue;
        seen.insert(name);
        // A bank already in the folder can be written in another case.
        QString file = from.isEmpty() ? QString::fromStdString(b.name) + ".fsb" : QFileInfo(from).fileName();
        for (const QString& t : there)
            if (QFileInfo(t).completeBaseName().toLower() == name) file = t;
        const QString at = folder.absoluteFilePath(file);
        if (banks_.isChanged(b.name) || (allBanks && at != from)) add(from, at, b.name);
    }
    return files;
}

void FmodDocument::saveProject(const QString& to, bool allBanks) {
    const auto files = filesToSave(to, allBanks);
    if (!files.isEmpty() && !path_.isEmpty() && QFileInfo(to).absoluteFilePath() == QFileInfo(path_).absoluteFilePath() && QFileInfo::exists(path_) &&
        readFile(path_) != saved_)
        throw failure(QFileInfo(path_).fileName() + " was changed by another program since it was opened. Save as keeps both.");
    SafeFiles writer;
    for (const auto& f : files) {
        if (f.bank.empty()) {
            const QByteArray data = bytes();
            writer.add(f.to, f.backup, view(data), [&](const QString& written) {
                const QByteArray there = readFile(written);
                const FevFile again = fev_parse(view(there));
                return there == data && fev_write(again) == std::vector<uint8_t>(view(data).begin(), view(data).end()) &&
                       fmod_diff(fmod_tree(again), fmod_tree(fev_)).empty();
            });
        } else {
            std::array<uint32_t, 2> checksum{};
            for (const auto& b : fev_.banks)
                if (b.name == f.bank) checksum = {b.fsb_checksum[0], b.fsb_checksum[1]};
            writer.add(f.to, f.backup, banks_.bytes(f.bank, checksum), [&](const QString& written) { return banks_.holds(f.bank, written); });
        }
    }
    writer.commit();
    for (const auto& f : files) {
        if (f.bank.empty()) saved_ = bytes();
        else banks_.saved(f.bank, f.to);
    }
    path_ = QFileInfo(to).absoluteFilePath();
    undoStack().setClean();
    emit changed();
}

bool inGameFolder(const QString& path) {
    QDir d = QFileInfo(path).absoluteDir();
    if (d.absolutePath().contains("/res/audio", Qt::CaseInsensitive)) return true;
    for (int i = 0; i < 12; ++i) {
        if (!d.entryList({"legouniverse.exe"}, QDir::Files).isEmpty()) return true;  // case does not matter
        if (!d.cdUp()) break;
    }
    return false;
}

} // namespace audio_editor
