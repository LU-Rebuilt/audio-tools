#include "fmod_settings.h"

#include <QHash>

#include <cmath>
#include <limits>

namespace audio_editor {

using namespace lu::assets;

namespace {

QString number(double v) { return QString::number(v == 0 ? 0 : v, 'g', 6); }

uint32_t word(const uint8_t (&raw)[4]) { return uint32_t(raw[0]) | uint32_t(raw[1]) << 8 | uint32_t(raw[2]) << 16 | uint32_t(raw[3]) << 24; }
void setWord(uint8_t (&raw)[4], uint32_t v) { for (int i = 0; i < 4; ++i) raw[i] = uint8_t(v >> (8 * i)); }

// The object that has the value.
FevEvent& event(const FmodObject& o) { return *o.event; }
FevEventCategory& category(const FmodObject& o) { return *o.category; }
FevSoundDefinitionConfig& config(const FmodObject& o) { return *o.config; }
FevWaveform& waveform(const FmodObject& o) { return o.definition->waveforms.at(size_t(o.part)); }
FevOscillatorParams& oscillator(const FmodObject& o) { return std::get<FevOscillatorParams>(waveform(o).params); }
FevReverbDefinition& reverb(const FmodObject& o) { return *o.reverb; }
FevEventParameter& parameter(const FmodObject& o) { return o.event->parameters.at(size_t(o.part)); }
FevLayer& layer(const FmodObject& o) { return o.event->layers.at(size_t(o.part)); }
FevMdSett& music(const FmodObject& o) { return o.music->settings; }
FevMdThmd& theme(const FmodObject& o) { return o.theme->thmd; }
FevMdSgmd& segment(const FmodObject& o) { return o.segment->sgmd; }
FdpMusicSegment& playlist(const FmodObject& o) { return *o.segment; }
FevSoundInstance& sound(const FmodObject& o) { return layer(o).sound_instances.at(size_t(o.sound)); }

struct Builder {
    QList<Setting> list;

    Setting& add(const char* kind, const char* field, const char* name, Unit unit) {
        Setting s;
        s.kind = kind;
        s.field = field;
        s.name = name;
        s.unit = unit;
        list.append(s);
        return list.last();
    }
    template <class Owner, class T>
    Setting& value(const char* kind, const char* field, const char* name, Unit unit, double lowest, double highest,
                   Owner& (*owner)(const FmodObject&), T Owner::*member) {
        Setting& s = add(kind, field, name, unit);
        s.lowest = lowest;
        s.highest = highest;
        s.whole = !std::is_floating_point_v<T>;
        s.get = [=](const FmodObject& o) { return static_cast<double>(owner(o).*member); };
        s.set = [=](const FmodObject& o, double v) { owner(o).*member = static_cast<T>(v); };
        return s;
    }
    template <class Owner, class T>
    Setting& choice(const char* kind, const char* field, const char* name, QList<QPair<QString, double>> choices,
                    Owner& (*owner)(const FmodObject&), T Owner::*member) {
        Setting& s = add(kind, field, name, Unit::Choice);
        s.choices = std::move(choices);
        s.get = [=](const FmodObject& o) { return static_cast<double>(static_cast<uint32_t>(owner(o).*member)); };
        s.set = [=](const FmodObject& o, double v) { owner(o).*member = static_cast<T>(static_cast<uint32_t>(v)); };
        return s;
    }
    // Some bits of the 3D flags, the event's flags or a parameter's.
    using Raw = uint8_t (&(*)(const FmodObject&))[4];
    Setting& bits(const char* kind, const char* field, const char* name, uint32_t mask, QList<QPair<QString, double>> choices, Raw raw) {
        Setting& s = add(kind, field, name, Unit::Choice);
        s.choices = std::move(choices);
        s.get = [=](const FmodObject& o) { return static_cast<double>(word(raw(o)) & mask); };
        s.set = [=](const FmodObject& o, double v) {
            setWord(raw(o), (word(raw(o)) & ~mask) | static_cast<uint32_t>(v));
            // The library keeps some of them a second time.
            if (o.event) {
                auto& f = o.event->threed_flags;
                const uint32_t m = word(f.raw);
                f.mode_2d = m & 0x08; f.mode_3d = m & 0x10;
                f.rolloff_logarithmic = m & 0x100000; f.rolloff_linear = m & 0x200000;
                f.position_head_relative = m & 0x40000; f.position_world_relative = m & 0x80000;
                f.ignore_geometry = m & 0x40000000;
                o.event->event_flags.oneshot = word(o.event->event_flags.raw) & 0x80000;
                for (auto& p : o.event->parameters) {
                    const uint32_t w = word(p.flags.raw);
                    p.flags.oneshot = w & 2; p.flags.oneshot_and_stop_event = w & 4; p.flags.loop = w & 8;
                    p.flags.keyoff_on_silence = w & 0x40;
                }
            }
        };
        return s;
    }
};

uint8_t (&modeFlags(const FmodObject& o))[4] { return o.event->threed_flags.raw; }
uint8_t (&eventFlags(const FmodObject& o))[4] { return o.event->event_flags.raw; }
uint8_t (&parameterFlags(const FmodObject& o))[4] { return parameter(o).flags.raw; }

QList<QPair<QString, double>> yesNo(double yes = 1, double no = 0) { return {{"yes", yes}, {"no", no}}; }

constexpr double kFar = 1000000, kLong = 3600000;  // no limit of FMOD's: enough for any world and any sound

QList<Setting> build() {
    Builder b;
    using E = FevEvent;
    using C = FevEventCategory;
    using D = FevSoundDefinitionConfig;
    using P = FevEventParameter;
    using S = FevSoundInstance;

    b.value("event", "volume", "Volume", Unit::Gain, -60, 0, event, &E::volume);
    b.value("event", "volume randomization", "Volume randomization", Unit::Loss, -60, 0, event, &E::volume_randomization);
    b.value("event", "pitch", "Pitch", Unit::Octaves, -4, 4, event, &E::pitch);
    b.value("event", "pitch randomization", "Pitch randomization", Unit::Octaves, 0, 4, event, &E::pitch_randomization);
    b.bits("event", "pitch randomization units", "Pitch randomization units", 0xC0000000u,
           {{"Octaves", 0}, {"Semitones", 0x40000000u}, {"Tones", 0x80000000u}}, eventFlags).bitsOf = "event flags";
    b.value("event", "priority", "Priority", Unit::Text, 0, 256, event, &E::priority);
    b.value("event", "max playbacks", "Max playbacks", Unit::Text, 0, 65535, event, &E::max_playbacks);
    b.choice("event", "max playbacks behaviour", "Max playbacks behaviour",
             {{"steal oldest", 1}, {"steal newest", 2}, {"steal quietest", 3}, {"just fail", 4}, {"just fail if quietest", 5}},
             event, &E::max_playbacks_behavior);
    b.value("event", "steal priority", "Steal priority", Unit::Text, 0, 10000, event, &E::steal_priority).since = 0x380000;
    b.bits("event", "mode", "Mode", 0x18, {{"2D", 0x08}, {"3D", 0x10}}, modeFlags);
    b.bits("event", "oneshot", "Oneshot", 0x80000, yesNo(0x80000), eventFlags);
    b.bits("event", "rolloff", "Rolloff", 0x04300000, {{"Logarithmic", 0x100000}, {"Linear", 0x200000}, {"Custom", 0x04000000}}, modeFlags).bitsOf = "mode flags";
    b.bits("event", "3D position", "3D position", 0xC0000, {{"World relative", 0x80000}, {"Head relative", 0x40000}}, modeFlags).bitsOf = "mode flags";
    b.bits("event", "ignore geometry", "Ignore geometry", 0x40000000u, yesNo(0x40000000u), modeFlags).bitsOf = "mode flags";
    b.value("event", "3D min distance", "3D min distance", Unit::Text, 0, kFar, event, &E::threed_min_distance);
    b.value("event", "3D max distance", "3D max distance", Unit::Text, 0, kFar, event, &E::threed_max_distance);
    b.value("event", "3D doppler factor", "3D doppler factor", Unit::Text, 0, 5, event, &E::threed_doppler_factor);
    b.value("event", "3D speaker spread", "3D speaker spread", Unit::Degrees, 0, 360, event, &E::threed_speaker_spread);
    b.value("event", "3D pan level", "3D pan level", Unit::Text, 0, 1, event, &E::threed_pan_level);
    b.value("event", "3D position randomization", "3D position randomization", Unit::Text, 0, kFar, event, &E::threed_position_randomization);
    b.value("event", "3D position randomization min", "3D position randomization min", Unit::Text, 0, kFar, event, &E::position_randomization_min).since = 0x440000;
    b.value("event", "cone inside angle", "Cone inside angle", Unit::Degrees, 0, 360, event, &E::threed_cone_inside_angle);
    b.value("event", "cone outside angle", "Cone outside angle", Unit::Degrees, 0, 360, event, &E::threed_cone_outside_angle);
    b.value("event", "cone outside volume", "Cone outside volume", Unit::Gain, -60, 0, event, &E::threed_cone_outside_volume);
    b.value("event", "speaker L", "Speaker L", Unit::Gain, -60, 0, event, &E::speaker_l);
    b.value("event", "speaker R", "Speaker R", Unit::Gain, -60, 0, event, &E::speaker_r);
    b.value("event", "speaker C", "Speaker C", Unit::Gain, -60, 0, event, &E::speaker_c);
    b.value("event", "speaker LFE", "Speaker LFE", Unit::Gain, -60, 14, event, &E::speaker_lfe);
    b.value("event", "speaker LR", "Speaker LB", Unit::Gain, -60, 0, event, &E::speaker_lr);
    b.value("event", "speaker RR", "Speaker RB", Unit::Gain, -60, 0, event, &E::speaker_rr);
    b.value("event", "speaker LS", "Speaker LS", Unit::Gain, -60, 0, event, &E::speaker_ls);
    b.value("event", "speaker RS", "Speaker RS", Unit::Gain, -60, 0, event, &E::speaker_rs);
    b.value("event", "reverb dry level", "Reverb dry level", Unit::Decibels, -60, 0, event, &E::reverb_dry_level);
    b.value("event", "reverb wet level", "Reverb wet level", Unit::Decibels, -60, 0, event, &E::reverb_wet_level);
    b.value("event", "fade in (ms)", "Fade in time", Unit::Ms, 0, 65535, event, &E::fade_in_time);
    b.value("event", "fade out (ms)", "Fade out time", Unit::Ms, 0, 65535, event, &E::fade_out_time);
    b.value("event", "spawn intensity", "Spawn intensity", Unit::Text, 0, 100, event, &E::spawn_intensity);
    b.choice("event", "auto distance filtering", "Auto distance filtering", yesNo(), event, &E::auto_distance_filtering).since = 0x450000;
    b.value("event", "distance filter frequency", "Distance filter centre frequency", Unit::Hertz, 10, 22050, event, &E::distance_filter_centre_freq).since = 0x450000;

    b.value("parameter", "minimum", "Minimum", Unit::Text, -kFar, kFar, parameter, &P::minimum_value);
    b.value("parameter", "maximum", "Maximum", Unit::Text, -kFar, kFar, parameter, &P::maximum_value);
    b.value("parameter", "velocity", "Velocity", Unit::Text, -kFar, kFar, parameter, &P::velocity);
    b.value("parameter", "seek speed", "Seek speed", Unit::Text, 0, kFar, parameter, &P::seek_speed);
    b.bits("parameter", "loop mode", "Loop mode", 0xE, {{"Oneshot", 2}, {"Oneshot and stop event", 4}, {"Loop", 8}}, parameterFlags).bitsOf = "flags";
    b.bits("parameter", "key off on silence", "Key off on silence", 0x40, yesNo(0x40), parameterFlags).bitsOf = "flags";

    b.value("layer", "priority", "Priority", Unit::Text, -1, 256, layer, &FevLayer::priority);

    b.value("sound", "start", "Start", Unit::Text, 0, 1, sound, &S::start_position);
    b.value("sound", "length", "Length", Unit::Text, 0, 1, sound, &S::length);
    b.choice("sound", "start mode", "Start mode", {{"immediate", 0}, {"wait for previous", 1}}, sound, &S::start_mode);
    // One stored number: the loop mode, and a bit for the parameter that autopitch follows.
    auto part = [&](const char* field, const char* name, uint32_t mask, QList<QPair<QString, double>> choices) {
        Setting& s = b.add("sound", field, name, Unit::Choice);
        s.choices = std::move(choices);
        s.get = [=](const FmodObject& o) { return double(uint32_t(sound(o).loop_mode) & mask); };
        s.set = [=](const FmodObject& o, double v) {
            sound(o).loop_mode = FevSoundLoopMode((uint32_t(sound(o).loop_mode) & ~mask) | uint32_t(v));
        };
    };
    part("loop mode", "Loop mode", 0xff, {{"loop and cutoff", 0}, {"oneshot", 1}, {"loop and play to end", 2}});
    b.choice("sound", "autopitch", "Autopitch", yesNo(1, 2), sound, &S::autopitch_enabled);
    part("autopitch follows", "Autopitch parameter", 0x200, {{"the event's primary", 0}, {"the layer's", 0x200}});
    b.value("sound", "autopitch reference", "Autopitch reference", Unit::Text, 0, 1, sound, &S::autopitch_reference);
    b.value("sound", "autopitch at min", "Autopitch at min", Unit::Text, 0, 1, sound, &S::autopitch_at_min);
    b.value("sound", "fine tune", "Fine tune", Unit::Hertz, -20000, 20000, sound, &S::fine_tune);
    b.value("sound", "volume", "Volume", Unit::Text, 0, 1, sound, &S::volume);
    b.value("sound", "fade in type", "Fade in type", Unit::Text, 0, 0, sound, &S::fade_in_type).get = nullptr;
    b.value("sound", "fade out type", "Fade out type", Unit::Text, 0, 0, sound, &S::fade_out_type).get = nullptr;

    b.value("category", "volume", "Volume", Unit::Gain, -60, 0, category, &C::volume);
    b.value("category", "pitch", "Pitch", Unit::Octaves, -4, 4, category, &C::pitch);
    b.value("category", "max playbacks", "Max playbacks", Unit::Text, 0, 65535, category, &C::max_streams);
    b.choice("category", "max playbacks behaviour", "Max playbacks behaviour",
             {{"steal oldest", 0}, {"steal newest", 1}, {"steal quietest", 2}, {"just fail", 3}, {"just fail if quietest", 4}},
             category, &C::max_playback_behavior);

    // Newer files number the play modes differently: the document translates.
    b.choice("sound definition", "play mode", "Play mode",
             {{"sequential", 0}, {"random", 1}, {"random, no repeat", 2}, {"sequential, event restart", 3}, {"shuffle", 4},
              {"programmer selected", 5}, {"shuffle, global", 6}, {"sequential, global", 7}}, config, &D::play_mode);
    b.value("sound definition", "spawn time min", "Spawn time min", Unit::Ms, 0, kLong, config, &D::spawn_time_min);
    b.value("sound definition", "spawn time max", "Spawn time max", Unit::Ms, 0, kLong, config, &D::spawn_time_max);
    b.value("sound definition", "max spawned sounds", "Maximum spawned sounds", Unit::Text, 1, 65535, config, &D::maximum_spawned_sounds);
    b.value("sound definition", "spawn count", "Spawn count", Unit::Text, 0, 65535, config, &D::spawn_count).since = 0x3f0000;
    b.value("sound definition", "volume", "Volume", Unit::Gain, -60, 0, config, &D::volume);
    b.value("sound definition", "volume randomization", "Volume randomization", Unit::Gain, -60, 0, config, &D::volume_randomization);
    b.value("sound definition", "pitch", "Pitch", Unit::Octaves, -4, 4, config, &D::pitch);
    b.value("sound definition", "pitch randomization", "Pitch randomization", Unit::Octaves, 0, 4, config, &D::pitch_randomization);
    b.choice("sound definition", "pitch randomization behaviour", "Pitch randomization behaviour",
             {{"every spawn", 0}, {"when triggered by parameter", 1}, {"when the event starts", 2}}, config, &D::pitch_randomization_behavior).since = 0x3c0000;
    b.value("sound definition", "3D position randomization", "3D position randomization", Unit::Text, 0, kFar, config, &D::threed_position_randomization);
    b.value("sound definition", "3D position randomization min", "3D position randomization min", Unit::Text, 0, kFar, config, &D::position_randomization_min).since = 0x440000;
    b.value("sound definition", "trigger delay min", "Trigger delay min", Unit::Ms, 0, 65535, config, &D::trigger_delay_min).since = 0x3e0000;
    b.value("sound definition", "trigger delay max", "Trigger delay max", Unit::Ms, 0, 65535, config, &D::trigger_delay_max).since = 0x3e0000;
    // Only another method of chance uses these, and no file has it.
    b.add("sound definition", "volume random min", "Volume random min", Unit::Gain);
    b.add("sound definition", "volume random max", "Volume random max", Unit::Gain);
    b.add("sound definition", "pitch random min", "Pitch random min", Unit::Octaves);
    b.add("sound definition", "pitch random max", "Pitch random max", Unit::Octaves);

    b.value("waveform", "weight", "Weight", Unit::Text, 0, 10000, waveform, &FevWaveform::weight);
    b.add("waveform", "length (ms)", "Length", Unit::Ms);
    b.choice("waveform", "shape", "Shape", {{"sine", 0}, {"square", 1}, {"saw up", 2}, {"saw down", 3}, {"triangle", 4}, {"noise", 5}}, oscillator, &FevOscillatorParams::type);
    b.value("waveform", "frequency", "Frequency", Unit::Hertz, 1, 22000, oscillator, &FevOscillatorParams::frequency);

    // The ranges are those FMOD gives for its reverb. Designer has no settings for the rest.
    using R = FevReverbDefinition;
    b.value("reverb", "room", "Room", Unit::Millibels, -10000, 0, reverb, &R::room);
    b.value("reverb", "room HF", "Room HF", Unit::Millibels, -10000, 0, reverb, &R::room_hf);
    b.value("reverb", "decay time", "Decay time", Unit::Seconds, 0.1, 20, reverb, &R::decay_time);
    b.value("reverb", "decay HF ratio", "Decay HF ratio", Unit::Text, 0.1, 2, reverb, &R::decay_hf_ratio);
    b.value("reverb", "reflections", "Reflections", Unit::Millibels, -10000, 1000, reverb, &R::reflections);
    b.value("reverb", "reflections delay", "Reflections delay", Unit::Seconds, 0, 0.3, reverb, &R::reflections_delay);
    b.value("reverb", "reverb", "Reverb", Unit::Millibels, -10000, 2000, reverb, &R::reverb);
    b.value("reverb", "reverb delay", "Reverb delay", Unit::Seconds, 0, 0.1, reverb, &R::reverb_delay);
    b.value("reverb", "diffusion", "Diffusion", Unit::Percent, 0, 100, reverb, &R::diffusion);
    b.value("reverb", "density", "Density", Unit::Percent, 0, 100, reverb, &R::density);
    b.value("reverb", "HF reference", "HF reference", Unit::Hertz, 20, 20000, reverb, &R::hf_reference);
    b.value("reverb", "room LF", "Room LF", Unit::Millibels, -10000, 0, reverb, &R::room_lf).whole = true;
    b.value("reverb", "LF reference", "LF reference", Unit::Hertz, 20, 1000, reverb, &R::lf_reference);

    using H = FevMdThmd;
    using G = FevMdSgmd;
    b.value("interactive", "volume", "Volume", Unit::Gain, -60, 0, music, &FevMdSett::volume);
    b.value("interactive", "reverb", "Reverb", Unit::Gain, -60, 0, music, &FevMdSett::reverb);
    b.choice("theme", "playback", "Playback method", {{"sequenced", 0}, {"concurrent", 1}}, theme, &H::playback_method);
    b.value("theme", "timeout", "Transition timeout", Unit::Ms, 0, kLong, theme, &H::transition_timeout);
    b.choice("theme", "transition", "Default transition", {{"never", 0}, {"queued", 1}, {"crossfade", 2}}, theme, &H::default_transition);
    b.value("theme", "crossfade (ms)", "Crossfade duration", Unit::Ms, 0, kLong, theme, &H::crossfade_duration);
    b.choice("theme", "sync", "Quantization", {{"free", 0}, {"on bar", 1}, {"on beat", 2}}, theme, &H::quantization);
    // The time signature is one text in fmod_tree().
    b.value("segment", "beats", "Time signature: beats", Unit::Text, 1, 16, segment, &G::time_signature_beats);
    b.choice("segment", "beat value", "Time signature: beat value", {{"1", 1}, {"2", 2}, {"4", 4}, {"8", 8}}, segment, &G::time_signature_beat_value);
    b.add("segment", "time signature", "Time signature", Unit::Text);
    b.value("segment", "tempo (BPM)", "Beats per minute", Unit::Text, 1, 999, segment, &G::beats_per_minute);
    b.add("segment", "length (seconds)", "Length", Unit::Seconds);
    b.add("segment", "step sequence", "Sync theme on beats", Unit::Text);
    // Newer versions of FMOD have more of them, which this program shows but does not set.
    b.choice("segment", "play mode", "Playlist behavior", {{"sequential", 0}, {"random", 1}, {"random, no repeat", 2}, {"shuffled", 3}}, playlist, &FdpMusicSegment::play_mode);
    auto when = [&](const char* field, const char* name, uint32_t flag) {
        Setting& s = b.add("link", field, name, Unit::Choice);
        s.choices = yesNo();
        s.get = [=](const FmodObject& o) { return (o.link->lnkd.transition_flags & flag) ? 1.0 : 0.0; };
        s.set = [=](const FmodObject& o, double v) { auto& f = o.link->lnkd.transition_flags; f = v != 0 ? f | flag : f & ~flag; };
        s.since = 0x3b0000;
    };
    when("at segment end", "At segment end", FEV_MUSIC_TRANSITION_AT_SEGMENT_END);
    when("on bar", "On bar", FEV_MUSIC_TRANSITION_ON_BAR);
    when("on beat", "On beat", FEV_MUSIC_TRANSITION_ON_BEAT);
    return b.list;
}

} // namespace

double Setting::shown(double v) const {
    const double silent = -std::numeric_limits<double>::infinity();
    switch (unit) {
    case Unit::Gain: return v > 0 ? 20 * std::log10(v) : silent;
    case Unit::Loss: return v < 1 ? 20 * std::log10(1 - v) : silent;
    case Unit::Octaves: return v * 4;
    default: return v;
    }
}

double Setting::stored(double v) const {
    switch (unit) {
    case Unit::Gain: return v < lowest ? 0 : std::pow(10, v / 20);
    case Unit::Loss: return v < lowest ? 1 : 1 - std::pow(10, v / 20);
    case Unit::Octaves: return v / 4;
    default: return v;
    }
}

QString Setting::suffix() const {
    switch (unit) {
    case Unit::Gain: case Unit::Loss: case Unit::Decibels: return " dB";
    case Unit::Octaves: return " octaves";
    case Unit::Ms: return " ms";
    case Unit::Seconds: return " s";
    case Unit::Degrees: return "°";
    case Unit::Hertz: return " Hz";
    case Unit::Millibels: return " mB";
    case Unit::Percent: return " %";
    default: return {};
    }
}

QString Setting::text(double v) const {
    if (unit == Unit::Choice) {
        for (const auto& c : choices)
            if (c.second == v) return c.first;
        // A file can have none of the bits: the first is shown, as in describe().
        return v == 0 && !bitsOf.isEmpty() ? choices.first().first : number(v);
    }
    const double s = shown(v);
    return std::isinf(s) ? QString("silent") : number(s) + suffix();
}

const QList<Setting>& allSettings() {
    static const QList<Setting> all = build();
    return all;
}

const Setting* findSetting(const QString& kind, const QString& field) {
    static const QHash<QString, const Setting*> byName = [] {
        QHash<QString, const Setting*> h;
        for (const auto& s : allSettings()) h.insert(s.kind + "|" + s.field, &s);
        return h;
    }();
    return byName.value(kind + "|" + field);
}

QString problem(const FmodObject& o) {
    if (o.event) {
        const auto& e = *o.event;
        if ((word(e.threed_flags.raw) & 0x10) && e.threed_min_distance > e.threed_max_distance)
            return "The 3D min distance cannot be above the 3D max distance.";
        if (e.threed_cone_inside_angle > e.threed_cone_outside_angle) return "The cone's inside angle cannot be above its outside angle.";
        for (const auto& p : e.parameters)
            if (p.minimum_value > p.maximum_value) return "A parameter's minimum cannot be above its maximum.";
        for (const auto& l : e.layers)
            for (const auto& s : l.sound_instances)
                if (s.start_position + s.length > 1.0001f) return "The sound would end after the end of the parameter: start and length together can be 1 at most.";
    }
    if (o.config) {
        if (o.config->spawn_time_min > o.config->spawn_time_max) return "The spawn time's minimum cannot be above its maximum.";
        if (o.config->trigger_delay_min > o.config->trigger_delay_max) return "The trigger delay's minimum cannot be above its maximum.";
        if (o.config->position_randomization_min > o.config->threed_position_randomization) return "The 3D position randomization's minimum cannot be above its maximum.";
    }
    return {};
}

} // namespace audio_editor
