#include "music_playback.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace audio_editor {

using namespace lu::assets;

namespace {
constexpr size_t kPiece = 64;       // frames between two looks at the rules
constexpr double kSoon = 0.02;      // seconds that a start takes
constexpr double kTimeline = 0.4;   // the same for a segment that starts in its middle
constexpr double kEndLead = 0.5;    // how long before a segment's end the next one is chosen
constexpr double kPointLead = 0.4;  // and before a bar or beat
constexpr double kShortest = 1.0 / 60;
constexpr size_t kSteps = 1000;

bool onAll(FevSamplePlaybackMode m) { return m >= FevSamplePlaybackMode::SEQUENTIAL_GLOBAL; }

FevPlayMode playMode(FevSamplePlaybackMode m) {
    switch (m) {
    case FevSamplePlaybackMode::SEQUENTIAL:
    case FevSamplePlaybackMode::SEQUENTIAL_GLOBAL: return FevPlayMode::SEQUENTIAL;
    case FevSamplePlaybackMode::RANDOM: return FevPlayMode::RANDOM;
    case FevSamplePlaybackMode::RANDOM_WITHOUT_REPEAT:
    case FevSamplePlaybackMode::RANDOM_WITHOUT_REPEAT_GLOBAL: return FevPlayMode::RANDOM_NO_REPEAT;
    default: return FevPlayMode::SHUFFLE_GLOBAL;  // the last one can be the first of the next round
    }
}
}

std::set<uint32_t> segmentsFrom(const FdpMusic& music, uint32_t theme) {
    std::set<uint32_t> all;
    std::vector<uint32_t> look;
    for (const auto& t : music.themes)
        if (t.thmd.theme_id == theme) look = t.thmd.start_sequence_ids;
    while (!look.empty()) {
        const uint32_t s = look.back();
        look.pop_back();
        if (!all.insert(s).second) continue;
        const auto links = music.links_from.find(s);
        if (links == music.links_from.end()) continue;
        for (const auto& l : music.links)
            if (std::find(links->second.begin(), links->second.end(), l.lnkd.link_id) != links->second.end()) look.push_back(l.lnkd.end_segment_id);
    }
    return all;
}

MusicPlayback::MusicPlayback(std::shared_ptr<const FdpMusic> music, uint32_t rate, Random random)
    : music_(std::move(music)), rate_(rate), random_(std::move(random)) {
    std::map<uint32_t, const FdpMusicLink*> links;
    for (const auto& l : music_->links) links[l.lnkd.link_id] = &l;
    for (const auto& s : music_->segments) {
        auto& to = segments_[s.sgmd.segment_id];
        to.data = &s;
        const double beat = s.sgmd.beats_per_minute > 0 ? 60.0 / double(s.sgmd.beats_per_minute) * 4 / std::max<int>(s.sgmd.time_signature_beat_value, 1) : 0;
        const int beats = s.sgmd.time_signature_beats;
        const double length = double(s.sgmd.length_seconds);
        to.length = frames(std::max(length, kShortest));
        // The step sequence has two bits for each beat of a bar.
        std::map<Frames, uint32_t> points;
        if (beat > 0 && beats > 0)
            for (int half = 0; half * beat / 2 < length - 1e-3; ++half) {
                const int inBar = half % (beats * 2);
                const uint32_t kinds = (inBar == 0 ? FEV_MUSIC_TRANSITION_ON_BAR : 0) | (inBar < 32 && (s.sgmd.step_sequence >> inBar & 1) ? FEV_MUSIC_TRANSITION_ON_BEAT : 0);
                if (kinds) points[frames(half * beat / 2)] = kinds;
            }
        uint32_t atEnd = FEV_MUSIC_TRANSITION_AT_SEGMENT_END;
        if (beat > 0 && beats > 0) {
            const double halves = length / (beat / 2), whole = std::round(halves);
            if (std::abs(halves - whole) * beat / 2 < 1e-3) {
                const int inBar = int(std::fmod(whole, beats * 2));
                if (inBar == 0) atEnd |= FEV_MUSIC_TRANSITION_ON_BAR;
                if (inBar < 32 && (s.sgmd.step_sequence >> inBar & 1)) atEnd |= FEV_MUSIC_TRANSITION_ON_BEAT;
            }
        }
        points.erase(points.lower_bound(to.length), points.end());
        to.points.assign(points.begin(), points.end());
        to.points.push_back({to.length, atEnd});
        if (const auto from = music_->links_from.find(s.sgmd.segment_id); from != music_->links_from.end())
            for (uint32_t l : from->second)
                if (links.count(l)) to.links.push_back(links[l]);
    }
    for (const auto& t : music_->themes) {
        themes_[t.thmd.theme_id] = {&t, t.thmd.playback_method == FevThemePlaybackMethod::CONCURRENT};
        for (uint32_t s : t.thmd.end_sequence_ids)
            if (const auto at = segments_.find(s); at != segments_.end()) at->second.ends = true;
    }
    if (music_->has_settings) volume_ = double(music_->settings.volume);
}

MusicPlayback::Frames MusicPlayback::frames(double seconds) const { return std::llround(seconds * rate_); }

void MusicPlayback::addSounds(const MusicSounds& sounds) {
    std::lock_guard lock(mutex_);
    for (const auto& s : sounds) sounds_.insert(s);  // one that plays stays
}

// ── what the game asks for ──────────────────────────────────────────────────

uint32_t MusicPlayback::themeOf(uint32_t segment) const {
    const auto s = segments_.find(segment);
    return s == segments_.end() ? 0 : s->second.data->sgmd.theme_id;
}

const MusicPlayback::Theme* MusicPlayback::themeOfCue(uint32_t cue) const {
    for (const auto& s : music_->scenes)
        for (const auto& c : s.cue_instances)
            if (c.cue_id == cue)
                if (const auto t = themes_.find(c.theme_id); t != themes_.end()) return &t->second;
    return nullptr;
}

uint32_t MusicPlayback::target() const {
    for (auto c = cues_.rbegin(); c != cues_.rend(); ++c)
        if (const auto* t = themeOfCue(*c); t && !t->concurrent) return t->data->thmd.theme_id;
    return 0;
}

// A concurrent theme knows only itself.
uint32_t MusicPlayback::target(const Line& line) const {
    if (!line.theme) return target();
    const bool active = std::any_of(cues_.begin(), cues_.end(), [&](uint32_t c) { const auto* t = themeOfCue(c); return t && t->data->thmd.theme_id == line.theme; });
    return active ? line.theme : 0;
}

void MusicPlayback::beginCue(uint32_t cue) {
    std::lock_guard lock(mutex_);
    begin(cue);
}

void MusicPlayback::endCue(uint32_t cue) {
    std::lock_guard lock(mutex_);
    end(cue);
}

void MusicPlayback::promptCue(uint32_t cue) {
    std::lock_guard lock(mutex_);
    if (std::find(cues_.begin(), cues_.end(), cue) != cues_.end()) return;
    begin(cue);
    end(cue);
}

void MusicPlayback::setParameter(uint32_t parameter, float value) {
    std::lock_guard lock(mutex_);
    parameters_[parameter] = value;
}

void MusicPlayback::begin(uint32_t cue) {
    if (std::find(cues_.begin(), cues_.end(), cue) != cues_.end()) return;
    const uint32_t before = target();
    cues_.push_back(cue);
    const auto* theme = themeOfCue(cue);
    if (!theme) return;
    if (!theme->concurrent) {
        setTarget(before);
        return;
    }
    // Beside the sequenced theme, once at a time, and without its default transition.
    Line line;
    line.theme = theme->data->thmd.theme_id;
    for (const auto* list : {&lines_, &coming_})
        for (const auto& l : *list)
            if (l.theme == line.theme) return;
    const uint32_t s = startOf(line.theme, line.theme);
    if (!s) return;
    const auto* beside = main();
    const Frames at = now_ + soon(s);
    line.now = go(s, 0, beside ? nextPoint(*beside, at, theme->data->thmd.quantization) : at);
    coming_.push_back(line);
}

void MusicPlayback::end(uint32_t cue) {
    const uint32_t before = target();
    std::erase(cues_, cue);
    setTarget(before);
}

void MusicPlayback::setTarget(uint32_t before) {
    const uint32_t now = target();
    if (now == before) return;
    waiting_ = {};
    if (!now) return;  // what plays goes on to its conclusion
    const auto* playing = main();
    // Back before it was left.
    if (playing && before && (themeOf(playing->now.segment) == now || (playing->next.scheduled && themeOf(playing->next.segment) == now))) return;
    std::erase_if(coming_, [](const Line& l) { return !l.theme; });
    if (!playing) {
        const uint32_t s = startOf(now, now);
        if (!s) return;
        Line line;
        line.now = go(s, 0, now_ + soon(s));
        coming_.push_back(line);
        return;
    }
    const auto& theme = themes_.at(now).data->thmd;
    if (theme.default_transition != FevThemeDefaultTransition::NEVER) waiting_ = {now, now_ + frames(theme.transition_timeout / 1000.0)};
    transition();  // already, so that a prompted cue has its effect
}

// ── the rules ───────────────────────────────────────────────────────────────

bool MusicPlayback::holds(const std::vector<FdpMusicCondition>& condition, uint32_t target) const {
    return std::all_of(condition.begin(), condition.end(), [&](const FdpMusicCondition& c) {
        if (!c.is_parameter) switch (c.cms.condition_type) {
            case FevConditionType_Cms::ON_THEME: return target == c.cms.theme_id;
            case FevConditionType_Cms::ON_CUE: return std::find(cues_.begin(), cues_.end(), c.cms.cue_id) != cues_.end();
            case FevConditionType_Cms::NO_THEME: return target == 0;
            default: return false;
        }
        const auto set = parameters_.find(c.cprm.param_id);
        const float x = set == parameters_.end() ? 0.0f : set->second;
        const float a = std::bit_cast<float>(c.cprm.value_1), b = std::bit_cast<float>(c.cprm.value_2);
        bool is = false;
        switch (c.cprm.condition_type) {
        case FevConditionType_Cprm::EQUAL_TO: is = x == a; break;
        case FevConditionType_Cprm::GREATER_THAN: is = x > a; break;
        case FevConditionType_Cprm::GREATER_THAN_INCLUDING: is = x >= a; break;
        case FevConditionType_Cprm::LESS_THAN: is = x < a; break;
        case FevConditionType_Cprm::LESS_THAN_INCLUDING: is = x <= a; break;
        case FevConditionType_Cprm::BETWEEN: is = x > a && x < b; break;
        case FevConditionType_Cprm::BETWEEN_INCLUDING: is = x >= a && x <= b; break;
        }
        return is != (c.cprm.negated != 0);
    });
}

uint32_t MusicPlayback::startOf(uint32_t theme, uint32_t target) const {
    const auto& t = *themes_.at(theme).data;
    for (size_t i = 0; i < t.thmd.start_sequence_ids.size(); ++i)
        if (segments_.count(t.thmd.start_sequence_ids[i]) && (i >= t.start_conditions.size() || holds(t.start_conditions[i], target))) return t.thmd.start_sequence_ids[i];
    return 0;
}

MusicPlayback::Frames MusicPlayback::soon(uint32_t segment) const {
    return frames(segments_.at(segment).data->sgmd.timeline_id ? kTimeline : kSoon);
}

MusicPlayback::Go MusicPlayback::go(uint32_t segment, uint32_t link, Frames at) {
    const auto& s = segments_.at(segment);
    Go g;
    g.segment = segment;
    g.link = link;
    g.scheduled = true;
    // The list goes on only when the segment follows itself; else it starts over.
    bool timeline = false;
    for (const auto* list : {&lines_, &coming_})
        for (const auto& l : *list)
            for (const auto* other : {&l.now, &l.next}) {
                if (!other->scheduled) continue;
                if (other->segment == segment && !g.list) g.list = other->list;
                timeline |= segments_.at(other->segment).data->sgmd.timeline_id == s.data->sgmd.timeline_id;
            }
    if (onAll(s.data->play_mode)) {
        auto& list = shared_[segment];
        if (!list) list = std::make_shared<PlayList>();
        g.list = list;
    }
    if (!g.list) g.list = std::make_shared<PlayList>();
    if (!s.data->samples.empty()) {
        g.file = pickNext(*g.list, playMode(s.data->play_mode), s.data->samples.size(), [](size_t) { return 1.0; }, random_);
        const auto& f = s.data->samples[g.file];
        if (const auto sound = sounds_.find({f.bank_name, f.index}); sound != sounds_.end()) g.sound = sound->second.get();
    }
    // Segments on one timeline are in step with each other as long as one of them plays.
    if (const uint32_t t = s.data->sgmd.timeline_id) {
        if (!timeline) timelines_[t] = at;
        g.from = (at - timelines_[t]) % s.length;
    }
    g.start = at - g.from;
    return g;
}

MusicPlayback::Frames MusicPlayback::changesAt(const Line& l) const {
    return l.next.scheduled ? l.next.start + l.next.from : l.now.start + segments_.at(l.now.segment).length;
}

MusicPlayback::Frames MusicPlayback::nextPoint(const Line& line, Frames from, FevThemeQuantization quantization) const {
    if (quantization == FevThemeQuantization::FREE) return from;
    const Frames change = changesAt(line);
    const auto look = [&](const Go& g, Frames until) -> Frames {
        const auto& s = segments_.at(g.segment);
        // Without steps there is no beat to wait for but the first one.
        const uint32_t kind = quantization == FevThemeQuantization::ON_BEAT && s.data->sgmd.step_sequence ? FEV_MUSIC_TRANSITION_ON_BEAT : FEV_MUSIC_TRANSITION_ON_BAR;
        for (const auto& [at, kinds] : s.points)
            if ((kinds & kind) && g.start + at >= from && g.start + at <= until) return g.start + at;
        return -1;
    };
    if (const Frames at = look(line.now, change); at >= 0) return at;
    if (line.next.scheduled)
        if (const Frames at = look(line.next, line.next.start + segments_.at(line.next.segment).length); at >= 0) return at;
    return std::max(from, change);
}

MusicPlayback::Line* MusicPlayback::main() {
    for (auto l = lines_.rbegin(); l != lines_.rend(); ++l)
        if (!l->theme) return l->change < 0 ? nullptr : &*l;
    return nullptr;
}

void MusicPlayback::transition() {
    auto* from = main();
    if (!from) queued_ = 0;
    if (!waiting_.theme || (from && now_ < waiting_.armed)) return;
    const auto& theme = themes_.at(waiting_.theme).data->thmd;
    const bool fades = theme.default_transition == FevThemeDefaultTransition::CROSSFADE;
    const uint32_t s = startOf(waiting_.theme, target());
    waiting_ = {};
    if (!s) return;
    if (!fades) {
        // When the music ended meanwhile there is no end to come any more.
        if (from) queued_ = s;
        return;
    }
    // The new one begins beside what plays, which then fades.
    queued_ = 0;
    const Frames at = now_ + soon(s);
    Line line;
    line.now = go(s, 0, from ? nextPoint(*from, at, theme.quantization) : at);
    if (theme.crossfade_duration) {
        line.volume = 0;
        line.change = 1 / (theme.crossfade_duration / 1000.0 * rate_);
    }
    coming_.push_back(line);
}

void MusicPlayback::decide(Line& line) {
    const auto& s = segments_.at(line.now.segment);
    while (!line.next.scheduled && line.point < s.points.size()) {
        const auto [offset, kinds] = s.points[line.point];
        const bool atEnd = line.point + 1 == s.points.size();
        const Frames at = line.now.start + offset;
        if (now_ < at - frames(atEnd ? kEndLead : kPointLead)) return;
        ++line.point;
        const uint32_t wanted = target(line);
        const bool first = &line == main();
        if (first && std::any_of(coming_.begin(), coming_.end(), [](const Line& l) { return !l.theme; })) continue;
        if (first && queued_) {
            if (!atEnd) continue;
            line.next = go(queued_, 0, at);
            queued_ = 0;
            return;
        }
        if (!wanted && s.ends) continue;  // the conclusion
        for (const auto* l : s.links)
            if ((l->lnkd.transition_flags & kinds) && segments_.count(l->lnkd.end_segment_id) && holds(l->condition, wanted)) {
                line.next = go(l->lnkd.end_segment_id, l->lnkd.link_id, at);
                if (first && themeOf(line.next.segment) == waiting_.theme) waiting_ = {};
                return;
            }
    }
}

void MusicPlayback::update() {
    const auto starts = [&](Line& l) {
        const auto& s = segments_.at(l.now.segment);
        l.point = size_t(std::upper_bound(s.points.begin(), s.points.end(), l.now.from, [](Frames f, const auto& p) { return f < p.first; }) - s.points.begin());
        steps_.push_back({l.now.start + l.now.from, l.now.segment, l.now.link, l.now.file, double(l.now.from) / rate_});
        if (steps_.size() > kSteps) steps_.pop_front();
    };
    // A segment without files is where the music ends.
    const auto empty = [&](const Go& g) { return segments_.at(g.segment).data->samples.empty(); };
    for (size_t i = 0; i < lines_.size();) {
        auto& l = lines_[i];
        if (now_ >= changesAt(l)) {
            if (!l.next.scheduled || empty(l.next)) {
                lines_.erase(lines_.begin() + ptrdiff_t(i));
                continue;
            }
            l.now = l.next;
            l.next = {};
            starts(l);
        }
        ++i;
    }
    transition();
    for (size_t i = 0; i < coming_.size();) {
        if (coming_[i].now.start + coming_[i].now.from > now_) {
            ++i;
            continue;
        }
        Line line = coming_[i];
        coming_.erase(coming_.begin() + ptrdiff_t(i));
        if (!line.theme)
            for (auto& l : lines_)
                if (!l.theme && l.change >= 0) {
                    // From where its own fade has come to, in the same time.
                    if (line.change > 0) l.change = -l.volume * line.change;
                    else l.volume = 0, l.change = -1;
                }
        std::erase_if(lines_, [](const Line& l) { return l.volume <= 0 && l.change < 0; });
        if (empty(line.now)) continue;
        starts(line);
        lines_.push_back(line);
    }
    for (auto& l : lines_) decide(l);
}

void MusicPlayback::mix(Line& line, float* out, size_t frames) {
    const BankSound* sound = line.now.sound;
    const double side = volume_ * (sound && sound->mono ? std::sqrt(0.5) : 1);
    const double step = sound ? sound->pcm->rate / rate_ : 1;
    double at = double(now_ - line.now.start) * step;
    for (size_t i = 0; i < frames; ++i, at += step) {
        if (line.change != 0) {
            line.volume = std::clamp(line.volume + line.change, 0.0, 1.0);
            if (line.volume >= 1 && line.change > 0) line.change = 0;
        }
        const size_t a = size_t(at);
        if (!sound || a >= sound->end) continue;
        const double between = at - double(a), gain = side * line.volume;
        for (size_t c = 0; c < 2; ++c) {
            const double x = sound->pcm->samples[a * 2 + c], y = a + 1 < sound->end ? sound->pcm->samples[(a + 1) * 2 + c] : 0.0f;
            out[i * 2 + c] += float((x + (y - x) * between) * gain);
        }
    }
}

void MusicPlayback::render(float* out, size_t count) {
    std::fill(out, out + count * 2, 0.0f);
    std::lock_guard lock(mutex_);
    while (count) {
        update();
        Frames piece = Frames(std::min(count, kPiece));
        for (const auto& l : lines_) piece = std::min(piece, std::max<Frames>(changesAt(l) - now_, 1));
        for (const auto& l : coming_) piece = std::min(piece, std::max<Frames>(l.now.start + l.now.from - now_, 1));
        for (auto& l : lines_) mix(l, out, size_t(piece));
        std::erase_if(lines_, [](const Line& l) { return l.volume <= 0 && l.change < 0; });
        now_ += piece;
        out += piece * 2;
        count -= size_t(piece);
    }
}

MusicPlayback::State MusicPlayback::state() const {
    std::lock_guard lock(mutex_);
    State s;
    s.seconds = double(now_) / rate_;
    for (const auto& l : lines_) {
        Playing p;
        p.segment = l.now.segment;
        p.theme = themeOf(l.now.segment);
        p.seconds = double(now_ - l.now.start) / rate_;
        p.length = double(segments_.at(l.now.segment).length) / rate_;
        p.volume = l.volume;
        p.concurrent = l.theme != 0;
        if (l.next.scheduled) {
            p.next = l.next.segment;
            p.link = l.next.link;
            p.nextIn = double(changesAt(l) - now_) / rate_;
        }
        if (l.now.sound) p.file = l.now.sound->name;
        s.playing.push_back(p);
    }
    s.cues = cues_;
    s.target = target();
    s.waiting = waiting_.theme;
    for (const auto& l : coming_)
        if (!s.waiting) s.waiting = themeOf(l.now.segment);
    s.parameters = parameters_;
    return s;
}

std::vector<MusicPlayback::Step> MusicPlayback::steps() const {
    std::lock_guard lock(mutex_);
    return {steps_.begin(), steps_.end()};
}

} // namespace audio_editor
