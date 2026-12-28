#include "event_plan.h"

#include "fmod_document.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace audio_editor {

using namespace lu::assets;

namespace {

constexpr double kOctaves = 4;  // the files store pitch in units of four octaves

uint32_t word(const uint8_t* raw) { return uint32_t(raw[0]) | uint32_t(raw[1]) << 8 | uint32_t(raw[2]) << 16 | uint32_t(raw[3]) << 24; }

void once(QStringList& list, const QString& text) {
    if (!list.contains(text)) list << text;
}

QString effectName(const FevLayer& layer, const FevEffectEnvelope& e) {
    if (!e.name.empty()) return QString::fromStdString(e.name);
    if (const QString target = effectTarget(e.envelope_flags); !target.isEmpty()) return target;
    if (e.parent_envelope_index >= 0 && size_t(e.parent_envelope_index) < layer.effect_envelopes.size())
        if (const auto& parent = layer.effect_envelopes[size_t(e.parent_envelope_index)]; !parent.name.empty())
            return QString::fromStdString(parent.name);
    return "without a name";
}

const QString kScattered = "3D position randomization: each sound starts at a place of its own around the event.";

// The lowest and highest value of an effect's curve where the layer can be heard: under one of
// its sounds, and where its volume curves are above 0. Nothing if that is nowhere.
std::optional<std::pair<double, double>> heardRange(const FevEffectEnvelope& e, const FevLayer& source, const EventLayer& layer) {
    EventCurve curve{e.control_parameter_index, e.points};
    std::stable_sort(curve.points.begin(), curve.points.end(), [](const auto& a, const auto& b) { return a.position < b.position; });
    std::optional<std::pair<double, double>> range;
    constexpr int steps = 1000;
    for (int i = 0; i <= steps; ++i) {
        const double x = double(i) / steps;
        if (curve.parameter == layer.parameter &&
            std::none_of(source.sound_instances.begin(), source.sound_instances.end(),
                         [&](const auto& s) { return x >= s.start_position && x <= double(s.start_position) + s.length; }))
            continue;
        if (std::any_of(layer.volume.begin(), layer.volume.end(), [&](const auto& v) { return v.parameter == curve.parameter && v.at(x) <= 0; })) continue;
        const double y = curve.at(x);
        if (!range) range = {y, y};
        range = {std::min(range->first, y), std::max(range->second, y)};
    }
    return range;
}

// Only the bank's list is read when nothing is to be heard yet.
std::shared_ptr<const BankSound> findSound(FmodDocument& doc, const std::string& bank, uint32_t index, uint32_t ms, bool loop,
                                           Sounds sounds, EventPlan& plan) {
    try {
        if (sounds == Sounds::Decode) {
            auto s = doc.banks().sound(bank, index, ms, loop);
            ++plan.sounds;
            return s;
        }
        if (index < doc.banks().header(bank).samples.size()) ++plan.sounds;
        else once(plan.problems, QString("The bank %1 has no sample %2.").arg(QString::fromStdString(bank)).arg(index));
    } catch (const std::exception& e) {
        once(plan.problems, QString::fromUtf8(e.what()));
    }
    return {};
}

// Volume and pitch of a category, with those it is in. `path` is "a/b"; the root has no name in it.
bool findCategory(const FevEventCategory& c, const QStringList& path, qsizetype at, double& volume, double& pitch) {
    volume *= c.volume;
    pitch += double(c.pitch) * kOctaves;
    if (at == path.size()) return true;
    for (const auto& s : c.subcategories)
        if (path[at] == QString::fromStdString(s.name)) return findCategory(s, path, at + 1, volume, pitch);
    return false;
}

constexpr uint32_t kSpread = 0x100, kPanLevel = 0x400, kOcclusion = 0x2000;

// What the place of a 3D event would do to the sounds of a layer, as far as its settings say.
void addPosition(const FevEvent& ev, const FevLayer& source, const EventLayer& layer, const std::vector<const FevEffectEnvelope*>& effects,
                 EventPlan& plan) {
    // 1: fully in 3D, 0: as if it were 2D, without direction and Doppler.
    double most = ev.threed_pan_level;
    bool spread = ev.threed_speaker_spread != 0;
    for (const auto* e : effects) {
        const auto range = heardRange(*e, source, layer);
        if (!range) continue;
        const auto [low, high] = *range;
        const QString on = e->control_parameter_index >= 0 && size_t(e->control_parameter_index) < plan.parameters.size()
                               ? plan.parameters[size_t(e->control_parameter_index)].name : QString("a parameter it does not have");
        const QString values = low == high ? QString("%1 all along").arg(low, 0, 'g', 2)
                                           : QString("%1 to %2, by %3").arg(low, 0, 'g', 2).arg(high, 0, 'g', 2).arg(on);
        if (e->envelope_flags & kPanLevel) {
            most = high;
            if (low < 1) once(plan.position, "3D Pan Level: how much of the direction is heard, " + values + ".");
        } else if (e->envelope_flags & kSpread) {
            spread |= high != 0;
        } else if (e->parent_envelope_index < 0 && high > 0) {
            // The second curve, below the first, is for the reverb.
            once(plan.position, "Occlusion: how muffled it is, " + values + ". The game can add more while it runs.");
        }
    }
    if (most <= 0) return;
    once(plan.position, "Direction: it comes from the middle.");
    if (spread) once(plan.position, "3D Speaker spread.");
    if (ev.threed_doppler_factor > 0) once(plan.position, "Doppler: the pitch changes only while the game moves the event or the listener.");
}

void addDefinition(FmodDocument& doc, const FevSoundInstance& instance, EventSound& s, EventPlan& plan, Sounds sounds) {
    const auto& fev = doc.fev();
    if (instance.sound_definition_index >= fev.sound_definitions.size()) {
        once(plan.problems, QString("There is no sound definition %1.").arg(instance.sound_definition_index));
        return;
    }
    const auto& d = fev.sound_definitions[instance.sound_definition_index];
    s.definition = instance.sound_definition_index;
    s.name = QString::fromStdString(d.name);
    if (d.config_index < fev.sound_definition_configs.size()) {
        const auto& c = fev.sound_definition_configs[d.config_index];
        s.volume *= c.volume;
        s.octaves += double(c.pitch) * kOctaves;
        s.volumeRandom = std::clamp<double>(c.volume_randomization, 0, 1);
        // 0 is what files without the setting have, not "down to silence".
        if (c.volume_rand_method == 0 && c.volume_randomization == 0) s.volumeRandom = 1;
        s.octavesRandom = std::abs(double(c.pitch_randomization)) * kOctaves;
        if (s.volumeRandom < 1 || s.octavesRandom > 0)
            once(plan.approximated, "Chance: volume (down to the lowest) and pitch (up or down) are spread evenly.");
        s.delayMin = c.trigger_delay_min / 1000.0;
        s.delayMax = std::max<double>(c.trigger_delay_max / 1000.0, s.delayMin);
        if (c.spawn_time_max > 0) {
            s.spawnMin = c.spawn_time_min / 1000.0;
            s.spawnMax = std::max(c.spawn_time_max / 1000.0, 0.01);
            s.spawnVoices = std::max<int>(int(c.maximum_spawned_sounds), 1);
            s.spawnCount = c.spawn_count;
            once(plan.approximated, "Spawning: a new sound after a time between the two spawn times, if fewer than the most are playing.");
        } else if (c.maximum_spawned_sounds > 1) {
            once(plan.approximated, "Spawning: several sounds at once without a spawn time play one after the other.");
        }
        if (c.threed_position_randomization != 0) once(plan.position, kScattered);
        if (const auto mode = doc.playMode(c)) {
            s.mode = *mode;
        } else {
            once(plan.approximated, "Play mode of " + s.name + ": one of a newer FMOD, played as random.");
        }
        if (s.mode == FevPlayMode::PROGRAMMER_SELECTED)
            once(plan.approximated, "Play mode of " + s.name + ": the game picks the sound; here chance does.");
    }
    for (const auto& w : d.waveforms) {
        EventChoice choice;
        choice.weight = w.weight;
        if (const auto* t = std::get_if<FevWavetableParams>(&w.params)) {
            choice.sound = findSound(doc, t->bank_name, t->bank_sample_index, t->length_ms, s.loop, sounds, plan);
        } else if (w.type == FevWaveformType::OSCILLATOR) {
            once(plan.notPlayed, "Oscillator in " + s.name);
        } else if (w.type == FevWaveformType::PROGRAMMER) {
            once(plan.notPlayed, "Programmer sound in " + s.name + ": the game supplies it");
        } else if (s.loop) {
            once(plan.approximated, "\"Don't play\" in a loop is a second of silence.");
        }
        s.choices.push_back(std::move(choice));
    }
    if (s.loop && s.spawnMax == 0 && s.choices.size() > 1)
        once(plan.approximated, "A loop with several sounds picks a new one every round.");
}

} // namespace

QString effectTarget(uint32_t flags) {
    static constexpr std::pair<uint32_t, const char*> targets[] = {
        {0x8, "Volume"}, {0x10, "Pitch"}, {0x20, "Pan"}, {0x40, "Time offset"}, {0x80, "Surround pan"},
        {0x100, "3D Speaker spread"}, {0x200, "Reverb Level"}, {0x400, "3D Pan Level"}, {0x800, "Reverb Balance"},
        {0x1000, "Spawn Intensity"}, {0x2000, "Occlusion"}};
    for (const auto& [bit, name] : targets)
        if (flags & bit) return name;
    return flags & 0xffff0000u ? "Channel Mix" : QString();
}

double EventCurve::at(double x) const {
    if (points.empty()) return 1;
    if (x <= points.front().position) return points.front().value;
    for (size_t i = 1; i < points.size(); ++i) {
        const auto &a = points[i - 1], &b = points[i];
        if (x >= b.position) continue;
        double t = (x - a.position) / (double(b.position) - a.position);
        if (a.curve_shape == FevCurveShape::FLAT_ENDED) t = (1 - std::cos(t * std::numbers::pi)) / 2;
        return a.value + (double(b.value) - a.value) * t;
    }
    return points.back().value;
}

std::shared_ptr<const EventPlan> planSample(std::shared_ptr<const BankSound> sound, bool loop) {
    auto plan = std::make_shared<EventPlan>();
    plan->name = sound->name;
    plan->oneshot = true;
    plan->sounds = 1;
    EventSound s;
    s.loop = loop;
    s.choices.push_back({std::move(sound), 1});
    plan->layers.emplace_back().sounds.push_back(std::move(s));
    return plan;
}

std::shared_ptr<const EventPlan> planEvent(FmodDocument& doc, const FevEvent& ev, Sounds sounds) {
    auto made = std::make_shared<EventPlan>();
    EventPlan& plan = *made;
    const bool simple = ev.event_type == FevEventType::SIMPLE;
    plan.name = QString::fromStdString(ev.name);
    plan.volume = ev.volume;
    plan.octaves = double(ev.pitch) * kOctaves;
    plan.volumeRandom = std::clamp<double>(ev.volume_randomization, 0, 1);
    plan.octavesRandom = std::abs(double(ev.pitch_randomization)) * kOctaves;
    if (plan.volumeRandom > 0 || plan.octavesRandom > 0)
        once(plan.approximated, "Chance: volume (down to the lowest) and pitch (up or down) are spread evenly.");
    plan.fadeIn = ev.fade_in_time / 1000.0;
    plan.fadeOut = ev.fade_out_time / 1000.0;
    plan.oneshot = ev.event_flags.oneshot;
    if (!ev.category.empty()) {
        double volume = 1, pitch = 0;
        const QStringList path = QString::fromStdString(ev.category).split('/', Qt::SkipEmptyParts);
        const auto& root = doc.fev().root_category;
        const bool named = !path.isEmpty() && path[0] == QString::fromStdString(root.name);
        if (findCategory(root, path, named ? 1 : 0, volume, pitch)) {
            plan.volume *= volume;
            plan.octaves += pitch;
        } else {
            once(plan.notPlayed, "Volume and pitch of the category " + QString::fromStdString(ev.category) + ", which the project does not have");
        }
    }

    int primary = -1;
    for (const auto& p : ev.parameters) {
        EventParameter q;
        q.name = QString::fromStdString(p.name);
        q.minimum = p.minimum_value;
        q.maximum = p.maximum_value;
        q.velocity = p.velocity;
        q.seek = p.seek_speed;
        q.distance = p.name == "(distance)";
        if (p.name == "(listener angle)" || p.name == "(event angle)")
            once(plan.approximated, "The parameter " + q.name + " is set by hand instead of by the listener.");
        const uint32_t f = word(p.flags.raw);
        q.atEnd = (f & 4) ? EventParameter::AtEnd::StopEvent : (f & 8) ? EventParameter::AtEnd::Stay : EventParameter::AtEnd::Loop;
        if ((f & 1) && primary < 0) primary = int(plan.parameters.size());
        for (float v : p.sustain_points) q.sustain.push_back(v);
        std::sort(q.sustain.begin(), q.sustain.end());
        if (f & 0x40) once(plan.notPlayed, "Key off on silence");
        if (q.seek > 0) once(plan.approximated, "Seek speed: a share of the parameter's range each second.");
        if (q.distance) plan.farthest = std::max(plan.farthest, q.maximum);
        plan.parameters.push_back(std::move(q));
    }

    const uint32_t mode = word(ev.threed_flags.raw);
    if (mode & 0x10) {
        plan.minDistance = ev.threed_min_distance;
        plan.maxDistance = ev.threed_max_distance;
        // A custom rolloff is a volume curve on the parameter "(distance)".
        if (!(mode & 0x04000000)) {
            plan.rolloff = (mode & 0x00200000) ? EventPlan::Rolloff::Linear : EventPlan::Rolloff::Logarithmic;
            plan.farthest = std::max(plan.farthest, plan.maxDistance);
        }
        if (ev.threed_cone_inside_angle < 360 && ev.threed_cone_outside_volume != 1)
            once(plan.position, "Sound cone: quieter when it faces away from the listener.");
        if (ev.threed_position_randomization) once(plan.position, kScattered);
        if (mode & 0x00040000) once(plan.approximated, "Head relative: the distance counts from the listener either way.");
    } else {
        // Left and right at full and the others off is what a 2D event starts with.
        const float others[] = {ev.speaker_c, ev.speaker_lfe, ev.speaker_lr, ev.speaker_rr, ev.speaker_ls, ev.speaker_rs};
        if (ev.speaker_l != 1 || ev.speaker_r != 1 || std::any_of(std::begin(others), std::end(others), [](float v) { return v != 0; }))
            once(plan.notPlayed, "Speaker levels");
    }
    if (ev.reverb_wet_level != 0 || ev.reverb_dry_level != 0) once(plan.notPlayed, "Reverb level");
    if (ev.spawn_intensity != 1 || ev.spawn_intensity_randomization != 0) once(plan.notPlayed, "Spawn intensity");
    if (ev.auto_distance_filtering) once(plan.notPlayed, "Distance filtering");

    const int count = int(plan.parameters.size());
    for (const auto& l : ev.layers) {
        EventLayer layer;
        if (!simple && l.control_parameter_index >= 0 && l.control_parameter_index < count) layer.parameter = l.control_parameter_index;
        // FMOD leaves the sounds of a layer without this flag alone. A simple event has no flags.
        const bool off = !simple && !(l.layer_flags[0] & 2);
        if (off && !l.sound_instances.empty()) once(plan.notPlayed, "A layer that is switched off");
        // Effects work on the layer's own sounds: without any they change nothing.
        if (off || l.sound_instances.empty()) continue;
        std::vector<const FevEffectEnvelope*> spatial;
        for (const auto& e : l.effect_envelopes) {
            if ((e.envelope_flags & 1) || e.points.empty()) continue;  // muted
            const bool volume = e.envelope_flags & 0x8, pitch = e.envelope_flags & 0x10;
            if (!volume && !pitch) {
                if (e.envelope_flags & (kSpread | kPanLevel | kOcclusion)) {
                    spatial.push_back(&e);
                    continue;
                }
                once(plan.notPlayed, "Effect: " + effectName(l, e));
                continue;
            }
            if (e.control_parameter_index < 0 || e.control_parameter_index >= count) {
                once(plan.notPlayed, QString(volume ? "Volume" : "Pitch") + " curve without a parameter");
                continue;
            }
            EventCurve c{e.control_parameter_index, e.points};
            std::stable_sort(c.points.begin(), c.points.end(), [](const auto& a, const auto& b) { return a.position < b.position; });
            for (size_t i = 0; i + 1 < c.points.size(); ++i)
                if (c.points[i].curve_shape != FevCurveShape::LINEAR && c.points[i].value != c.points[i + 1].value)
                    once(plan.approximated, c.points[i].curve_shape == FevCurveShape::FLAT_ENDED
                                                ? "Curves: \"flat ended\" is drawn as half a cosine wave between two points."
                                                : "Curves: the shapes \"log\" and \"flat middle\" are drawn as straight lines.");
            if (pitch) once(plan.approximated, "Pitch curves: 0 to 1 is taken as four octaves down to four octaves up.");
            (volume ? layer.volume : layer.pitch).push_back(std::move(c));
        }
        if (mode & 0x10) addPosition(ev, l, layer, spatial, plan);
        for (const auto& i : l.sound_instances) {
            EventSound s;
            s.from = i.start_position;
            s.to = double(i.start_position) + i.length;
            const uint32_t loop = uint32_t(i.loop_mode) & 0xff;
            s.loop = loop != 1;
            s.cutOff = loop == 0;
            s.volume = i.volume;
            if (i.loop_count >= 0 && s.loop) once(plan.notPlayed, "Loop count: the loop goes on");
            if (i.start_mode == FevSoundStartMode::WAIT_FOR_PREVIOUS) once(plan.notPlayed, "Start mode \"wait for previous\": it starts at once");
            if (i.autopitch_enabled == FevAutopitchEnabled::YES) {
                s.pitchParameter = (uint32_t(i.loop_mode) & 0x200) ? layer.parameter : primary;
                s.pitchReference = i.autopitch_reference;
                s.pitchAtZero = i.autopitch_at_min;
                once(plan.approximated, "Autopitch: the speed follows the parameter in a straight line, 1 at the reference.");
            }
            addDefinition(doc, i, s, plan, sounds);
            layer.sounds.push_back(std::move(s));
        }
        for (auto& s : layer.sounds) {
            s.fadeInEnd = s.from;
            s.fadeOutStart = s.to;
            for (const auto& o : layer.sounds) {
                if (o.from < s.from && s.from < o.to && o.to < s.to) s.fadeInEnd = std::max(s.fadeInEnd, o.to);
                if (s.from < o.from && o.from < s.to && s.to < o.to) s.fadeOutStart = std::min(s.fadeOutStart, o.from);
            }
            if (s.fadeInEnd > s.from || s.fadeOutStart < s.to)
                once(plan.approximated, "Overlapping sounds of a layer fade into each other in a straight line.");
        }
        plan.layers.push_back(std::move(layer));
    }

    double nearest = 1;
    for (const auto& l : plan.layers) {
        const auto* p = l.parameter >= 0 ? &plan.parameters[size_t(l.parameter)] : nullptr;
        for (const auto& s : l.sounds) nearest = std::min(nearest, p && p->distance ? s.from : 0);
        if (p && p->distance && !plan.layers.empty()) plan.nearest = p->minimum + nearest * (p->maximum - p->minimum);
    }
    if (nearest <= 0) plan.nearest = 0;
    return made;
}

std::shared_ptr<const EventPlan> planDefinition(FmodDocument& doc, uint16_t index, Sounds sounds) {
    auto plan = std::make_shared<EventPlan>();
    plan->oneshot = true;
    FevSoundInstance once;
    once.sound_definition_index = index;
    EventSound s;
    addDefinition(doc, once, s, *plan, sounds);
    plan->name = s.name;
    plan->layers.emplace_back().sounds.push_back(std::move(s));
    return plan;
}

std::shared_ptr<const EventPlan> planSegment(FmodDocument& doc, const FdpMusicSegment& segment, Sounds sounds) {
    auto plan = std::make_shared<EventPlan>();
    plan->oneshot = true;
    EventSound s;
    s.definition = 0x80000000u | segment.sgmd.segment_id;  // a list of its own
    switch (segment.play_mode) {
    case FevSamplePlaybackMode::SEQUENTIAL:
    case FevSamplePlaybackMode::SEQUENTIAL_GLOBAL: s.mode = FevPlayMode::SEQUENTIAL; break;
    case FevSamplePlaybackMode::RANDOM: s.mode = FevPlayMode::RANDOM; break;
    case FevSamplePlaybackMode::RANDOM_WITHOUT_REPEAT:
    case FevSamplePlaybackMode::RANDOM_WITHOUT_REPEAT_GLOBAL: s.mode = FevPlayMode::RANDOM_NO_REPEAT; break;
    default: s.mode = FevPlayMode::SHUFFLE;
    }
    for (const auto& f : segment.samples) s.choices.push_back({findSound(doc, f.bank_name, f.index, 0, false, sounds, *plan), 1});
    plan->layers.emplace_back().sounds.push_back(std::move(s));
    plan->notPlayed << "What comes after the segment: links, transitions and themes";
    if (segment.sgmd.step_sequence) plan->notPlayed << "Step sequence";
    if (doc.music().has_settings && doc.music().settings.volume != 1) plan->notPlayed << "The music's own volume";
    return plan;
}

} // namespace audio_editor
