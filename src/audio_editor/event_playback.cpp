#include "event_playback.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace audio_editor {

using lu::assets::FevPlayMode;

namespace {
constexpr size_t kPiece = 64;          // frames between two looks at the parameters
constexpr double kCutOff = 0.01;       // seconds, so that nothing clicks
constexpr double kNextTry = 1.0 / 60;  // a loop that drew "don't play" draws again in the next update

// How loud a sound is at u of its fade, 0 to 1. FMOD's types, by the numbers in the project.
double fadeShape(uint32_t type, bool in, double u) {
    const auto bend = [&](double base, double scale) { return 1 - (std::pow(base, 1 - u) - 1) * scale; };
    switch (type) {
    case 0: case 2: return std::sqrt(u);  // the same power all along
    case 1: case 3: return bend(361, 1.0 / 360);
    case 4: case 5: case 6: case 7:
        return (type % 2 == 0) == in ? bend(1.4515, 2.214839) : bend(31.9961, 0.0322621);
    default: return u * u * (3 - 2 * u);
    }
}
}

EventPlayback::EventPlayback(std::shared_ptr<const EventPlan> plan, std::shared_ptr<PlayLists> lists, uint32_t rate, Random random)
    : plan_(std::move(plan)), lists_(std::move(lists)), rate_(rate), random_(std::move(random)) {
    parameters_.resize(plan_->parameters.size());
    for (const auto& l : plan_->layers) layers_.emplace_back(l.sounds.size());
    filters_.resize(plan_->layers.size());
    volume_ = plan_->volume * (1 - random_() * plan_->volumeRandom);
    // With steps they count from the lowest, so that the ends come half as often.
    double up = random_() * 2 * plan_->octavesRandom;
    if (plan_->octavesStep > 0) up = std::min(std::round(up / plan_->octavesStep) * plan_->octavesStep, 2 * plan_->octavesRandom);
    octaves_ = plan_->octaves - plan_->octavesRandom + up;
    for (size_t l = 0; l < layers_.size(); ++l)
        for (size_t s = 0; s < layers_[l].size(); ++s) {
            const auto& sound = plan_->layers[l].sounds[s];
            layers_[l][s].octaves = sound.octavesLow + random_() * (sound.octavesHigh - sound.octavesLow);
        }
    if (plan_->fadeIn > 0) fade_ = 0;
}

void EventPlayback::setParameter(int index, double value) {
    std::lock_guard lock(mutex_);
    const auto& p = plan_->parameters.at(size_t(index));
    const double range = p.maximum - p.minimum;
    const double x = range > 0 ? std::clamp((value - p.minimum) / range, 0.0, 1.0) : 0;
    auto& now = parameters_[size_t(index)];
    now.target = x;
    // Before the event plays it is there at once.
    now.seeking = p.seek > 0 && seconds_ > 0;
    if (!now.seeking) now.x = x;
    now.passed = size_t(std::upper_bound(p.sustain.begin(), p.sustain.end(), x) - p.sustain.begin());
    now.sustained = false;
}

void EventPlayback::setDistance(double distance) {
    std::lock_guard lock(mutex_);
    distance_ = distance;
    for (size_t i = 0; i < parameters_.size(); ++i) {
        const auto& p = plan_->parameters[i];
        if (p.distance && p.maximum > p.minimum)
            parameters_[i].x = parameters_[i].target = std::clamp((distance - p.minimum) / (p.maximum - p.minimum), 0.0, 1.0);
    }
}

void EventPlayback::setDirection(double degrees) {
    std::lock_guard lock(mutex_);
    direction_ = degrees;
}

void EventPlayback::keyOff() {
    std::lock_guard lock(mutex_);
    for (auto& p : parameters_)
        if (p.sustained) {
            p.sustained = false;
            ++p.passed;
        }
}

void EventPlayback::stop() {
    std::lock_guard lock(mutex_);
    if (stopping_ || plan_->fadeOut <= 0 || fade_ <= 0) playing_ = false;
    stopping_ = true;
}

bool EventPlayback::playing() const {
    std::lock_guard lock(mutex_);
    return playing_;
}

EventPlayback::State EventPlayback::state() const {
    std::lock_guard lock(mutex_);
    State s;
    s.playing = playing_;
    s.waiting = waiting_;
    s.seconds = seconds_;
    for (size_t i = 0; i < parameters_.size(); ++i) {
        const auto& p = plan_->parameters[i];
        s.parameters.push_back(p.minimum + parameters_[i].x * (p.maximum - p.minimum));
        s.sustained |= parameters_[i].sustained;
    }
    for (const auto& l : layers_)
        for (const auto& r : l)
            for (const auto& v : r.voices)
                if (v.sound && v.wait <= 0 && !s.sounds.contains(v.sound->name)) s.sounds << v.sound->name;
    return s;
}

void EventPlayback::moveParameters(double dt) {
    for (size_t i = 0; i < parameters_.size(); ++i) {
        const auto& p = plan_->parameters[i];
        auto& now = parameters_[i];
        if (p.distance) continue;
        if (now.seeking) {  // its own movement waits meanwhile
            const double step = p.seek * dt;
            now.x = now.x < now.target ? std::min(now.x + step, now.target) : std::max(now.x - step, now.target);
            now.seeking = now.x != now.target;
            continue;
        }
        if (p.velocity == 0) {
            if (p.atEnd == EventParameter::AtEnd::StopEvent && now.x >= 1) endsWhenSilent_ = true;
            continue;
        }
        if (now.sustained) continue;
        double x = now.x + p.velocity * dt;
        if (now.passed < p.sustain.size() && x >= p.sustain[now.passed]) {
            now.x = p.sustain[now.passed];
            now.sustained = true;
            continue;
        }
        if (x >= 1) {
            if (p.atEnd == EventParameter::AtEnd::StopEvent) endsWhenSilent_ = true;
            if (p.atEnd == EventParameter::AtEnd::Loop) {
                // A sound that lies over both the end and the start does not come again.
                x = std::fmod(x, 1.0);
                now.passed = 0;
            } else {
                x = 1;
            }
        }
        now.x = now.target = std::max(x, 0.0);
    }
}

size_t pickNext(PlayList& list, FevPlayMode mode, size_t n, const std::function<double(size_t)>& weightOf, const Random& random) {
    size_t chosen = 0;
    switch (mode) {
    case FevPlayMode::SEQUENTIAL:
    case FevPlayMode::SEQUENTIAL_EVENT_RESTART:
    case FevPlayMode::SEQUENTIAL_GLOBAL:
        chosen = list.next++ % n;
        break;
    case FevPlayMode::SHUFFLE:
    case FevPlayMode::SHUFFLE_GLOBAL:
        if (list.order.size() != n || list.next >= n) {
            list.order.resize(n);
            std::iota(list.order.begin(), list.order.end(), size_t(0));
            for (size_t i = n - 1; i > 0; --i) std::swap(list.order[i], list.order[std::min(i, size_t(random() * double(i + 1)))]);
            // Not the same one twice, except in the list that all events share.
            list.next = mode == FevPlayMode::SHUFFLE && n > 1 && int(list.order[0]) == list.last ? 1 : 0;
        }
        chosen = list.order[list.next++];
        break;
    default: {
        const bool noRepeat = mode == FevPlayMode::RANDOM_NO_REPEAT && n > 1;
        auto weight = [&](size_t i) { return noRepeat && int(i) == list.last ? 0.0 : weightOf(i); };
        double sum = 0;
        for (size_t i = 0; i < n; ++i) sum += weight(i);
        if (sum <= 0) {
            chosen = std::min(n - 1, size_t(random() * double(n)));
            break;
        }
        double at = random() * sum;
        for (size_t i = 0; i < n; ++i) {
            if (weight(i) <= 0) continue;
            chosen = i;
            at -= weight(i);
            if (at < 0) break;
        }
    }
    }
    list.last = int(chosen);
    return chosen;
}

const EventChoice* EventPlayback::pick(const EventSound& s) {
    if (s.choices.empty()) return nullptr;
    auto& list = s.mode == FevPlayMode::SEQUENTIAL_EVENT_RESTART ? own_[s.definition] : (*lists_)[s.definition];
    return &s.choices[pickNext(list, s.mode, s.choices.size(), [&](size_t i) { return double(s.choices[i].weight); }, random_)];
}

EventPlayback::Voice EventPlayback::newVoice(const EventSound& s) {
    Voice v;
    const EventChoice* c = pick(s);
    v.sound = c ? c->sound.get() : nullptr;
    v.volume = s.volumeLow + random_() * (s.volumeHigh - s.volumeLow);
    v.octaves = s.octavesLow + random_() * (s.octavesHigh - s.octavesLow);
    v.loop = s.loop;
    v.done = !v.sound && !v.loop;
    if (!v.sound) v.wait = kNextTry;
    return v;
}

void EventPlayback::play(Voice& v, float* out, size_t frames, const Sides& gain, double speed, double fineTune) {
    if (v.done || !v.sound || (v.ending && v.wait > 0)) { v.done |= v.ending; return; }
    if (v.fresh) v.gain = gain;
    v.fresh = false;
    const Pcm& pcm = *v.sound->pcm;
    const double step = std::max(speed * pcm.rate + fineTune, 0.0) / rate_, part = 1.0 / double(frames);
    Sides g = v.gain;
    const Sides by{(gain.leftToLeft - g.leftToLeft) * part, (gain.leftToRight - g.leftToRight) * part,
                   (gain.rightToLeft - g.rightToLeft) * part, (gain.rightToRight - g.rightToRight) * part};
    for (size_t i = 0; i < frames; ++i) {
        if (v.wait > 0) {
            v.wait -= 1 / rate_;
            continue;
        }
        const size_t end = v.loop ? v.sound->loopEnd : v.sound->end;
        if (v.position >= double(end)) {
            if (!v.loop) { v.done = true; return; }
            v.position = double(v.sound->loopStart) + std::fmod(v.position - double(end), double(v.sound->loopEnd - v.sound->loopStart));
        }
        g.leftToLeft += by.leftToLeft;
        g.leftToRight += by.leftToRight;
        g.rightToLeft += by.rightToLeft;
        g.rightToRight += by.rightToRight;
        if (v.ending && (v.end -= 1 / (kCutOff * rate_)) <= 0) { v.done = true; return; }
        const size_t a = size_t(v.position);
        const double between = v.position - double(a);
        double x[2];
        for (size_t c = 0; c < 2; ++c) {
            const double now = pcm.samples[a * 2 + c];
            const double next = a + 1 < end ? pcm.samples[(a + 1) * 2 + c] : v.loop ? pcm.samples[v.sound->loopStart * 2 + c] : 0.0f;
            x[c] = (now + (next - now) * between) * v.end;
        }
        out[i * 2] += float(x[0] * g.leftToLeft + x[1] * g.rightToLeft);
        out[i * 2 + 1] += float(x[0] * g.leftToRight + x[1] * g.rightToRight);
        v.position += step;
    }
    v.gain = gain;
}

double EventPlayback::valueOf(const std::vector<EventCurve>& curves, double otherwise) const {
    return curves.empty() ? otherwise : std::clamp(curves.back().at(parameters_[size_t(curves.back().parameter)].x), 0.0, 1.0);
}

// Where the two sides of a sound go. Those of a mono sound are the same, and only one is used.
Sides EventPlayback::sides(const EventLayer& layer, bool mono) const {
    double left = plan_->left, right = plan_->right;
    if (plan_->inSpace) {
        // Of how far it is to the side; both together have the same power all around.
        const double level = valueOf(layer.panLevel, plan_->panLevel), flat = 1 - level;
        const double side = distance_ > 0 ? std::sin(direction_ * 3.14159265358979323846 / 180) : 0, both = std::sqrt(2 - side * side);
        double l = (both - side) / 2, r = (both + side) / 2;
        if (!mono) return {flat * left + level * l, level * r, level * l, flat * right + level * r};
        if (distance_ <= 0) l = r = std::sqrt(0.875);  // where the listener is
        return {flat * left + level * l, 0, 0, flat * right + level * r};
    }
    if (!layer.pan.empty()) {
        const double y = valueOf(layer.pan, 0.5);
        left = mono ? std::sqrt(y) : std::min(1.0, 2 * y);
        right = mono ? std::sqrt(1 - y) : std::min(1.0, 2 * (1 - y));
    }
    return {left, 0, 0, right};
}

bool EventPlayback::mayGoOn() const {
    if (plan_->oneshot) return false;  // over as soon as nothing sounds
    // A parameter on its way may still reach a sound; one the listener moves may start any.
    for (size_t i = 0; i < parameters_.size(); ++i) {
        const auto& p = plan_->parameters[i];
        if (parameters_[i].sustained) return true;
        for (const auto& l : plan_->layers) {
            if (l.parameter != int(i)) continue;
            for (const auto& s : l.sounds) {
                if (p.velocity > 0 && (p.atEnd == EventParameter::AtEnd::Loop || s.from > parameters_[i].x)) return true;
                if (p.velocity == 0 && !p.distance) return true;
            }
        }
        if (p.velocity > 0 && p.atEnd == EventParameter::AtEnd::StopEvent) return true;
        if (p.distance)
            for (const auto& l : plan_->layers)
                if (l.parameter == int(i) && !l.sounds.empty()) return true;
    }
    return false;
}

void EventPlayback::piece(float* out, size_t frames) {
    const double dt = double(frames) / rate_;
    // The first piece plays the parameters as they were set.
    if (seconds_ > 0) moveParameters(dt);
    if (stopping_) fade_ -= dt / std::max(plan_->fadeOut, kCutOff);
    else if (fade_ < 1) fade_ = std::min(seconds_ > 0 ? fade_ + dt / plan_->fadeIn : 0, 1.0);
    const double event = volume_ * std::max(fade_, 0.0);
    double rolloff = 1;
    if (plan_->rolloff != EventPlan::Rolloff::None && distance_ > plan_->minDistance) {
        const double least = plan_->minDistance, most = std::max(plan_->maxDistance, least);
        const double d = std::min(distance_, most);
        if (plan_->rolloff == EventPlan::Rolloff::Logarithmic) rolloff = d > 0 ? least / d : 1;
        else rolloff = most > least ? (most - d) / (most - least) : 0;
    }
    seconds_ += dt;

    bool sounding = false;
    for (size_t li = 0; li < layers_.size(); ++li) {
        const EventLayer& layer = plan_->layers[li];
        double volume = event, octaves = octaves_;
        if (rolloff < 1) {
            const double level = valueOf(layer.panLevel, plan_->panLevel);
            volume *= 1 - level + level * rolloff;
        }
        for (const auto& c : layer.volume) volume *= std::max(c.at(parameters_[size_t(c.parameter)].x), 0.0);
        volume *= 1 - valueOf(layer.occlusion, 0);  // of several such curves the last one counts
        for (const auto& c : layer.pitch) octaves += (c.at(parameters_[size_t(c.parameter)].x) * 2 - 1) * 4;
        float* into = out;
        if (!layer.lowpass.empty()) {
            layerSound_.assign(frames * 2, 0.0f);
            into = layerSound_.data();
        }
        const Sides mono = sides(layer, true), stereo = sides(layer, false);
        const double x = layer.parameter >= 0 ? parameters_[size_t(layer.parameter)].x : 0;
        for (size_t si = 0; si < layer.sounds.size(); ++si) {
            const EventSound& s = layer.sounds[si];
            Running& r = layers_[li][si];
            const bool inside = layer.parameter < 0 || (x >= s.from - 1e-6 && x <= s.to + 1e-6);
            const auto add = [&](double wait) {
                Voice v = newVoice(s);
                if (s.pitchChance != EventSound::PitchChance::EverySound) v.octaves = r.octaves;
                v.wait += wait;
                if (!v.done) r.voices.push_back(v);
            };
            if (inside && !r.inside) {
                const double delay = s.delayMin + random_() * (s.delayMax - s.delayMin);
                if (s.pitchChance == EventSound::PitchChance::WhenTriggered) r.octaves = s.octavesLow + random_() * (s.octavesHigh - s.octavesLow);
                const auto last = std::find_if(r.voices.begin(), r.voices.end(), [](const Voice& v) { return !v.ending; });
                if (s.spawnMax > 0) {
                    r.spawning = true;
                    r.spawned = 0;
                    r.nextSpawn = delay;
                } else if (s.loop && last != r.voices.end()) {
                    last->loop = true;  // it was playing to its end
                } else if (s.loop || int(r.voices.size()) < s.spawnVoices) {
                    add(delay);
                }
            }
            if (!inside && r.inside) {
                r.spawning = false;
                if (s.loop)
                    for (auto& v : r.voices) {
                        v.ending |= s.cutOff;
                        v.loop = false;
                        v.done |= !v.sound;
                    }
            }
            r.inside = inside;
            if (r.spawning) {
                r.nextSpawn -= dt;
                // With as many as allowed playing, the next one waits for the first to end.
                if (r.nextSpawn <= 0 && int(r.voices.size()) >= s.spawnVoices) {
                    r.nextSpawn = 0;
                } else if (r.nextSpawn <= 0) {
                    r.nextSpawn += std::max(s.spawnMin + random_() * (s.spawnMax - s.spawnMin), dt);
                    add(0);
                    ++r.spawned;
                    if (s.spawnCount && r.spawned >= s.spawnCount) r.spawning = false;
                }
            }
            for (auto& v : r.voices)
                if (v.loop && !v.sound && (v.wait -= dt) <= 0) {
                    v = newVoice(s);
                    if (s.pitchChance != EventSound::PitchChance::EverySound) v.octaves = r.octaves;
                }
            double gain = volume * s.volume;
            if (s.fadeInEnd > s.from && x < s.fadeInEnd)
                gain *= fadeShape(s.fadeInType, true, std::clamp((x - s.from) / (s.fadeInEnd - s.from), 0.0, 1.0));
            else if (s.fadeOutStart < s.to && x > s.fadeOutStart)
                gain *= fadeShape(s.fadeOutType, false, std::clamp((s.to - x) / (s.to - s.fadeOutStart), 0.0, 1.0));
            double speed = 1;
            if (s.pitchParameter >= 0 && s.pitchReference > 0)
                speed = s.pitchAtZero + (1 - s.pitchAtZero) * parameters_[size_t(s.pitchParameter)].x / s.pitchReference;
            for (auto& v : r.voices) {
                const Sides& to = v.sound && v.sound->mono ? mono : stereo;
                const double g = gain * v.volume;
                play(v, into, frames, {to.leftToLeft * g, to.leftToRight * g, to.rightToLeft * g, to.rightToRight * g},
                     std::clamp(std::exp2(octaves + s.octaves + v.octaves) * speed, 0.0, 16.0), s.fineTune);
            }
            std::erase_if(r.voices, [](const Voice& v) { return v.done; });
            // A oneshot event waits for the first sound only.
            sounding |= !r.voices.empty() || (r.spawning && !(plan_->oneshot && r.spawned));
        }
        if (!layer.lowpass.empty()) {
            // Two of the simplest filters one after the other. At the top it is off.
            const double y = valueOf(layer.lowpass, 1);
            const double cutoff = layer.lowpassByOctaves ? 10 * std::pow(2200, y) : 10 + 21990 * y;
            const double w = 2 * 3.14159265358979323846 * cutoff / rate_, share = y >= 1 ? 1 : w / (1 + w);
            for (size_t i = 0; i < frames * 2; ++i) {
                auto& state = filters_[li].state[i % 2];
                state[0] += share * (layerSound_[i] - state[0]);
                state[1] += share * (state[0] - state[1]);
                out[i] += float(state[1]);
            }
        }
    }
    if (endsWhenSilent_ && !sounding) playing_ = false;
    waiting_ = !sounding;
    if ((stopping_ && fade_ <= 0) || (!sounding && !mayGoOn())) playing_ = false;
}

void EventPlayback::render(float* out, size_t frames) {
    std::lock_guard lock(mutex_);
    std::fill(out, out + frames * 2, 0.0f);
    for (size_t i = 0; i < frames && playing_; i += kPiece) piece(out + i * 2, std::min(kPiece, frames - i));
}

} // namespace audio_editor
