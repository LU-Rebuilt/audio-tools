#pragma once
// A small FMOD project made by the tests: two banks' worth of settings in one, no game data.

#include "fmod/fev/fev_edit.h"
#include "fmod/fev/fev_types.h"
#include "fmod/fev/fev_writer.h"
#include "fmod/fsb/fsb_reader.h"
#include "fmod/fsb/fsb_swap.h"
#include "fmod/fsb/fsb_writer.h"

#include <QByteArray>
#include <QString>

#include <algorithm>
#include <cstring>

namespace fmod_samples {

using namespace lu::assets;

inline void setWord(uint8_t (&raw)[4], uint32_t v) {
    for (int i = 0; i < 4; ++i) raw[i] = uint8_t(v >> (8 * i));
}

// "Flat" (1 s, 0.5 all along), "Quiet" (0.5 s, 0.25), "Tone" (MPEG layer 2) at 8000, 8000 and 22050 Hz.
inline QByteArray bank(const QByteArray& mpeg, bool encrypted = true) {
    FsbFile fsb;
    fsb.magic = FSB4_MAGIC;
    fsb.version = 0x00040000;
    fsb.mode = 0x40;
    std::vector<std::vector<uint8_t>> audio;
    auto add = [&](const char* name, uint32_t frames, uint32_t rate, uint32_t mode, std::vector<uint8_t> data) {
        FsbSampleHeader s;
        s.name = name;
        s.length_samples = frames;
        s.compressed_size = uint32_t(data.size());
        s.loop_end = frames - 1;
        s.mode = mode;
        s.default_freq = rate;
        s.num_channels = 1;
        s.max_distance = 10000;
        fsb.samples.push_back(s);
        fsb.data_size += (s.compressed_size + 31) & ~31u;
        audio.push_back(std::move(data));
    };
    auto pcm = [](uint32_t frames, int16_t value) {
        std::vector<uint8_t> d;
        for (uint32_t i = 0; i < frames; ++i) { d.push_back(uint8_t(value)); d.push_back(uint8_t(uint16_t(value) >> 8)); }
        return d;
    };
    add("Flat", 8000, 8000, 0x31, pcm(8000, 16384));
    add("Quiet", 4000, 8000, 0x31, pcm(4000, 8192));
    size_t frames = 0;
    const std::vector<uint8_t> m(mpeg.begin(), mpeg.end());
    for (size_t at = 0; at < m.size();) {
        const size_t n = fsb_mpeg_frame_size(m, at);
        if (!n) break;
        at += n;
        frames += 1152;
    }
    add("Tone", uint32_t(frames), 22050, 0x221, m);
    fsb.num_samples = uint32_t(fsb.samples.size());
    fsb.sample_header_size = fsb.num_samples * 80 + uint32_t(fsb_header_padding(fsb.num_samples * 80));
    fsb.sample_header_padding.resize(fsb_header_padding(fsb.num_samples * 80));
    fsb.data_offset = 48 + fsb.sample_header_size;
    auto bytes = fsb_write_samples(fsb, audio);
    if (encrypted) bytes = fsb_encrypt(bytes);
    return {reinterpret_cast<const char*>(bytes.data()), qsizetype(bytes.size())};
}

// A bank of these sounds.
inline QByteArray bankOf(const std::vector<std::pair<std::string, FsbSound>>& sounds, bool encrypted = true) {
    FsbFile fsb;
    fsb.magic = FSB4_MAGIC;
    fsb.version = 0x00040000;
    fsb.mode = 0x40;
    std::vector<std::vector<uint8_t>> audio;
    for (const auto& [name, sound] : sounds) {
        FsbSampleHeader s;
        s.name = name;
        s.max_distance = 10000;
        fsb.samples.push_back(fsb_header_for(s, sound));
        fsb.data_size += (fsb.samples.back().compressed_size + 31) & ~31u;
        audio.push_back(sound.audio);
    }
    fsb.num_samples = uint32_t(fsb.samples.size());
    fsb.sample_header_padding.resize(fsb_header_padding(fsb.num_samples * 80));
    fsb.sample_header_size = fsb.num_samples * 80 + uint32_t(fsb.sample_header_padding.size());
    fsb.data_offset = 48 + fsb.sample_header_size;
    fsb.header_reserved = fsb_header_md5(fsb);
    auto bytes = fsb_write_samples(fsb, audio);
    if (encrypted) bytes = fsb_encrypt(bytes);
    return {reinterpret_cast<const char*>(bytes.data()), qsizetype(bytes.size())};
}

inline FevWaveform wave(const char* file, uint32_t index, uint32_t ms, uint32_t weight = 100) {
    FevWaveform w;
    w.weight = weight;
    FevWavetableParams p;
    p.filename = file;
    p.bank_name = "Test_Bank";
    p.bank_sample_index = index;
    p.length_ms = ms;
    w.params = p;
    return w;
}

inline FevSoundInstance instance(uint16_t definition, FevSoundLoopMode loop, float from = 0, float length = 1) {
    FevSoundInstance i;
    i.sound_definition_index = definition;
    i.start_position = from;
    i.length = length;
    i.loop_mode = loop;
    i.fade_in_type = i.fade_out_type = 2;
    return i;
}

inline FevEvent event(const char* name, FevEventType type = FevEventType::COMPLEX) {
    FevEvent e;
    e.name = name;
    e.event_type = type;
    for (size_t i = 0; i < sizeof e.guid && name[i]; ++i) e.guid[i] = uint8_t(name[i]);
    e.volume = 1;
    e.spawn_intensity = 1;
    e.threed_min_distance = 10;
    e.threed_max_distance = 100;
    e.threed_cone_inside_angle = e.threed_cone_outside_angle = 360;
    e.threed_cone_outside_volume = 1;
    e.speaker_l = e.speaker_r = 1;
    setWord(e.threed_flags.raw, 0x00180008);
    e.threed_flags.mode_2d = true;
    setWord(e.event_flags.raw, 0x00080000);
    e.event_flags.oneshot = true;
    e.category = "SFX";
    e.category_instance_count = 1;
    return e;
}

inline FevEventParameter parameter(const char* name, float max, uint32_t flags, float velocity = 0) {
    FevEventParameter p;
    p.name = name;
    p.maximum_value = max;
    p.velocity = velocity;
    setWord(p.flags.raw, flags);
    return p;
}

inline FevLayer layer(int parameter = -1) {
    FevLayer l;
    l.layer_flags[0] = 2;
    l.control_parameter_index = int16_t(parameter);
    return l;
}

inline FevEffectEnvelope curve(uint32_t flags, int parameter, std::vector<FevEffectEnvelopePoint> points) {
    FevEffectEnvelope e;
    e.envelope_flags = flags;
    e.control_parameter_index = parameter;
    e.points = std::move(points);
    return e;
}

// Sound definitions: 0 "/a/Flat" plays Flat; 1 "/a/Both" plays Flat and Quiet in turn; 2 "/Tone".
inline FevFile project() {
    FevFile f;
    f.version = FEV_VERSION;
    f.project_name = "Test_Project";
    FevBank b;
    b.name = "Test_Bank";
    b.max_streams = 32;
    const auto sum = fsb_bank_checksum(std::vector<std::string>{"sounds/Flat.wav", "sounds/Quiet.wav", "sounds/Tone.wav"});
    b.fsb_checksum[0] = sum[0];
    b.fsb_checksum[1] = sum[1];
    f.banks.push_back(b);
    f.root_category.name = "master";
    FevEventCategory c;
    c.name = "SFX";
    c.volume = 0.5f;
    f.root_category.subcategories.push_back(c);
    FevSoundDefinitionConfig k;
    k.play_mode = FevPlayMode::SEQUENTIAL_EVENT_RESTART;
    k.maximum_spawned_sounds = 1;
    k.volume = 1;
    k.volume_rand_method = k.pitch_rand_method = 1;
    k.volume_random_min = k.volume_random_max = k.volume_randomization = 1;
    f.sound_definition_configs.push_back(k);
    f.sound_definitions.push_back({"/a/Flat", -1, 0, {wave("sounds/Flat.wav", 0, 1000)}});
    f.sound_definitions.push_back({"/a/Both", -1, 0, {wave("sounds/Flat.wav", 0, 1000), wave("sounds/Quiet.wav", 1, 500)}});
    f.sound_definitions.push_back({"/Tone", -1, 0, {wave("sounds/Tone.wav", 2, 500)}});

    FevEventGroup g;
    g.name = "Effects";
    FevEvent simple = event("Bang", FevEventType::SIMPLE);
    simple.layers.push_back({});
    simple.layers[0].sound_instances.push_back(instance(0, FevSoundLoopMode::ONESHOT));
    g.events.push_back(simple);

    // A loop with a volume curve over the distance, and an effect the program cannot play.
    FevEvent hum = event("Hum");
    hum.event_flags = {};
    setWord(hum.threed_flags.raw, 0x04080010);
    hum.threed_flags = {};
    setWord(hum.threed_flags.raw, 0x04080010);
    hum.threed_flags.mode_3d = true;
    hum.fade_out_time = 200;
    hum.parameters.push_back(parameter("(distance)", 50, 3));
    FevLayer l = layer(0);
    l.sound_instances.push_back(instance(2, FevSoundLoopMode::LOOP_AND_CUTOFF));
    l.effect_envelopes.push_back(curve(0xc, 0, {{0, 1, FevCurveShape::LINEAR}, {1, 0, FevCurveShape::LINEAR}}));
    FevEffectEnvelope pass = curve(0x4, 0, {{0, 1, FevCurveShape::LINEAR}});
    pass.name = "FMOD Lowpass Simple";
    l.effect_envelopes.push_back(pass);
    hum.layers.push_back(l);
    hum.parameters[0].envelope_count = 2;
    g.events.push_back(hum);
    for (auto& e : g.events) fev_tidy_event(e);
    FevEventGroup root;
    root.name = "Root";
    root.subgroups.push_back(g);
    f.event_groups.push_back(root);
    return f;
}

inline QByteArray fev(const FevFile& f) {
    const auto d = fev_write(f);
    return {reinterpret_cast<const char*>(d.data()), qsizetype(d.size())};
}

} // namespace fmod_samples
