#include "event_plan.h"

#include "fmod_document.h"

#include "fmod/effects/fmod_effects.h"
#include "fmod/fev/fev_edit.h"

#include <algorithm>
#include <cmath>
#include <map>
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
    const std::string name = fev_effect_name(e, layer.effect_envelopes);
    return name.empty() ? "without a name" : QString::fromStdString(name);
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

constexpr uint32_t kPan = 0x20, kSpread = 0x100, kPanLevel = 0x400, kOcclusion = 0x2000;

// What the place of a 3D event would do to the sounds of a layer that is not heard here.
void addPosition(const FevEvent& ev, const FevLayer& source, const EventLayer& layer, EventPlan& plan) {
    // 1: fully in 3D, 0: as if it were 2D, without direction and Doppler.
    double most = layer.panLevel.empty() ? double(ev.threed_pan_level) : 0;
    bool spread = ev.threed_speaker_spread != 0;
    for (const auto& e : source.effect_envelopes) {
        if ((e.envelope_flags & 1) || e.points.empty() || !(e.envelope_flags & (kSpread | kPanLevel | kOcclusion))) continue;
        const auto range = heardRange(e, source, layer);
        if (!range) continue;
        const double high = range->second;
        if (e.envelope_flags & kPanLevel) most = std::max(most, high);
        else if (e.envelope_flags & kSpread) spread |= high != 0;
        // The second curve, below the first, is for the reverb.
        else if (e.parent_envelope_index < 0 && high > 0)
            once(plan.position, "Occlusion: makes the sound quieter here. If the game has FMOD's filter for it switched on, it muffles the sound instead.");
    }
    if (most <= 0) return;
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
        // Method 1 is an amount: the lowest volume, and a pitch up or down. Method 0 is a range.
        // Files from before there were methods have only the amount.
        if (c.volume_rand_method == 1 || c.volume_random_max <= 0) s.volumeLow = c.volume_randomization > 0 ? std::min<double>(c.volume_randomization, 1) : 1;
        else { s.volumeLow = c.volume_random_min; s.volumeHigh = c.volume_random_max; }
        if (c.pitch_rand_method == 1 || c.pitch_random_min >= c.pitch_random_max) {
            s.octavesHigh = std::abs(double(c.pitch_randomization)) * kOctaves;
            s.octavesLow = -s.octavesHigh;
        } else {
            s.octavesLow = double(c.pitch_random_min) * kOctaves;
            s.octavesHigh = double(c.pitch_random_max) * kOctaves;
        }
        if (c.volume_rand_method > 1 || c.pitch_rand_method > 1) once(plan.approximated, "Chance: a method this program does not know, taken as a range.");
        using When = EventSound::PitchChance;
        s.pitchChance = c.pitch_randomization_behavior == FevPitchRandomizationBehavior::RANDOMIZE_WHEN_EVENT_STARTS ? When::EventStart
                        : c.pitch_randomization_behavior == FevPitchRandomizationBehavior::RANDOMIZE_WHEN_TRIGGERED_BY_PARAMETER ? When::WhenTriggered : When::EverySound;
        s.delayMin = c.trigger_delay_min / 1000.0;
        s.delayMax = std::max<double>(c.trigger_delay_max / 1000.0, s.delayMin);
        s.spawnVoices = std::max<int>(int(c.maximum_spawned_sounds), 1);
        // Only sounds that play once are spawned: a loop is one sound that goes on.
        if (c.spawn_time_max > 0 && !s.loop) {
            s.spawnMin = c.spawn_time_min / 1000.0;
            s.spawnMax = std::max(c.spawn_time_max / 1000.0, 0.001);
            s.spawnCount = c.spawn_count;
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
            const auto* t = std::get_if<FevOscillatorParams>(&w.params);
            choice.tone = t ? int(t->type) : -1;
            choice.hertz = t ? double(t->frequency) : 0;
            plan.sounds += choice.tone >= 0;
        } else if (w.type == FevWaveformType::PROGRAMMER) {
            once(plan.notPlayed, "Programmer sound in " + s.name + ": the game supplies it");
        }
        s.choices.push_back(std::move(choice));
    }
}

} // namespace

double EventCurve::at(double x) const {
    if (points.empty()) return 1;
    if (x <= points.front().position) return points.front().value;
    for (size_t i = 1; i < points.size(); ++i) {
        const auto &a = points[i - 1], &b = points[i];
        if (x >= b.position) continue;
        double t = (x - a.position) / (double(b.position) - a.position);
        // The shape stored with a point is that of the piece before it. These are the client's formulas.
        switch (b.curve_shape) {
            case FevCurveShape::FLAT_ENDED: t = t * t * (3 - 2 * t); break;
            case FevCurveShape::FLAT_MIDDLE: t = 0.5 + 4 * std::pow(t - 0.5, 3); break;
            case FevCurveShape::LOG:  // steep at the higher end, whichever that is
                t = b.value >= a.value ? (std::pow(1025, t) - 1) / 1024 : 1 - (std::pow(1025, 1 - t) - 1) / 1024;
                break;
            default: break;
        }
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
    // In whole semitones or tones, as the project says; octaves have no steps.
    const uint32_t units = word(ev.event_flags.raw);
    plan.octavesStep = (units & 0x40000000) ? 1.0 / 12 : (units & 0x80000000) ? 1.0 / 6 : 0;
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
        q.atEnd = (f & 4) ? EventParameter::AtEnd::StopEvent : (f & 8) ? EventParameter::AtEnd::Loop : EventParameter::AtEnd::Stay;
        if ((f & 1) && primary < 0) primary = int(plan.parameters.size());
        for (float v : p.sustain_points) q.sustain.push_back(v);
        std::sort(q.sustain.begin(), q.sustain.end());
        if (f & 0x40) once(plan.notPlayed, "Key off on silence");
        if (q.distance) plan.farthest = std::max(plan.farthest, q.maximum);
        plan.parameters.push_back(std::move(q));
    }

    const uint32_t mode = word(ev.threed_flags.raw);
    if (mode & 0x10) {
        plan.inSpace = true;
        plan.panLevel = std::clamp<double>(ev.threed_pan_level, 0, 1);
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
    }
    plan.speakers = {ev.speaker_l, ev.speaker_r, ev.speaker_c, ev.speaker_lr, ev.speaker_rr};
    if (ev.reverb_wet_level != 0 || ev.reverb_dry_level != 0) once(plan.notPlayed, "Reverb level");
    plan.intensity = std::max<double>(ev.spawn_intensity, 0);
    if (ev.spawn_intensity_randomization != 0) once(plan.notPlayed, "Chance of the spawn intensity");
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
        std::map<size_t, size_t> units;  // first envelope of one of FMOD's effects -> its place in the layer
        for (size_t at = 0; at < l.effect_envelopes.size(); ++at) {
            const auto& e = l.effect_envelopes[at];
            if ((e.envelope_flags & 1) || e.points.empty()) continue;  // muted
            const std::string effect = fev_effect_name(e, l.effect_envelopes);
            const auto* curve = fev_effect_curve(e, l.effect_envelopes);
            const int number = e.dsp_effect_index;
            const uint32_t bits = e.envelope_flags;
            std::vector<EventCurve>* target = nullptr;
            EventEffect* unit = nullptr;
            if (bits & 0x8) target = &layer.volume;
            else if (bits & 0x10) target = &layer.pitch;
            else if (bits & kPan) target = &layer.pan;
            else if (bits & 0x40) target = &layer.startAt;
            else if (bits & 0x1000) target = &layer.intensity;
            else if (bits & kSpread) continue;  // addPosition()
            else if (bits & kPanLevel) target = &layer.panLevel;
            else if (bits & kOcclusion) target = &layer.occlusion;
            else if (bits & 0x80) {
                if (number > 1) continue;  // the subwoofer, which two speakers leave out
                target = number == 0 ? &layer.toTheSide : &layer.toTheFront;
            } else if (bits & 0x200 || (bits & 0x800 && number == 0)) {
                once(plan.notPlayed, effectName(l, e) + ": FMOD has a reverb only while the game asks for one");
                continue;
            } else if (bits & 0x800) target = &layer.gains;
            else if (effect == "Channel Mix" && curve) target = &layer.gains;
            else if (effect == "Speaker Level" && curve) target = curve->flags2 & 0x300 ? &layer.front : curve->flags2 & 0xc00 ? &layer.center : &layer.rear;
            else if (curve && fmod_effect(effect, 44100)) {
                const size_t first = fev_effect_envelopes(l, at).front();
                if (const auto [it, isNew] = units.try_emplace(first, layer.effects.size()); isNew) layer.effects.push_back({effect, {}});
                unit = &layer.effects[units[first]];
            } else {
                once(plan.notPlayed, "Effect: " + effectName(l, e));
                continue;
            }
            if (bits & (kPanLevel | kOcclusion)) {
                // The second curve of the occlusion is for the reverb.
                if (!plan.inSpace || (bits & kOcclusion && e.parent_envelope_index >= 0)) continue;
            }
            if (e.control_parameter_index < 0 || e.control_parameter_index >= count) {
                once(plan.notPlayed, effectName(l, e) + " curve without a parameter");
                continue;
            }
            EventCurve c{e.control_parameter_index, e.points};
            std::stable_sort(c.points.begin(), c.points.end(), [](const auto& a, const auto& b) { return a.position < b.position; });
            if (unit) unit->settings.push_back({number, std::move(c), curve, e.enabled});
            else target->push_back(std::move(c));
        }
        if (!layer.toTheSide.empty() || !layer.toTheFront.empty()) once(plan.approximated, "Surround pan: up to 5 % of the full level off between the middle and the speakers.");
        if (plan.inSpace) addPosition(ev, l, layer, plan);
        for (const auto& i : l.sound_instances) {
            EventSound s;
            s.from = i.start_position;
            s.to = double(i.start_position) + i.length;
            const uint32_t loop = uint32_t(i.loop_mode) & 0xff;
            s.loop = loop != 1;
            s.cutOff = loop == 0;
            // The project notes how far the sounds of a layer lie over each other.
            s.fadeInEnd = s.from + (simple ? 0 : std::max<double>(i.fade_in_length, 0) * i.length);
            s.fadeOutStart = s.to - (simple ? 0 : std::max<double>(i.fade_out_length, 0) * i.length);
            s.fadeInType = i.fade_in_type;
            s.fadeOutType = i.fade_out_type;
            s.volume = i.volume;
            if (i.loop_count >= 0 && s.loop) once(plan.notPlayed, "Loop count: the loop goes on");
            if (i.start_mode == FevSoundStartMode::WAIT_FOR_PREVIOUS) once(plan.notPlayed, "Start mode \"wait for previous\": it starts at once");
            if (i.autopitch_enabled == FevAutopitchEnabled::YES) {
                s.pitchParameter = (uint32_t(i.loop_mode) & 0x200) ? layer.parameter : primary;
                s.pitchReference = i.autopitch_reference;
                s.pitchAtZero = i.autopitch_at_min;
            }
            s.fineTune = i.fine_tune;
            addDefinition(doc, i, s, plan, sounds);
            layer.sounds.push_back(std::move(s));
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
    if (doc.music().has_settings) plan->volume = double(doc.music().settings.volume);
    return plan;
}

} // namespace audio_editor
