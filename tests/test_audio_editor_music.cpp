// Tests of the interactive music in the LU Audio Editor: how it plays, and what can be changed.

#include "fmod_dialogs.h"
#include "fmod_edit_fixtures.h"
#include "music_map.h"
#include "music_objects.h"
#include "music_playback.h"
#include "music_player.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QTimer>
#include <QUndoStack>

#include <cmath>

using namespace audio_editor;
using namespace fmod_samples;
using namespace fmod_fixtures;

namespace {

using Is = FevConditionType_Cprm;
using Change = FevThemeDefaultTransition;
constexpr uint32_t kBeat = FEV_MUSIC_TRANSITION_ON_BEAT, kBar = FEV_MUSIC_TRANSITION_ON_BAR, kEnd = FEV_MUSIC_TRANSITION_AT_SEGMENT_END;
constexpr uint32_t kRate = 1000;  // frames a second: times are in ms

// Music whose segments have a level of their own: 0.01 for segment 1, 0.02 for 2 and so on.
struct Music {
    FdpMusic m;
    MusicSounds sounds;

    uint32_t theme(Change change = Change::NEVER, uint32_t timeout = 0, uint32_t fade = 0, FevThemeQuantization sync = FevThemeQuantization::FREE, bool beside = false) {
        const uint32_t id = fdp_add_theme(m);
        auto& t = fdp_theme(m, id)->thmd;
        t.default_transition = change;
        t.transition_timeout = timeout;
        t.crossfade_duration = fade;
        t.quantization = sync;
        if (beside) t.playback_method = FevThemePlaybackMethod::CONCURRENT;
        return id;
    }
    void file(uint32_t segment, float level, double seconds) {
        auto pcm = std::make_shared<Pcm>();
        pcm->rate = kRate;
        pcm->samples.assign(size_t(seconds * kRate) * 2, level);
        auto s = std::make_shared<BankSound>();
        s->pcm = pcm;
        s->end = pcm->frames();
        const uint32_t place = uint32_t(sounds.size());
        sounds[{"B", place}] = s;
        fdp_segment(m, segment)->samples.push_back({"B", place});
        fdp_segment(m, segment)->files.push_back("f" + std::to_string(place) + ".wav");
    }
    // 4/4 at 120 beats a minute: a bar is 2 s.
    uint32_t segment(uint32_t theme, float seconds, bool start = false, bool end = false) {
        const uint32_t id = fdp_add_segment(m, theme);
        fdp_segment(m, id)->sgmd.length_seconds = seconds;
        if (seconds > 0) file(id, float(id) * 0.01f, double(seconds));
        if (start) fdp_set_start_segment(m, id, true);
        if (end) fdp_set_end_segment(m, id, true);
        return id;
    }
    void link(uint32_t from, uint32_t to, uint32_t flags = kEnd, std::vector<FdpMusicCondition> condition = {}) {
        auto& l = *fdp_link(m, fdp_add_link(m, from, to));
        l.lnkd.transition_flags = flags;
        l.condition = std::move(condition);
    }
    uint32_t cue(uint32_t theme) { return fdp_add_cue(m, "cue" + std::to_string(m.cues.size()), theme); }
};

struct Player_ {
    std::vector<float> sound;
    MusicPlayback p;
    double random = 0;
    explicit Player_(const Music& m) : p(std::make_shared<const FdpMusic>(m.m), kRate, [this] { return random; }) { p.addSounds(m.sounds); }
    void until(int ms) {
        const size_t at = sound.size() / 2;
        sound.resize(size_t(ms) * 2);
        p.render(sound.data() + at * 2, size_t(ms) - at);
    }
    // "segment@ms", for each that began.
    std::string heard() const {
        std::string s;
        for (const auto& x : p.steps()) s += (s.empty() ? "" : " ") + std::to_string(x.segment) + "@" + std::to_string(x.frame);
        return s;
    }
    double level(int ms) const { return double(sound.at(size_t(ms) * 2)) * 100; }
};

std::vector<FdpMusicCondition> none() {
    FdpMusicCondition c;
    c.cms.condition_type = FevConditionType_Cms::NO_THEME;
    return {c};
}

} // namespace

// ── playing ─────────────────────────────────────────────────────────────────
// The times and orders here are those of the game's FMOD for the same music.

TEST(MusicPlayback, SegmentsFollowTheirLinks) {
    Music m;
    const auto t = m.theme();
    const auto a = m.segment(t, 2, true), b = m.segment(t, 1), c = m.segment(t, 1);
    m.link(a, c, kEnd, {when(1, Is::EQUAL_TO, 1)});  // the first that holds
    m.link(a, b);
    m.link(b, a);
    fdp_add_parameter(m.m, "p");
    const auto cue = m.cue(t);
    Player_ p(m);
    p.until(500);
    EXPECT_EQ(p.heard(), "");  // silent until a cue begins
    p.p.beginCue(cue);
    p.until(4000);
    EXPECT_EQ(p.heard(), "1@520 2@2520 1@3520");
    EXPECT_NEAR(p.level(1000), 1, 1e-4);
    EXPECT_NEAR(p.level(3000), 2, 1e-4);
    // The next one is chosen half a second before the end.
    p.p.setParameter(1, 1);
    p.until(5100);
    p.p.setParameter(1, 0);
    p.until(7000);
    EXPECT_EQ(p.heard(), "1@520 2@2520 1@3520 3@5520");
    // Nothing leads on from it: silence, although the cue is active.
    EXPECT_EQ(p.level(6700), 0);
    EXPECT_EQ(p.p.state().cues, std::vector<uint32_t>{cue});
    EXPECT_TRUE(p.p.state().playing.empty());
}

TEST(MusicPlayback, LinksOnBarsAndBeats) {
    for (const auto& [flags, steps, expected] : {std::tuple{kBar, 0u, "1@20 2@2020"}, {kBeat, 0x55u, "1@20 2@1520"}, {kBeat, 0xaau, "1@20 2@1270"}, {kBeat, 0u, "1@20"},
                                                 {0u, 0xffu, "1@20"}, {kEnd, 0xffu, "1@20 2@4020"}}) {
        Music m;
        const auto t = m.theme();
        const auto a = m.segment(t, 4, true), b = m.segment(t, 4);
        fdp_segment(m.m, a)->sgmd.step_sequence = steps;
        fdp_add_parameter(m.m, "p");
        m.link(a, b, flags, {when(1, Is::GREATER_THAN, 0)});
        const auto cue = m.cue(t);
        Player_ p(m);
        p.p.beginCue(cue);
        p.until(700);
        p.p.setParameter(1, 1);
        p.until(4500);
        EXPECT_EQ(p.heard(), expected) << flags << " " << steps;
    }
}

TEST(MusicPlayback, ConditionsOfParameters) {
    const auto holds = [](Is test, uint8_t negated, float value) {
        Music m;
        const auto t = m.theme();
        const auto a = m.segment(t, 1, true), b = m.segment(t, 1);
        auto c = when(fdp_add_parameter(m.m, "p"), test, 1, 2);
        c.cprm.negated = negated;
        m.link(a, b, kEnd, {c});
        const auto cue = m.cue(t);
        Player_ p(m);
        p.p.setParameter(1, value);
        p.p.beginCue(cue);
        p.until(1100);
        return p.p.steps().size() == 2;
    };
    const std::pair<Is, const char*> tests[] = {{Is::EQUAL_TO, "01000"}, {Is::GREATER_THAN, "00111"}, {Is::GREATER_THAN_INCLUDING, "01111"}, {Is::LESS_THAN, "10000"},
                                                  {Is::LESS_THAN_INCLUDING, "11000"}, {Is::BETWEEN, "00100"}, {Is::BETWEEN_INCLUDING, "01110"}};
    for (const auto& [test, expected] : tests)
        for (int i = 0; i < 5; ++i) {
            const float value = float(i) / 2 + 0.5f;
            EXPECT_EQ(holds(test, 0, value), expected[i] == '1') << int(test) << " " << value;
            EXPECT_EQ(holds(test, 1, value), expected[i] == '0') << int(test) << " not " << value;
        }
}

TEST(MusicPlayback, StartSegmentsAskOnlyAtTheStart) {
    Music m;
    const auto t = m.theme();
    m.segment(t, 1, true);
    m.segment(t, 1, true);
    fdp_theme(m.m, t)->start_conditions[0] = {when(fdp_add_parameter(m.m, "p"), Is::EQUAL_TO, 1)};
    const auto cue = m.cue(t);
    Player_ p(m);
    p.p.beginCue(cue);
    p.until(100);
    EXPECT_EQ(p.heard(), "2@20");
    fdp_theme(m.m, t)->start_conditions[1] = none();
    Player_ q(m);
    q.p.beginCue(cue);
    q.until(500);
    q.p.setParameter(1, 1);
    q.until(1000);
    EXPECT_EQ(q.heard(), "");
}

TEST(MusicPlayback, TheConclusion) {
    Music m;
    const auto t = m.theme(), u = m.theme(), v = m.theme();
    const auto a = m.segment(t, 1, true, true), b = m.segment(u, 1, true), c = m.segment(v, 1, true), last = m.segment(v, 1, false, true);
    for (const auto s : {a, b}) m.link(s, s);
    m.link(c, last, kEnd, none());
    m.link(c, c);
    m.link(last, last);
    const auto run = [&](uint32_t theme) {
        const auto cue = m.cue(theme);
        Player_ p(m);
        p.p.beginCue(cue);
        p.until(1100);
        p.p.endCue(cue);
        p.until(5000);
        return p.heard();
    };
    EXPECT_EQ(run(t), "1@20 1@1020");                                // an end segment is the last one
    EXPECT_EQ(run(u), "2@20 2@1020 2@2020 2@3020 2@4020");           // without one it goes on
    EXPECT_EQ(run(v), "3@20 3@1020 4@2020");
}

TEST(MusicPlayback, ThemesQueue) {
    Music m;
    const auto t = m.theme(), u = m.theme(Change::QUEUED);
    const auto a = m.segment(t, 4, true), b = m.segment(u, 1, true);
    m.link(a, a);
    m.link(b, b);
    const auto one = m.cue(t), two = m.cue(u);
    Player_ p(m);
    p.p.beginCue(one);
    p.until(700);
    p.p.beginCue(two);
    p.until(800);
    EXPECT_EQ(p.p.state().target, u);
    p.until(5500);
    EXPECT_EQ(p.heard(), "1@20 2@4020 2@5020");
    // The first theme never comes back by itself.
    p.p.endCue(two);
    p.until(6500);
    EXPECT_EQ(p.p.state().target, t);
    EXPECT_EQ(p.heard(), "1@20 2@4020 2@5020 2@6020");
}

TEST(MusicPlayback, ATransitionIsCalledOffOnlyInItsTimeout) {
    for (const uint32_t timeout : {0u, 3000u}) {
        Music m;
        const auto t = m.theme(), u = m.theme(Change::QUEUED, timeout);
        const auto a = m.segment(t, 4, true), b = m.segment(u, 1, true);
        m.link(a, a);
        m.link(b, b);
        const auto one = m.cue(t), two = m.cue(u);
        Player_ p(m);
        p.p.beginCue(one);
        p.until(700);
        p.p.beginCue(two);
        p.until(1000);
        p.p.endCue(two);
        p.until(4500);
        EXPECT_EQ(p.heard(), timeout ? "1@20 1@4020" : "1@20 2@4020");
    }
}

TEST(MusicPlayback, ThemesCrossfade) {
    Music m;
    const auto t = m.theme(), u = m.theme(Change::CROSSFADE, 0, 1000);
    const auto a = m.segment(t, 4, true), b = m.segment(u, 4, true);
    m.link(a, a);
    m.link(b, b);
    const auto one = m.cue(t), two = m.cue(u);
    Player_ p(m);
    p.p.beginCue(one);
    p.until(1000);
    p.p.beginCue(two);
    p.until(4000);
    EXPECT_EQ(p.heard(), "1@20 2@1020");
    EXPECT_NEAR(p.level(1010), 1, 1e-3);
    EXPECT_NEAR(p.level(1520), 1 * 0.5 + 2 * 0.5, 0.01);
    EXPECT_NEAR(p.level(1770), 1 * 0.25 + 2 * 0.75, 0.01);
    EXPECT_NEAR(p.level(2100), 2, 1e-3);
    // On a bar of what plays.
    fdp_theme(m.m, u)->thmd.quantization = FevThemeQuantization::ON_BAR;
    Player_ q(m);
    q.p.beginCue(one);
    q.until(1000);
    q.p.beginCue(two);
    q.until(3000);
    EXPECT_EQ(q.heard(), "1@20 2@2020");
}

TEST(MusicPlayback, ALinkReachesTheThemeFirst) {
    Music m;
    const auto t = m.theme(), u = m.theme(Change::CROSSFADE, 5000);
    const auto a = m.segment(t, 4, true);
    m.segment(u, 1, true);
    const auto c = m.segment(u, 1);
    m.link(a, c, kBar, {onTheme(u)});
    m.link(a, a);
    m.link(c, c);
    const auto one = m.cue(t), two = m.cue(u);
    Player_ p(m);
    p.p.beginCue(one);
    p.until(700);
    p.p.beginCue(two);
    p.until(7500);
    EXPECT_EQ(p.heard(), "1@20 3@2020 3@3020 3@4020 3@5020 3@6020 3@7020");
}

TEST(MusicPlayback, ConcurrentThemesPlayBeside) {
    for (const auto& [sync, at] : {std::pair{FevThemeQuantization::FREE, 720}, {FevThemeQuantization::ON_BAR, 2020}, {FevThemeQuantization::ON_BEAT, 1020}}) {
        Music m;
        const auto t = m.theme(), u = m.theme(Change::NEVER, 0, 0, sync, true);
        const auto a = m.segment(t, 4, true), b = m.segment(u, 1, true, true);
        fdp_segment(m.m, a)->sgmd.step_sequence = 0x55;
        m.link(a, a);
        m.link(b, b);
        const auto one = m.cue(t), two = m.cue(u);
        Player_ p(m);
        p.p.beginCue(one);
        p.until(700);
        p.p.promptCue(two);
        p.p.promptCue(two);  // it is about to begin already
        p.until(4500);
        EXPECT_EQ(p.heard(), "1@20 2@" + std::to_string(at) + " 1@4020");
        EXPECT_NEAR(p.level(at + 500), 3, 1e-3);
        EXPECT_NEAR(p.level(at + 1100), 1, 1e-3);
    }
}

TEST(MusicPlayback, PlaylistsGoOnWhileTheSegmentFollowsItself) {
    Music m;
    const auto t = m.theme();
    const auto a = m.segment(t, 1, true), b = m.segment(t, 1);
    m.file(a, 0.5f, 1);
    fdp_add_parameter(m.m, "p");
    m.link(a, b, kEnd, {when(1, Is::EQUAL_TO, 1)});
    m.link(a, a);
    m.link(b, a);
    const auto cue = m.cue(t);
    const auto files = [](const MusicPlayback& p) {
        std::string s;
        for (const auto& x : p.steps()) s += x.segment == 1 ? char('a' + int(x.file)) : '-';
        return s;
    };
    Player_ p(m);
    p.p.beginCue(cue);
    p.until(3500);
    EXPECT_EQ(files(p.p), "abab");
    p.p.setParameter(1, 1);
    p.until(6500);
    EXPECT_EQ(files(p.p), "abab-a-");
}

TEST(MusicPlayback, TimelinesKeepInStep) {
    Music m;
    const auto t = m.theme(), u = m.theme(Change::CROSSFADE);
    const auto a = m.segment(t, 4, true), b = m.segment(u, 3, true);
    const auto line = fdp_add_timeline(m.m);
    for (const auto s : {a, b}) fdp_segment(m.m, s)->sgmd.timeline_id = line;
    m.link(a, a);
    m.link(b, b);
    const auto one = m.cue(t), two = m.cue(u);
    Player_ p(m);
    p.p.beginCue(one);
    p.until(1000);
    p.p.beginCue(two);
    p.until(4000);
    // It takes longer to begin, and begins 1 s in; so it ends 3 s after the timeline began.
    EXPECT_EQ(p.heard(), "1@400 2@1400 2@3400");
    EXPECT_NEAR(p.p.steps()[1].from, 1, 1e-6);
}

TEST(MusicPlayback, ASegmentWithoutAFileIsTheEnd) {
    Music m;
    const auto t = m.theme(), u = m.theme();
    const auto a = m.segment(t, 1, true), b = m.segment(t, 0);
    m.segment(u, 0, true);
    m.link(a, b);
    m.link(b, a);
    const auto one = m.cue(t), two = m.cue(u);
    Player_ p(m);
    p.p.beginCue(two);
    p.until(100);
    p.p.beginCue(one);
    p.until(4000);
    EXPECT_EQ(p.heard(), "1@120");
}

TEST(MusicPlayback, VolumeAndMono) {
    Music m;
    const auto t = m.theme();
    m.segment(t, 1, true);
    m.m.has_settings = true;
    m.m.settings = {0.5f, 1};
    const auto cue = m.cue(t);
    auto mono = std::make_shared<BankSound>(*m.sounds.begin()->second);
    mono->mono = true;
    m.sounds.begin()->second = mono;
    Player_ p(m);
    p.p.beginCue(cue);
    p.until(500);
    EXPECT_NEAR(p.level(400), 0.5 * std::sqrt(0.5), 1e-4);
}

// ── changing ────────────────────────────────────────────────────────────────

namespace {

class Score : public Steps {
protected:
    void SetUp() override {
        FevFile f = project();
        addScore(f);
        load(f, sounds_());
    }
    static std::vector<std::pair<std::string, FsbSound>> sounds_() {
        const auto pcm = [](uint32_t frames) { const auto p = noise(frames, 1, 8000); return fsb_sound_from_pcm16(p.samples, 1, 8000); };
        return {{"Flat", pcm(8000)}, {"Quiet", pcm(4000)}, {"Tone", pcm(16000)}};
    }
    const FdpMusic& m() { return doc->music(); }
    QStringList changes() { return said(projectChanges(doc->savedProject(), doc->fev())); }
    QStringList minorChanges() {
        QStringList out;
        for (const auto& s : projectChanges(doc->savedProject(), doc->fev()).settings)
            if (s.minor) out << s.object + ": " + s.setting + " " + s.before + " > " + s.after;
        return out;
    }
    static FmodPlace at(FmodPlace::Kind kind, int id, int part = -1) { return {kind, id, part}; }
};

} // namespace

TEST_F(Score, Names) {
    EXPECT_EQ(segmentName(m(), 2), "Flat (2)");
    EXPECT_EQ(themeName(m(), 1), "day (1)");
    EXPECT_EQ(conditionText(m(), fdp_link(m(), 2)->condition), "mood > 1");
    EXPECT_EQ(conditionText(m(), {when(1, Is::BETWEEN, 1, 2)}), "mood between 1 and 2");
    EXPECT_EQ(conditionText(m(), {onCue(2)}), "cue night is active");
    EXPECT_EQ(conditionText(m(), fdp_link(m(), 3)->condition), "target theme is night (2)");
    EXPECT_EQ(conditionText(m(), {}), "none");
    FevMdSgmd s;
    s.time_signature_beats = 3;
    s.step_sequence = 0xff9;
    EXPECT_EQ(stepsText(s), "1, 2½, 3, 3½");
}

TEST_F(Score, Cues) {
    EXPECT_EQ(step([&] { createCue(*doc, "dawn", 1); }), (QStringList{"+interactive music / scene 1 / cue dawn", "+interactive music / cue dawn (4)"}));
    EXPECT_EQ(changes(), QStringList{"created cue dawn (4)"});
    EXPECT_EQ(minorChanges(), QStringList{"cue dawn: Plays theme none > day, dawn (1)"});
    EXPECT_EQ(doc->shown(), at(FmodPlace::Cue, 4));
    doc->undoStack().undo();
    step([&] { renameCue(*doc, 1, "noon"); });
    EXPECT_EQ(changes(), QStringList{"renamed cue noon from day"});
    EXPECT_EQ(minorChanges(), QStringList{"Interactive music: Order of cue entries day (1); hit (3); night (2) > hit (3); night (2); noon (1)"});
    EXPECT_EQ(fdp_cue_theme(m(), 1), 1u);
    doc->undoStack().undo();
    step([&] { setCueTheme(*doc, 1, 2); });
    EXPECT_EQ(changes(), QStringList{"cue day: Plays theme day (1) > day, night (2)"});
    doc->undoStack().undo();
    step([&] { setCueTheme(*doc, 1, 0); });
    EXPECT_EQ(changes(), QStringList{"cue day: Plays theme day (1) > none"});
    doc->undoStack().undo();
    step([&] { duplicateCue(*doc, 2); });
    EXPECT_EQ(cueName(m(), 4), "night 2");
    EXPECT_EQ(fdp_cue_theme(m(), 4), 2u);
    doc->undoStack().undo();
    step([&] { deleteCue(*doc, 1); });
    EXPECT_EQ(changes(), QStringList{"deleted cue day (1)"});
    doc->undoStack().undo();
    EXPECT_EQ(fails([&] { createCue(*doc, "Night", 0); }), "There is already a cue with the name Night.");
    fails([&] { renameCue(*doc, 1, ""); });
}

TEST_F(Score, ParametersAndTimelines) {
    step([&] { createMusicParameter(*doc, "speed"); });
    EXPECT_EQ(changes(), QStringList{"created parameter of the music speed (2)"});
    doc->undoStack().undo();
    step([&] { renameMusicParameter(*doc, 1, "speed"); });
    EXPECT_EQ(changes(), QStringList{"renamed parameter of the music speed from mood"});
    doc->undoStack().undo();
    EXPECT_EQ(musicUsers(m(), at(FmodPlace::MusicParameter, 1)), QStringList{"Link Flat (2) → Flat (1): loses its condition"});
    step([&] { deleteMusicParameter(*doc, 1); });
    EXPECT_EQ(changes(), (QStringList{"deleted parameter of the music mood (1)", "link Flat (2) -> Flat (1), link 2: Condition mood > 1 > none"}));
    doc->undoStack().undo();
    step([&] { createTimeline(*doc); });
    EXPECT_EQ(changes(), QStringList{"created timeline 2"});
    doc->undoStack().undo();
    step([&] { setTimeline(*doc, {1, 3}, 1); });
    EXPECT_EQ(changes(), (QStringList{"segment Flat (1): Timeline 0 > 1", "segment Tone (3): Timeline 0 > 1"}));
    EXPECT_EQ(musicUsers(m(), at(FmodPlace::Timeline, 1)).size(), 2);
    step([&] { deleteTimeline(*doc, 1); });
    EXPECT_EQ(changes(), QStringList{"deleted timeline 1"});
}

TEST_F(Score, Themes) {
    step([&] { createTheme(*doc); });
    EXPECT_EQ(changes(), QStringList{"created theme 4 (4)"});
    doc->undoStack().undo();
    step([&] { duplicateTheme(*doc, 1); });
    EXPECT_EQ(doc->shown(), at(FmodPlace::Theme, 4));
    // Its links stay in the copy, but for the one to another theme.
    std::map<uint32_t, std::vector<uint32_t>> to;
    for (const auto& l : m().links) to[fdp_link_start(m(), l.lnkd.link_id)].push_back(l.lnkd.end_segment_id);
    EXPECT_EQ(to[5], (std::vector<uint32_t>{6}));
    EXPECT_EQ(to[6], (std::vector<uint32_t>{5, 3, 6}));
    EXPECT_EQ(fdp_theme(m(), 4)->thmd.start_sequence_ids, std::vector<uint32_t>{5});
    doc->undoStack().undo();
    EXPECT_EQ(musicUsers(m(), at(FmodPlace::Theme, 2)), (QStringList{"Cue night: plays nothing any more", "Segment Tone (3): is deleted", "Link Flat (2) → Tone (3): is deleted, as its condition could never be met"}));
    step([&] { deleteTheme(*doc, 2); });
    EXPECT_EQ(changes(), (QStringList{"deleted theme night (2)", "deleted segment Tone (3)", "deleted link Flat (2) -> Tone (3), link 3", "cue night: Plays theme night (2) > none"}));
    EXPECT_EQ(minorChanges(), QStringList{"link Flat (2) -> Flat (2), link 4: Order 3 > 2"});
}

TEST_F(Score, Segments) {
    step([&] { createSegment(*doc, 1, "test_bank", 2); });
    EXPECT_EQ(changes(), QStringList{"created segment Tone (5)"});
    EXPECT_EQ(fdp_segment(m(), 5)->sgmd.length_seconds, 2.0f);
    EXPECT_EQ(fdp_segment(m(), 5)->files, std::vector<std::string>{"sounds/Tone.wav"});
    EXPECT_EQ(fdp_segment(m(), 5)->samples[0].bank_name, "Test_Bank");
    doc->undoStack().undo();
    step([&] { duplicateSegment(*doc, 2); });
    doc->undoStack().undo();
    EXPECT_EQ(musicUsers(m(), at(FmodPlace::Segment, 1)), (QStringList{"Link Flat (2) → Flat (1): is deleted", "Theme day (1): can start with it"}));
    step([&] { deleteSegments(*doc, {1}); });
    EXPECT_EQ(changes(), (QStringList{"deleted segment Flat (1)", "deleted link Flat (1) -> Flat (2), link 1", "deleted link Flat (2) -> Flat (1), link 2", "theme day (1): Start segments Flat (1) > "}));
    EXPECT_EQ(minorChanges().size(), 2);  // the places of the links after it
    doc->undoStack().undo();
    step([&] { moveSegments(*doc, {2}, 2); });
    EXPECT_EQ(changes(), QStringList{"segment Flat (2): Theme day (1) > night (2)"});
    doc->undoStack().undo();
    // The first segment of a theme starts it.
    createTheme(*doc);
    step([&] { createSegment(*doc, 4); });
    EXPECT_EQ(fdp_theme(m(), 4)->thmd.start_sequence_ids, std::vector<uint32_t>{5});
    EXPECT_EQ(fdp_segment(m(), 5)->sgmd.length_seconds, 0.0f);
}

TEST_F(Score, StartsAndEnds) {
    step([&] { setStart(*doc, 2, true); });
    EXPECT_EQ(changes(), QStringList{"theme day (1): Start segments Flat (1) > Flat (1); Flat (2)"});
    EXPECT_FALSE(canMoveStart(*doc, 1, -1));
    ASSERT_TRUE(canMoveStart(*doc, 1, 1));
    step([&] { setStartCondition(*doc, 1, {when(1, Is::LESS_THAN, 3)}); });
    step([&] { moveStart(*doc, 1, 1); });
    EXPECT_EQ(changes(), QStringList{"theme day (1): Start segments Flat (1) > Flat (2); Flat (1) if mood < 3"});
    step([&] { setStart(*doc, 2, false); });
    EXPECT_EQ(conditionText(m(), fdp_theme(m(), 1)->start_conditions.at(0)), "mood < 3");
    doc->undoStack().setIndex(0);
    step([&] { setEnd(*doc, 2, true); });
    EXPECT_EQ(changes(), QStringList{"theme day (1): End segments  > Flat (2)"});
    step([&] { setSteps(*doc, 2, 0x11); });
    EXPECT_EQ(changes().size(), 2);
}

TEST_F(Score, FilesOfASegment) {
    step([&] { addSegmentFile(*doc, 1, "Test_Bank", 2); });
    EXPECT_EQ(changes(), (QStringList{"created file of a segment Flat (1) / sounds/Tone.wav", "segment Flat (1): Length 1 s > 2 s"}));
    ASSERT_TRUE(canMoveFile(*doc, 1, 1, -1));
    step([&] { moveSegmentFile(*doc, 1, 1, -1); });
    EXPECT_EQ(fdp_segment(m(), 1)->files[0], "sounds/Tone.wav");
    EXPECT_EQ(fdp_segment(m(), 1)->samples[0].index, 2u);
    step([&] { removeSegmentFile(*doc, 1, 0); });
    EXPECT_EQ(doc->bytes(), original);
    step([&] { setSegmentFile(*doc, 1, 0, "Test_Bank", 1); });
    EXPECT_EQ(fdp_segment(m(), 1)->sgmd.length_seconds, 0.5f);
    step([&] { removeSegmentFile(*doc, 1, 0); });
    EXPECT_EQ(fdp_segment(m(), 1)->sgmd.length_seconds, 0.0f);
    // The bank may not lose what a segment plays.
    EXPECT_NE(fails([&] { deleteSample(*doc, "Test_Bank", 2); }), "");
}

TEST_F(Score, ANewSampleMovesTheOthers) {
    // It comes before "Quiet" and "Tone", whose places the music notes.
    put(dir.filePath("Good.wav"), wavFile(noise(8000, 1, 8000)));
    const auto plan = planAddition(*doc, "Test_Bank", dir.filePath("Good.wav"));
    step([&] { addSound(*doc, plan, {}); });
    EXPECT_EQ(fdp_segment(m(), 3)->samples[0].index, 3u);
    createSegment(*doc, 1, "Test_Bank", 1);
    EXPECT_EQ(fdp_segment(m(), 5)->files[0], "Good");
}

TEST_F(Score, Links) {
    step([&] { createLink(*doc, 1, 1); });
    EXPECT_EQ(changes(), QStringList{"created link Flat (1) -> Flat (1), link 5"});
    EXPECT_EQ(doc->shown(), at(FmodPlace::Link, 5));
    ASSERT_TRUE(canMoveLink(*doc, 5, -1));
    EXPECT_FALSE(canMoveLink(*doc, 5, 1));
    step([&] { moveLink(*doc, 5, -1); });
    EXPECT_EQ(m().links_from.at(1), (std::vector<uint32_t>{5, 1}));
    EXPECT_EQ(changes(), QStringList{"created link Flat (1) -> Flat (1), link 5"});
    doc->undoStack().setIndex(0);
    step([&] { moveLink(*doc, 2, 1); });
    EXPECT_EQ(changes(), (QStringList{"link Flat (2) -> Flat (1), link 2: Order 1 > 2", "link Flat (2) -> Tone (3), link 3: Order 2 > 1"}));
    doc->undoStack().undo();
    step([&] { setLinkEnd(*doc, 1, 3); });
    EXPECT_EQ(changes(), QStringList{"link Flat (1) -> Flat (2), link 1: To Flat (2) > Tone (3)"});
    doc->undoStack().undo();
    step([&] { setLinkStart(*doc, 1, 2); });
    EXPECT_EQ(m().links_from.at(2), (std::vector<uint32_t>{2, 3, 4, 1}));
    EXPECT_EQ(changes(), QStringList{"link Flat (1) -> Flat (2), link 1: From Flat (1) > Flat (2)"});
    doc->undoStack().undo();
    fails([&] { setLinkStart(*doc, 1, 9); });
    fails([&] { setLinkStart(*doc, 9, 1); });
    step([&] { setLinkCondition(*doc, 1, {onCue(3)}); });
    EXPECT_EQ(changes(), QStringList{"link Flat (1) -> Flat (2), link 1: Condition none > on cue hit"});
    step([&] { setLinkCondition(*doc, 1, {}); });
    EXPECT_EQ(doc->bytes(), original);
    step([&] { deleteLink(*doc, 2); });
    EXPECT_EQ(changes(), QStringList{"deleted link Flat (2) -> Flat (1), link 2"});
    doc->undoStack().undo();
    // FMOD would not load it.
    fails([&] { setLinkCondition(*doc, 1, {onCue(1), onCue(2)}); });
}

TEST_F(Score, TheTempoSetsTheLength) {
    ASSERT_EQ(doc->set({at(FmodPlace::Segment, 3)}, setting("segment", "tempo (BPM)"), 50), "");
    // 2 s are 1.67 beats of 1.2 s.
    EXPECT_FLOAT_EQ(fdp_segment(m(), 3)->sgmd.length_seconds, 2.4f);
    EXPECT_EQ(changes(), (QStringList{"segment Tone (3): Length 2 s > 2.4 s", "segment Tone (3): Beats per minute 120 > 50"}));
    doc->undoStack().undo();
    ASSERT_EQ(doc->set({at(FmodPlace::Link, 1)}, setting("link", "on bar"), 1), "");
    EXPECT_EQ(fdp_link(m(), 1)->lnkd.transition_flags, kBar | kEnd);
    EXPECT_EQ(changes(), QStringList{"link Flat (1) -> Flat (2), link 1: On bar no > yes"});
}

TEST_F(Steps, MusicFromNothing) {
    ASSERT_FALSE(doc->music().present);
    step([&] { createTheme(*doc); });
    step([&] { createCue(*doc, "first", 1); });
    step([&] { createSegment(*doc, 1, "Test_Bank", 0); });
    step([&] { createLink(*doc, 1, 1); });
    EXPECT_EQ(doc->music().settings.volume, 1.0f);
    EXPECT_EQ(doc->music().scenes.size(), 1u);
    EXPECT_EQ(said(projectChanges(doc->savedProject(), doc->fev())).filter("created").size(), 5);  // with the scene its cues are in
    doc->undoStack().setIndex(0);
    EXPECT_EQ(doc->bytes(), original);
}

// ── the window ──────────────────────────────────────────────────────────────

namespace {

class ScoreWindow : public EditWindow {
protected:
    void SetUp() override {
        EditWindow::SetUp();
        FevFile f = project();
        addScore(f);
        load(f);
        put(dir.filePath("Score.fev"), fev(f));
        w->open(dir.filePath("Score.fev"));
        original = document().bytes();
        auto* v = view();
        v->askName = [this](const QString&, const QString&, const QString&, const QString&) { return name; };
        v->askChoice = [this](const QString&, const QString&, const QStringList& l, int) { list = l; return int(l.indexOf(choice)); };
        v->askWarning = [this](const QString&, const QString& t, const QStringList& l, const QString&) { warning = t; list = l; return yes; };
        v->askCondition = [this](const QString&, const FdpMusic&, const std::vector<FdpMusicCondition>&) { return condition; };
    }
    void select(FmodPlace::Kind kind, int id, int part = -1) {
        for (QTreeWidgetItemIterator i(view()->tree()); *i; ++i)
            if ((*i)->data(0, Qt::UserRole + 3).value<FmodPlace>() == FmodPlace{kind, id, part}) {
                view()->tree()->setCurrentItem(*i, 0, QItemSelectionModel::ClearAndSelect);
                return;
            }
        FAIL() << "not in the tree: " << int(kind) << " " << id;
    }
    bool run(const QString& text) {
        for (const auto& a : view()->actions(view()->tree()->currentItem()))
            if (a.text == text && a.enabled) {
                a.run();
                QApplication::processEvents();
                return true;
            }
        return false;
    }
    QString current() { return view()->tree()->currentItem()->text(0); }
    QString state() { return view()->findChild<QLabel*>("Music state")->text(); }
    void wait(int ms) {
        QTimer t;
        t.setSingleShot(true);
        t.start(ms);
        while (t.isActive()) QApplication::processEvents(QEventLoop::WaitForMoreEvents);
    }

    std::optional<QString> name;
    std::optional<std::vector<FdpMusicCondition>> condition;
    QString choice, warning;
    QStringList list;
    bool yes = true;
};

} // namespace

TEST_F(ScoreWindow, ShowsHowTheMusicGoes) {
    select(FmodPlace::Theme, 1);
    EXPECT_EQ(current(), "day (1)");
    EXPECT_EQ(view()->tree()->currentItem()->childCount(), 2);
    EXPECT_EQ(property("1. Flat (1)")->text(1), "always");
    auto* map = view()->map();
    EXPECT_TRUE(map->isVisible());
    // From left to right, with the segment of the other theme last.
    EXPECT_LT(map->box(1).right(), map->box(2).left());
    EXPECT_LT(map->box(2).right(), map->box(3).left());
    EXPECT_TRUE(map->box(4).isEmpty());
    emit map->segmentPicked(map->segmentAt(map->box(2).center()));
    EXPECT_EQ(current(), "Flat (2)");
    EXPECT_EQ(property("2. → Tone (3)")->child(0)->text(1), "target theme is night (2)");
    EXPECT_EQ(property("Reached from")->text(1), "1");
    EXPECT_NE(map->linkAt({map->box(1).right() + 20, map->box(1).center().y()}), 0u);
    emit map->linkPicked(3);
    EXPECT_EQ(current(), "→ Tone (3)");
    EXPECT_EQ(property("Condition")->text(1), "target theme is night (2)");
    select(FmodPlace::Cue, 1);
    EXPECT_EQ(property("Plays theme")->text(1), "day (1)");
}

TEST_F(ScoreWindow, LinksAreDraggedInTheDrawing) {
    select(FmodPlace::Theme, 1);
    auto* map = view()->map();
    const auto& m = document().music();
    const auto mouse = [&](QEvent::Type type, const QPoint& at, Qt::MouseButton button = Qt::LeftButton) {
        const bool move = type == QEvent::MouseMove, up = type == QEvent::MouseButtonRelease;
        QMouseEvent e(type, at, map->mapToGlobal(at), move ? Qt::NoButton : button, up ? Qt::NoButton : button, {});
        QApplication::sendEvent(map, &e);
    };
    const auto drag = [&](const QPoint& from, const QList<QPoint>& by, Qt::MouseButton button = Qt::LeftButton) {
        mouse(QEvent::MouseButtonPress, from, button);
        for (const auto& p : by) mouse(QEvent::MouseMove, p, button);
        mouse(QEvent::MouseButtonRelease, by.isEmpty() ? from : by.last(), button);
        QApplication::processEvents();
    };
    const QPoint a = map->box(1).center(), b = map->box(2).center(), tone = map->box(3).center();
    const auto text = [&] { return document().undoStack().command(document().undoStack().index() - 1)->text(); };
    const auto undo = [&] {
        document().undoStack().undo();
        QApplication::processEvents();
        EXPECT_EQ(document().bytes(), original);
        select(FmodPlace::Theme, 1);
    };
    // A new link to a segment of another theme.
    drag(a, {a + QPoint(40, 10), tone});
    EXPECT_EQ(text(), "Link Flat (1) to Tone (3)");
    EXPECT_EQ(current(), "→ Tone (3)");
    EXPECT_EQ(m.links.size(), 5u);
    undo();
    // Out and back in: to itself.
    drag(a, {{a.x(), map->box(1).bottom() + 8}, a});
    EXPECT_EQ(text(), "Link Flat (1) to Flat (1)");
    undo();
    // The end of a link, then its beginning.
    const auto on = [&](uint32_t link, bool near) {
        const uint32_t from = fdp_link_start(m, link), to = fdp_link(m, link)->lnkd.end_segment_id;
        const QRect x = map->box(from).adjusted(0, 0, 60, 0), y = map->box(to);
        for (int dx = 1; dx < 60; ++dx)
            for (int dy = 0; dy < 60; ++dy)
                if (const QPoint p(near ? map->box(from).right() + dx : y.left() - dx, (near ? x : y).top() + dy); map->linkAt(p) == link && !map->segmentAt(p)) return p;
        return QPoint();
    };
    drag(on(1, false), {b + QPoint(-120, 30), tone});
    EXPECT_EQ(text(), "Link to Tone (3)");
    EXPECT_EQ(fdp_link(m, 1)->lnkd.end_segment_id, 3u);
    undo();
    drag(on(3, true), {b, a});
    EXPECT_EQ(text(), "Link from Flat (1)");
    EXPECT_EQ(fdp_link_start(m, 3), 1u);
    EXPECT_EQ(m.links_from.at(1), (std::vector<uint32_t>{1, 3}));  // behind the one that was there
    EXPECT_FALSE(fdp_link(m, 3)->condition.empty());
    EXPECT_EQ(said(projectChanges(document().savedProject(), document().fev())), QStringList{"link Flat (2) -> Tone (3), link 3: From Flat (2) > Flat (1)"});
    undo();
    // Nothing: beside a segment, where it was, from another theme, with another button, and after Esc.
    drag(a, {a + QPoint(40, 0), {2, 2}});
    drag(on(1, false), {a, b});
    drag(tone, {tone + QPoint(0, 40), a});
    drag(on(3, true), {b, tone});
    drag(a, {b, b}, Qt::RightButton);
    mouse(QEvent::MouseButtonPress, a);
    mouse(QEvent::MouseMove, b);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, {});
    QApplication::sendEvent(map, &escape);
    mouse(QEvent::MouseButtonRelease, b);
    EXPECT_FALSE(document().undoStack().canUndo());
    EXPECT_EQ(document().bytes(), original);
    // A click still selects.
    drag(b, {});
    EXPECT_EQ(current(), "Flat (2)");
    drag(on(1, false), {});
    EXPECT_EQ(current(), "→ Flat (2)");
}

TEST_F(ScoreWindow, TheSceneSaysWhatCuesPlay) {
    select(FmodPlace::Scene, 1);
    ASSERT_TRUE(property("night"));
    EXPECT_EQ(property("night")->text(1), "plays night (2)");
    EXPECT_TRUE(view()->findChild<QLabel*>("Hint")->text().contains("order of the cues does not matter"));
    choice = "hit (3)";
    emit properties()->itemDoubleClicked(property("night"), 1);
    QApplication::processEvents();
    EXPECT_EQ(fdp_cue_theme(document().music(), 2), 3u);
    EXPECT_EQ(current(), "night");
    ASSERT_TRUE(run("Take out of the scene"));
    EXPECT_TRUE(warning.contains("stays, but plays nothing"));
    EXPECT_EQ(fdp_cue_theme(document().music(), 2), 0u);
    EXPECT_EQ(document().music().scenes[0].cue_instances.size(), 2u);
    EXPECT_FALSE(run("Take out of the scene"));
    select(FmodPlace::Scene, 1);
    EXPECT_FALSE(property("night"));
    choice = "night";
    view()->askChoice = [this](const QString&, const QString& label, const QStringList& l, int) { return int(l.indexOf(label.startsWith("Cue") ? "night" : "no cue (2)")); };
    ASSERT_TRUE(run("Add cue…"));
    EXPECT_EQ(fdp_cue_theme(document().music(), 2), 2u);
}

TEST_F(ScoreWindow, ChangesFromTheMenu) {
    select(FmodPlace::Theme, 1);
    choice = "Test_Bank / Tone";
    ASSERT_TRUE(run("New segment…"));
    EXPECT_EQ(current(), "Tone (5)");
    EXPECT_FALSE(view()->map()->box(5).isEmpty());
    choice = "Flat (1)";
    ASSERT_TRUE(run("Link to…"));
    EXPECT_EQ(current(), "→ Flat (1)");
    condition = std::vector<FdpMusicCondition>{onCue(3)};
    ASSERT_TRUE(run("Condition…"));
    EXPECT_EQ(property("Condition")->text(1), "cue hit is active");
    // A double click on the setting asks the same.
    condition = std::vector<FdpMusicCondition>{};
    emit properties()->itemDoubleClicked(property("Condition"), 1);
    QApplication::processEvents();
    EXPECT_EQ(property("Condition")->text(1), "none");
    auto* bar = edit<QComboBox>("On bar");
    ASSERT_TRUE(bar);
    bar->setCurrentIndex(0);
    done(bar);
    EXPECT_EQ(property("On bar")->text(1), "yes");

    select(FmodPlace::Segment, 5, 0);
    choice = "Test_Bank / Quiet";
    ASSERT_TRUE(run("Other file…"));
    EXPECT_EQ(current(), "Quiet.wav");

    select(FmodPlace::Cue, 1);
    name = "noon";
    ASSERT_TRUE(run("Rename…"));
    EXPECT_EQ(current(), "noon");
    yes = false;
    ASSERT_TRUE(run("Delete…"));
    EXPECT_TRUE(warning.startsWith("The cue noon is deleted. What the game asks for")) << warning.toStdString();
    EXPECT_EQ(current(), "noon");
    yes = true;
    select(FmodPlace::Theme, 2);
    ASSERT_TRUE(run("Delete…"));
    EXPECT_EQ(list.size(), 3);
    EXPECT_FALSE(fdp_theme(document().music(), 2));
    EXPECT_TRUE(errors.isEmpty()) << errors.join("\n").toStdString();
    document().undoStack().setIndex(0);
    QApplication::processEvents();
    EXPECT_EQ(document().bytes(), original);
}

TEST_F(ScoreWindow, PlaysAndFollows) {
    select(FmodPlace::Theme, 1);
    auto* music = view()->music();
    EXPECT_FALSE(music->playing());
    view()->play();
    ASSERT_TRUE(music->playing()) << errors.join("\n").toStdString();
    wait(300);
    EXPECT_TRUE(state().startsWith("Flat (1): ")) << state().toStdString();
    // Looking at another part of the music lets it play.
    select(FmodPlace::Cue, 3);
    EXPECT_TRUE(music->playing());
    music->prompt();
    wait(300);
    EXPECT_TRUE(state().contains("beside it, Quiet (4)")) << state().toStdString();
    select(FmodPlace::Cue, 2);
    music->begin();
    EXPECT_TRUE(state().contains("Active: theme day (1), night")) << state().toStdString();
    music->end();
    EXPECT_FALSE(state().contains("night, ")) << state().toStdString();
    // Something else to hear, or to look at, ends it.
    select(FmodPlace::Segment, 1);
    view()->findChild<QPushButton*>("Play")->click();
    EXPECT_FALSE(music->playing());
    select(FmodPlace::Theme, 1);
    music->begin();
    view()->tree()->setCurrentItem(item("Events", "Bang"));
    EXPECT_FALSE(music->playing());
    EXPECT_FALSE(view()->map()->isVisible());
}

TEST_F(ScoreWindow, QuestionsOpen) {
    const auto& m = document().music();
    const auto with = [&](const std::function<void(QDialog*)>& act) {
        QTimer::singleShot(0, [act] {
            auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            ASSERT_TRUE(d);
            act(d);
            d->accept();
        });
    };
    for (const auto& c : {when(1, Is::BETWEEN, 1, 2), onTheme(2), onCue(3), none()[0]}) {
        with([](QDialog*) {});
        const auto same = askCondition(nullptr, "Condition", m, {c});
        ASSERT_TRUE(same && same->size() == 1);
        EXPECT_EQ(conditionText(m, *same), conditionText(m, {c}));
    }
    with([](QDialog* d) {
        auto* kind = d->findChild<QComboBox*>("Kind");
        kind->setCurrentIndex(kind->findText("a parameter has a value"));
        d->findChild<QComboBox*>("Test")->setCurrentIndex(1);
        d->findChild<QDoubleSpinBox*>("Value")->setValue(2.5);
        d->findChild<QCheckBox*>("Not")->setChecked(true);
    });
    const auto made = askCondition(nullptr, "Condition", m, {});
    ASSERT_TRUE(made);
    EXPECT_EQ(conditionText(m, *made), "not mood > 2.5");
    with([](QDialog* d) { d->findChildren<QCheckBox*>()[2]->setChecked(true); });
    EXPECT_EQ(askSteps(nullptr, "Beats", 4, 1), 5u);
}

// ── the client's music ──────────────────────────────────────────────────────

TEST(RealFmodMusic, EveryKindOfStep) {
    NEEDS_CLIENT();
    int projects = 0, steps = 0, segments = 0, otherLength = 0;
    for (const QString& path : clientFiles("*.fev")) {
        auto doc = FmodDocument::open(path);
        const auto& m = doc->music();
        if (!m.present || m.segments.empty()) continue;
        ++projects;
        SCOPED_TRACE(path.toStdString());
        const QByteArray original = doc->bytes();
        bool banks = true;
        for (const auto& s : m.segments) try {
            ++segments;
            otherLength += std::abs(doc->segmentLength(s) - s.sgmd.length_seconds) > 1e-3f;
        } catch (const std::exception&) {
            banks = false;
        }
        // `expected`: how each of the lines begins that say what changed.
        const auto check = [&](const char* what, const std::function<void()>& change, const QStringList& expected) {
            SCOPED_TRACE(what);
            ASSERT_NO_THROW(change());
            const QByteArray now = doc->bytes();
            EXPECT_TRUE(now != original);
            EXPECT_TRUE(fmod_diff(fmod_tree(reopened(now)), fmod_tree(doc->fev())).empty());
            for (const QString& l : said(projectChanges(doc->savedProject(), doc->fev())))
                EXPECT_TRUE(std::any_of(expected.begin(), expected.end(), [&](const QString& e) { return l.startsWith(e); })) << l.toStdString();
            doc->undoStack().undo();
            EXPECT_TRUE(doc->bytes() == original);
            doc->undoStack().redo();
            EXPECT_TRUE(doc->bytes() == now);
            doc->undoStack().undo();
            ++steps;
        };
        const auto some = [](size_t n) { std::set<size_t> s; for (size_t i = 0; i < n; i += std::max<size_t>(1, n / 12)) s.insert(i); return s; };
        for (const size_t i : some(m.cues.size())) {
            const uint32_t id = m.cues[i].first;
            check("rename cue", [&] { renameCue(*doc, id, "new name"); }, {"renamed cue new name"});
            check("duplicate cue", [&] { duplicateCue(*doc, id); }, {"created cue "});
            const uint32_t theme = fdp_cue_theme(m, id), other = m.themes[m.themes[0].thmd.theme_id == theme ? 1 : 0].thmd.theme_id;
            check("cue in the scene", [&] { setCueTheme(*doc, id, other); }, {"cue "});
            if (theme) check("cue out of the scene", [&] { setCueTheme(*doc, id, 0); }, {"cue "});
            check("delete cue", [&] { deleteCue(*doc, id); }, {"deleted cue ", "deleted link ", "theme "});
        }
        for (const size_t i : some(m.themes.size())) {
            const uint32_t id = m.themes[i].thmd.theme_id;
            check("new cue", [&] { createCue(*doc, "new name", id); }, {"created cue new name"});
            check("new segment", [&] { createSegment(*doc, id); }, {"created segment ", "theme "});
            check("duplicate theme", [&] { duplicateTheme(*doc, id); }, {"created theme ", "created segment ", "created link "});
            check("delete theme", [&] { deleteTheme(*doc, id); }, {"deleted theme ", "deleted segment ", "deleted link ", "cue ", "theme "});
        }
        for (const size_t i : some(m.segments.size())) {
            const FdpMusicSegment s = m.segments[i];
            const uint32_t id = s.sgmd.segment_id;
            check("link", [&] { createLink(*doc, id, id); }, {"created link "});
            check("duplicate segment", [&] { duplicateSegment(*doc, id); }, {"created segment ", "created link ", "theme "});
            check("delete segment", [&] { deleteSegments(*doc, {id}); }, {"deleted segment ", "deleted link ", "theme "});
            check("beats", [&] { setSteps(*doc, id, s.sgmd.step_sequence ^ 2); }, {"segment "});
            if (banks && !s.samples.empty()) {
                const auto f = s.samples[0];
                check("add file", [&] { addSegmentFile(*doc, id, f.bank_name, f.index); }, {"created file of a segment ", "segment "});
                check("remove file", [&] { removeSegmentFile(*doc, id, 0); }, {"deleted file of a segment ", "segment "});
            }
        }
        for (const size_t i : some(m.links.size())) {
            const uint32_t id = m.links[i].lnkd.link_id;
            check("condition", [&] { setLinkCondition(*doc, id, {onCue(m.cues.back().first)}); }, {"link "});
            check("delete link", [&] { deleteLink(*doc, id); }, {"deleted link "});
            const uint32_t from = fdp_link_start(m, id), to = m.links[i].lnkd.end_segment_id;
            for (const auto& x : {m.segments.front().sgmd.segment_id, m.segments.back().sgmd.segment_id}) {
                if (x != to) check("link end", [&] { setLinkEnd(*doc, id, x); }, {"link "});
                if (x != from) check("link start", [&] { setLinkStart(*doc, id, x); }, {"link "});
            }
        }
        for (const auto& p : std::vector(m.parameters)) check("delete parameter", [&, id = p.first] { deleteMusicParameter(*doc, id); }, {"deleted parameter of the music ", "link ", "theme "});
        for (const uint32_t t : std::vector(m.timelines)) check("delete timeline", [&] { deleteTimeline(*doc, t); }, {"deleted timeline ", "segment "});
    }
    printf("  MUSIC projects %d steps %d segments %d with another length than their files give %d\n", projects, steps, segments, otherLength);
    EXPECT_LE(otherLength, projects);
}

TEST(RealFmodMusic, EveryThemePlays) {
    NEEDS_CLIENT();
    int themes = 0, silent = 0, loud = 0;
    for (const QString& path : clientFiles("*.fev")) {
        auto doc = FmodDocument::open(path);
        const auto music = std::make_shared<const FdpMusic>(doc->music());
        for (const auto& s : music->scenes)
            for (const auto& c : s.cue_instances) {
                MusicPlayback p(music, 8000, [] { return 0.5; });
                MusicSounds sounds;
                bool any = false;
                // Only what can be heard in the first seconds.
                for (const uint32_t start : fdp_theme(*music, c.theme_id)->thmd.start_sequence_ids)
                    for (const auto& f : fdp_segment(*music, start)->samples) {
                        any = true;
                        try { sounds[{f.bank_name, f.index}] = doc->banks().sound(f.bank_name, f.index); }
                        catch (const std::exception& e) { ADD_FAILURE() << path.toStdString() << ": " << e.what(); }
                    }
                p.addSounds(sounds);
                p.beginCue(c.cue_id);
                std::vector<float> out(8000 * 2 * 20);
                p.render(out.data(), out.size() / 2);
                ++themes;
                const bool heard = std::any_of(out.begin(), out.end(), [](float x) { return std::abs(x) > 1e-3f; });
                heard ? ++loud : ++silent;
                EXPECT_TRUE(!heard || any);
                if (p.steps().empty() && any) printf("  no start: cue %s\n", cueName(*music, c.cue_id).toUtf8().constData());
            }
    }
    printf("  CUES %d heard %d silent %d\n", themes, loud, silent);
}
