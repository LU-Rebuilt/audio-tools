#include "event_playback.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace audio_editor {

using lu::assets::FevPlayMode;

namespace {
constexpr size_t kPiece = 64;          // frames between two looks at the parameters
constexpr double kCutOff = 0.01;       // seconds, so that nothing clicks
}

EventPlayback::EventPlayback(std::shared_ptr<const EventPlan> plan, std::shared_ptr<PlayLists> lists, uint32_t rate, Random random)
    : plan_(std::move(plan)), lists_(std::move(lists)), rate_(rate), random_(std::move(random)) {
    parameters_.resize(plan_->parameters.size());
    for (const auto& l : plan_->layers) layers_.emplace_back(l.sounds.size());
    volume_ = plan_->volume * (1 - random_() * plan_->volumeRandom);
    octaves_ = plan_->octaves + (random_() * 2 - 1) * plan_->octavesRandom;
}

void EventPlayback::setParameter(int index, double value) {
    std::lock_guard lock(mutex_);
    const auto& p = plan_->parameters.at(size_t(index));
    const double range = p.maximum - p.minimum;
    const double x = range > 0 ? std::clamp((value - p.minimum) / range, 0.0, 1.0) : 0;
    auto& now = parameters_[size_t(index)];
    now.target = x;
    if (p.seek <= 0 || p.velocity != 0) now.x = x;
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
    if (stopping_ || plan_->fadeOut <= 0) playing_ = false;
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
        if (p.velocity == 0) {
            if (now.x != now.target) {
                const double step = p.seek * dt;
                now.x = now.x < now.target ? std::min(now.x + step, now.target) : std::max(now.x - step, now.target);
            }
            if (p.atEnd == EventParameter::AtEnd::StopEvent && now.x >= 1) stopping_ = true;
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
            if (p.atEnd == EventParameter::AtEnd::StopEvent) stopping_ = true;
            if (p.atEnd == EventParameter::AtEnd::Loop) {
                x = std::fmod(x, 1.0);
                now.passed = 0;
                // Sounds that play once start again; loops that are still under it go on.
                for (size_t l = 0; l < layers_.size(); ++l)
                    if (plan_->layers[l].parameter == int(i))
                        for (size_t s = 0; s < layers_[l].size(); ++s)
                            if (!plan_->layers[l].sounds[s].loop) layers_[l][s].inside = false;
            } else {
                x = 1;
            }
        }
        now.x = now.target = std::max(x, 0.0);
    }
}

const EventChoice* EventPlayback::pick(const EventSound& s) {
    const size_t n = s.choices.size();
    if (!n) return nullptr;
    auto& list = s.mode == FevPlayMode::SEQUENTIAL_EVENT_RESTART ? own_[s.definition] : (*lists_)[s.definition];
    size_t chosen = 0;
    switch (s.mode) {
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
            for (size_t i = n - 1; i > 0; --i) std::swap(list.order[i], list.order[std::min(i, size_t(random_() * double(i + 1)))]);
            list.next = 0;
        }
        chosen = list.order[list.next++];
        break;
    default: {
        const bool noRepeat = s.mode == FevPlayMode::RANDOM_NO_REPEAT && n > 1;
        auto weight = [&](size_t i) { return noRepeat && int(i) == list.last ? 0.0 : double(s.choices[i].weight); };
        double sum = 0;
        for (size_t i = 0; i < n; ++i) sum += weight(i);
        if (sum <= 0) {
            chosen = std::min(n - 1, size_t(random_() * double(n)));
            break;
        }
        double at = random_() * sum;
        for (size_t i = 0; i < n; ++i) {
            if (weight(i) <= 0) continue;
            chosen = i;
            at -= weight(i);
            if (at < 0) break;
        }
    }
    }
    list.last = int(chosen);
    return &s.choices[chosen];
}

EventPlayback::Voice EventPlayback::newVoice(const EventSound& s) {
    Voice v;
    const EventChoice* c = pick(s);
    v.sound = c ? c->sound.get() : nullptr;
    // In decibels chance is even: the ear hears it that way.
    v.volume = s.volumeRandom < 1 ? std::pow(std::max(s.volumeRandom, 0.001), random_()) : 1;
    v.octaves = (random_() * 2 - 1) * s.octavesRandom;
    v.loop = s.loop && s.spawnMax == 0;
    v.done = !v.sound && !v.loop;
    if (!v.sound) v.wait = 1;
    return v;
}

void EventPlayback::play(Voice& v, const EventSound& s, float* out, size_t frames, double gain, double rate) {
    if (v.done || (v.ending && v.wait > 0)) { v.done = true; return; }
    if (v.gain < 0) v.gain = gain;
    const double step = v.ending ? -1 / (kCutOff * rate_) : (gain - v.gain) / double(frames);
    for (size_t i = 0; i < frames; ++i) {
        if (v.wait > 0) {
            v.wait -= 1 / rate_;
            if (v.wait > 0 || v.sound) continue;
        }
        const size_t end = !v.sound ? 0 : v.loop ? v.sound->loopEnd : v.sound->end;
        if (!v.sound || v.position >= double(end)) {
            if (!v.loop) { v.done = true; return; }
            const double over = v.sound ? v.position - double(end) : 0;
            if (s.choices.size() == 1 && v.sound) {
                const double length = double(v.sound->loopEnd - v.sound->loopStart);
                v.position = double(v.sound->loopStart) + std::fmod(over, length);
            } else {
                const double now = v.gain;
                v = newVoice(s);
                v.gain = now;
                if (!v.sound) continue;
                v.position = std::min(over, double(v.sound->loopEnd) - 1);
            }
        }
        v.gain += step;
        if (v.ending && v.gain <= 0) { v.done = true; return; }
        const Pcm& pcm = *v.sound->pcm;
        const size_t a = size_t(v.position), last = v.loop ? v.sound->loopEnd : v.sound->end;
        const float part = float(v.position - double(a));
        for (size_t c = 0; c < 2; ++c) {
            const float x = pcm.samples[a * 2 + c];
            const float y = a + 1 < last ? pcm.samples[(a + 1) * 2 + c] : v.loop ? pcm.samples[v.sound->loopStart * 2 + c] : 0.0f;
            out[i * 2 + c] += float((x + (y - x) * part) * v.gain);
        }
        v.position += rate * pcm.rate / rate_;
    }
}

bool EventPlayback::mayGoOn() const {
    // A parameter on its way may still reach a sound; one the listener moves may start any.
    for (size_t i = 0; i < parameters_.size(); ++i) {
        const auto& p = plan_->parameters[i];
        if (parameters_[i].sustained) return true;
        for (const auto& l : plan_->layers) {
            if (l.parameter != int(i)) continue;
            for (const auto& s : l.sounds) {
                if (p.velocity > 0 && (p.atEnd == EventParameter::AtEnd::Loop || s.from > parameters_[i].x)) return true;
                if (p.velocity == 0 && !p.distance && !plan_->oneshot) return true;
            }
        }
        if (p.velocity > 0 && p.atEnd == EventParameter::AtEnd::StopEvent) return true;
        if (p.distance && !plan_->oneshot)
            for (const auto& l : plan_->layers)
                if (l.parameter == int(i) && !l.sounds.empty()) return true;
    }
    return false;
}

void EventPlayback::piece(float* out, size_t frames) {
    const double dt = double(frames) / rate_;
    // The first piece plays the parameters as they were set.
    if (seconds_ > 0) moveParameters(dt);
    double event = volume_;
    if (plan_->rolloff != EventPlan::Rolloff::None && distance_ > plan_->minDistance) {
        const double least = plan_->minDistance, most = std::max(plan_->maxDistance, least);
        const double d = std::min(distance_, most);
        if (plan_->rolloff == EventPlan::Rolloff::Logarithmic) event *= d > 0 ? least / d : 1;
        else event *= most > least ? (most - d) / (most - least) : 0;
    }
    if (seconds_ < plan_->fadeIn) event *= seconds_ / plan_->fadeIn;
    if (stopping_) {
        fade_ -= dt / std::max(plan_->fadeOut, kCutOff);
        event *= std::max(fade_, 0.0);
    }
    seconds_ += dt;

    bool sounding = false;
    for (size_t li = 0; li < layers_.size(); ++li) {
        const EventLayer& layer = plan_->layers[li];
        double volume = event, octaves = octaves_;
        for (const auto& c : layer.volume) volume *= std::max(c.at(parameters_[size_t(c.parameter)].x), 0.0);
        for (const auto& c : layer.pitch) octaves += (c.at(parameters_[size_t(c.parameter)].x) * 2 - 1) * 4;
        const double x = layer.parameter >= 0 ? parameters_[size_t(layer.parameter)].x : 0;
        for (size_t si = 0; si < layer.sounds.size(); ++si) {
            const EventSound& s = layer.sounds[si];
            Running& r = layers_[li][si];
            const bool inside = layer.parameter < 0 || (x >= s.from - 1e-6 && x <= s.to + 1e-6);
            if (inside && !r.inside) {
                if (s.spawnMax > 0) {
                    r.spawning = true;
                    r.spawned = 0;
                    r.nextSpawn = s.delayMin + random_() * (s.delayMax - s.delayMin);
                } else {
                    // A loop that still plays to its end starts anew only once.
                    if (s.loop) for (auto& v : r.voices) v.ending = true;
                    Voice v = newVoice(s);
                    v.wait += s.delayMin + random_() * (s.delayMax - s.delayMin);
                    r.voices.push_back(v);
                }
            }
            if (!inside && r.inside && s.loop) {
                r.spawning = false;
                for (auto& v : r.voices) {
                    v.ending |= s.cutOff;
                    v.loop &= s.cutOff;
                    v.done |= !v.sound && !v.loop;
                }
            }
            r.inside = inside;
            if (r.spawning) {
                r.nextSpawn -= dt;
                if (r.nextSpawn <= 0) {
                    r.nextSpawn += std::max(s.spawnMin + random_() * (s.spawnMax - s.spawnMin), dt);
                    if (int(r.voices.size()) < s.spawnVoices) {
                        Voice v = newVoice(s);
                        if (!v.done) r.voices.push_back(v);
                        if (s.spawnCount && ++r.spawned >= s.spawnCount) r.spawning = false;
                    }
                }
            }
            double gain = volume * s.volume;
            if (s.fadeInEnd > s.from && x < s.fadeInEnd) gain *= std::clamp((x - s.from) / (s.fadeInEnd - s.from), 0.0, 1.0);
            if (s.fadeOutStart < s.to && x > s.fadeOutStart) gain *= std::clamp((s.to - x) / (s.to - s.fadeOutStart), 0.0, 1.0);
            double speed = 1;
            if (s.pitchParameter >= 0 && s.pitchReference > 0)
                speed = s.pitchAtZero + (1 - s.pitchAtZero) * parameters_[size_t(s.pitchParameter)].x / s.pitchReference;
            for (auto& v : r.voices)
                play(v, s, out, frames, gain * v.volume,
                     std::clamp(std::exp2(octaves + s.octaves + v.octaves) * speed, 0.0, 16.0));
            std::erase_if(r.voices, [](const Voice& v) { return v.done; });
            sounding |= r.spawning || !r.voices.empty();
        }
    }
    waiting_ = !sounding;
    if ((stopping_ && fade_ <= 0) || (!sounding && !mayGoOn())) playing_ = false;
}

void EventPlayback::render(float* out, size_t frames) {
    std::lock_guard lock(mutex_);
    std::fill(out, out + frames * 2, 0.0f);
    for (size_t i = 0; i < frames && playing_; i += kPiece) piece(out + i * 2, std::min(kPiece, frames - i));
}

} // namespace audio_editor
