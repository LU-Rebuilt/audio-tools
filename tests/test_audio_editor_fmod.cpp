// Tests of FMOD projects in the LU Audio Editor, on a project the test makes itself. With
// LU_FMOD_DIR set to a client's root or its res/audio they also open every .fev and .fsb below it,
// decode every sample and play every event. LU_FMOD_PART=2/4 takes the second of four parts, so
// that they can run side by side; LU_FMOD_LOG names a file for one line about each event.

#include "event_playback.h"
#include "fmod_document.h"
#include "fmod_properties.h"
#include "fmod_samples.h"
#include "fmod_view.h"
#include "main_window.h"
#include "player.h"
#include "seq_list.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
#include <QThread>
#include <QTreeWidget>

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <map>
#include <random>
#include <set>

using namespace audio_editor;
using namespace fmod_samples;

namespace {

void put(const QString& path, const QByteArray& data) {
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    ASSERT_EQ(f.write(data), data.size());
}

Random half() { return [] { return 0.5; }; }

class Fmod : public testing::Test {
protected:
    void SetUp() override {
        put(dir.filePath("test_bank.fsb"), bank(readFile(TEST_DATA "/tone.mp2")));
        load(project());
    }
    void load(const FevFile& f) {
        put(dir.filePath("Test.fev"), fev(f));
        doc = FmodDocument::open(dir.filePath("Test.fev"));
    }
    const FevEvent& ev(size_t i) { return doc->fev().event_groups[0].subgroups[0].events[i]; }
    // At 8000 frames a second a flat sample comes out as it went in.
    std::unique_ptr<EventPlayback> playback(const FevEvent& e, Random random = half()) {
        plan = planEvent(*doc, e);
        return std::make_unique<EventPlayback>(plan, lists, 8000, std::move(random));
    }
    static std::vector<float> take(EventPlayback& p, size_t frames) {
        std::vector<float> both(frames * 2), left;
        p.render(both.data(), frames);
        for (size_t i = 0; i < frames; ++i) left.push_back(both[i * 2]);
        return left;
    }
    static float peak(const std::vector<float>& v) {
        float most = 0;
        for (float x : v) most = std::max(most, std::abs(x));
        return most;
    }

    QTemporaryDir dir;
    std::unique_ptr<FmodDocument> doc;
    std::shared_ptr<const EventPlan> plan;
    std::shared_ptr<PlayLists> lists = std::make_shared<PlayLists>();
};

} // namespace

TEST_F(Fmod, OpensAndWritesTheSameBytes) {
    auto d = Document::open(dir.filePath("Test.fev"));
    EXPECT_FALSE(d->modified());
    EXPECT_EQ(d->bytes(), readFile(dir.filePath("Test.fev")));
    EXPECT_EQ(d->duplicate()->bytes(), d->bytes());
}

TEST_F(Fmod, ReadsBanksWithoutTheirAudio) {
    const auto& h = doc->banks().header("Test_Bank");  // another case than the file's name
    ASSERT_EQ(h.samples.size(), 3u);
    EXPECT_EQ(h.samples[2].name, "Tone");
    EXPECT_THROW(doc->banks().header("Other"), std::runtime_error);
    put(dir.filePath("broken.fsb"), QByteArray(200, 'x'));
    put(dir.filePath("short.fsb"), "FSB4");
    FsbBanks banks(dir.path());
    EXPECT_THROW(banks.header("broken"), std::exception);
    EXPECT_THROW(banks.header("short"), std::exception);
    put(dir.filePath("open.fsb"), bank(readFile(TEST_DATA "/tone.mp2"), false));
    EXPECT_EQ(FsbBanks(dir.path()).header("open").samples.size(), 3u);
}

TEST_F(Fmod, DecodesPcmAndMpeg) {
    const auto flat = doc->banks().sound("Test_Bank", 0);
    EXPECT_EQ(flat->pcm->frames(), 8000u);
    EXPECT_FLOAT_EQ(flat->pcm->samples[0], 0.5f);
    EXPECT_FLOAT_EQ(flat->pcm->samples[1], 0.5f);
    const auto tone = doc->banks().sound("Test_Bank", 2, 500);
    EXPECT_EQ(tone->pcm->rate, 22050u);
    EXPECT_NEAR(double(tone->end) / 22050, 0.5, 0.06);
    float most = 0;
    int crossings = 0;
    for (size_t i = 2000; i < 2000 + 4410; ++i) {  // 0.2 s
        most = std::max(most, std::abs(tone->pcm->samples[i * 2]));
        crossings += (tone->pcm->samples[i * 2] < 0) != (tone->pcm->samples[i * 2 + 2] < 0);
    }
    EXPECT_GT(most, 0.2f);
    EXPECT_NEAR(crossings, 176, 3);  // 440 Hz
    EXPECT_THROW(doc->banks().sound("Test_Bank", 3), std::runtime_error);
}

TEST_F(Fmod, SimpleEventPlaysOnceWithItsCategorysVolume) {
    auto p = playback(ev(0));
    EXPECT_TRUE(plan->problems.isEmpty());
    EXPECT_TRUE(plan->notPlayed.isEmpty()) << plan->notPlayed.join("; ").toStdString();
    EXPECT_TRUE(plan->approximated.isEmpty()) << plan->approximated.join("; ").toStdString();
    auto a = take(*p, 7900);
    EXPECT_NEAR(a[100], 0.25f, 1e-4);
    EXPECT_NEAR(a[7800], 0.25f, 1e-4);
    EXPECT_TRUE(p->playing());
    EXPECT_EQ(p->state().sounds, QStringList{"Flat"});
    take(*p, 400);
    EXPECT_FALSE(p->playing());
}

// A short sound can lie wholly behind the length of its source file, because MPEG adds a start to it.
TEST_F(Fmod, OneshotPlaysAllThatTheBankHas) {
    auto late = std::make_shared<BankSound>();
    auto pcm = std::make_shared<Pcm>();
    pcm->rate = 8000;
    pcm->samples.assign(1152 * 2, 0.0f);
    std::fill(pcm->samples.begin() + 300 * 2, pcm->samples.end(), 0.5f);
    late->pcm = pcm;
    late->name = "Late";
    late->end = 200;
    auto changed = std::make_shared<EventPlan>(*planEvent(*doc, ev(0)));
    changed->layers.at(0).sounds.at(0).choices.at(0).sound = late;
    EventPlayback p(changed, lists, 8000, half());
    const auto a = take(p, 1100);
    EXPECT_EQ(a[250], 0.0f);
    EXPECT_NEAR(a[400], 0.25f, 1e-4);
    EXPECT_NEAR(a[1090], 0.25f, 1e-4);
    EXPECT_TRUE(p.playing());
    take(p, 200);
    EXPECT_FALSE(p.playing());
}

TEST_F(Fmod, LoopFollowsTheDistanceAndFadesOut) {
    auto p = playback(ev(1));
    EXPECT_DOUBLE_EQ(plan->farthest, 50);
    EXPECT_TRUE(plan->notPlayed.isEmpty()) << plan->notPlayed.join("; ").toStdString();
    take(*p, 1000);
    const float near = peak(take(*p, 8000));
    EXPECT_GT(near, 0.1f);
    EXPECT_TRUE(p->playing());
    p->setDistance(25);
    take(*p, 1000);
    EXPECT_NEAR(peak(take(*p, 4000)), near / 2, near * 0.05);
    p->setDistance(50);
    take(*p, 1000);
    EXPECT_LT(peak(take(*p, 1000)), 1e-3f);
    p->setDistance(0);
    take(*p, 1000);
    p->stop();
    take(*p, 1000);
    EXPECT_TRUE(p->playing());  // 0.2 s are 1600
    take(*p, 800);
    EXPECT_FALSE(p->playing());
}

TEST_F(Fmod, RolloffOfFmodsOwn) {
    FevEvent e = ev(0);
    e.threed_flags.mode_3d = true;
    setWord(e.threed_flags.raw, 0x00180010);
    e.threed_pan_level = 1;
    const double front = std::sqrt(0.5);  // each speaker's share of what comes from the front
    auto p = playback(e);
    p->setDistance(20);
    EXPECT_NEAR(take(*p, 100)[50], 0.125 * front, 1e-3);
    // As if in 2D, the distance does nothing.
    e.threed_pan_level = 0;
    p = playback(e);
    p->setDistance(20);
    EXPECT_NEAR(take(*p, 100)[50], 0.25f, 1e-3);
    e.threed_pan_level = 1;
    setWord(e.threed_flags.raw, 0x00280010);
    p = playback(e);
    p->setDistance(55);
    EXPECT_NEAR(take(*p, 100)[50], 0.125 * front, 1e-3);
}

TEST_F(Fmod, DirectionMovesTheSoundToASide) {
    FevEvent e = ev(0);
    e.category.clear();
    setWord(e.threed_flags.raw, 0x00180010);
    e.threed_pan_level = 1;
    auto at = [&](double distance, double degrees) {
        auto p = playback(e);
        p->setDistance(distance);
        p->setDirection(degrees);
        std::vector<float> out(200);
        p->render(out.data(), 100);
        return std::pair<double, double>(out[100] / 0.5, out[101] / 0.5);
    };
    auto [left, right] = at(5, 90);
    EXPECT_NEAR(left, 0, 1e-4);
    EXPECT_NEAR(right, 1, 1e-4);
    std::tie(left, right) = at(5, -90);
    EXPECT_NEAR(left, 1, 1e-4);
    EXPECT_NEAR(right, 0, 1e-4);
    // The power stays, in front, behind and between.
    for (double d : {0.0, 30.0, 135.0, 180.0}) {
        std::tie(left, right) = at(5, d);
        EXPECT_NEAR(left * left + right * right, 1, 1e-4) << d;
    }
    std::tie(left, right) = at(0, 90);  // where the listener is
    EXPECT_NEAR(left, std::sqrt(0.875), 1e-4);
    EXPECT_NEAR(right, left, 1e-6);
    e.threed_pan_level = 0.5f;
    std::tie(left, right) = at(5, 90);
    EXPECT_NEAR(left, 0.5, 1e-4);
    EXPECT_NEAR(right, 1, 1e-4);
}

TEST_F(Fmod, SpeakersAndPan) {
    auto once = [&](const FevEvent& e, double value = 0) {
        auto p = playback(e);
        if (!e.parameters.empty()) p->setParameter(0, value);
        std::vector<float> out(200);
        p->render(out.data(), 100);
        return std::pair<double, double>(out[100] / 0.5, out[101] / 0.5);
    };
    FevEvent e = event("Pan");
    e.category.clear();
    e.layers.push_back(layer());
    e.layers[0].sound_instances.push_back(instance(0, FevSoundLoopMode::ONESHOT));
    e.speaker_r = 0.5f;
    e.speaker_c = 0.4f;
    e.speaker_lr = e.speaker_ls = e.speaker_lfe = 1;
    auto [left, right] = once(e);
    EXPECT_NEAR(left, std::sqrt(1 + 0.08 + 0.25), 1e-4);
    EXPECT_NEAR(right, std::sqrt(0.25 + 0.08), 1e-4);
    // A pan effect takes their place.
    e.parameters.push_back(parameter("Side", 1, 9));
    e.layers[0].control_parameter_index = 0;
    e.layers[0].effect_envelopes.push_back(curve(0x24, 0, {{0, 0, FevCurveShape::LINEAR}, {1, 1, FevCurveShape::LINEAR}}));
    std::tie(left, right) = once(e, 0.75);
    EXPECT_NEAR(left, std::sqrt(0.75), 1e-3);
    EXPECT_NEAR(right, std::sqrt(0.25), 1e-3);
    EXPECT_TRUE(plan->notPlayed.isEmpty()) << plan->notPlayed.join("; ").toStdString();
}

TEST_F(Fmod, OcclusionMakesQuieterAndTheLastCurveCounts) {
    FevEvent e = ev(0);
    e = event("Behind");
    e.category.clear();
    e.threed_flags = {};
    setWord(e.threed_flags.raw, 0x04080010);
    e.threed_flags.mode_3d = true;
    e.parameters.push_back(parameter("(distance)", 50, 3));
    e.layers.push_back(layer(0));
    auto& l = e.layers[0];
    l.sound_instances.push_back(instance(0, FevSoundLoopMode::LOOP_AND_CUTOFF));
    const FevCurveShape straight = FevCurveShape::LINEAR;
    l.effect_envelopes.push_back(curve(0x2004, 0, {{0, 0.9f, straight}, {1, 0.9f, straight}}));
    l.effect_envelopes.push_back(curve(0x2004, 0, {{0, 0, straight}, {1, 1, straight}}));
    auto p = playback(e);
    p->setDistance(20);
    EXPECT_NEAR(take(*p, 200)[150], 0.5 * 0.6, 1e-3);
}

TEST_F(Fmod, LowpassTakesTheHighTonesAway) {
    FevEvent e = event("Dull");
    e.category.clear();
    e.event_flags = {};
    e.parameters.push_back(parameter("Open", 1, 9));
    e.layers.push_back(layer(0));
    e.layers[0].sound_instances.push_back(instance(2, FevSoundLoopMode::LOOP_AND_CUTOFF));
    auto pass = curve(0x4, 0, {{0, 0, FevCurveShape::LINEAR}, {1, 1, FevCurveShape::LINEAR}});
    pass.name = "FMOD Lowpass Simple";
    pass.enabled = 1;
    e.layers[0].effect_envelopes.push_back(pass);
    auto loud = [&](double open) {
        auto p = playback(e);
        p->setParameter(0, open);
        take(*p, 1000);
        return peak(take(*p, 4000));
    };
    const float all = loud(1);
    EXPECT_TRUE(plan->notPlayed.isEmpty()) << plan->notPlayed.join("; ").toStdString();
    EXPECT_GT(all, 0.1f);
    EXPECT_LT(loud(0.1), all / 20);
    EXPECT_GT(loud(0.8), loud(0.5));
}

// An event with one sound and effects of these values, as the editor shows them.
struct Wanted { const char* effect; std::vector<std::pair<int, double>> values; };
static FevEvent with(uint16_t definition, const std::vector<Wanted>& effects, FevSoundLoopMode mode = FevSoundLoopMode::LOOP_AND_CUTOFF) {
    FevEvent e = event("Changed");
    e.category.clear();
    e.event_flags = {};
    e.parameters.push_back(parameter("p", 1, 9));
    e.layers.push_back(layer(0));
    e.layers[0].sound_instances.push_back(instance(definition, mode));
    for (const auto& w : effects) {
        const auto& types = fev_effect_types();
        const auto& type = *std::find_if(types.begin(), types.end(), [&](const auto& t) { return t.name == std::string(w.effect); });
        auto made = fev_new_effect(type, 0);
        for (const auto& [i, x] : w.values) {
            auto& v = made[size_t(i)];
            v.points = {{0, float(type.curves[size_t(i)].stored(x, v.enabled)), FevCurveShape::LINEAR}};
        }
        fev_insert_effect(e, 0, e.layers[0].effect_envelopes.size(), made);
    }
    return e;
}

TEST_F(Fmod, EffectsWorkOnTheLayerOneAfterTheOther) {
    const auto heard = [&](const std::vector<Wanted>& effects, size_t at = 3000) {
        auto p = playback(with(0, effects));
        EXPECT_TRUE(plan->notPlayed.isEmpty()) << plan->notPlayed.join("; ").toStdString();
        return take(*p, at + 1)[at];
    };
    // The flat sample is 0.5. Distortion of 0.5 makes 3x / (1 + 2x) of it.
    EXPECT_NEAR(heard({{"FMOD Distortion", {{0, 0.5}}}}), 0.75, 1e-3);
    EXPECT_NEAR(heard({{"Volume", {{0, 0.5}}}, {"FMOD Distortion", {{0, 0.5}}}}), 0.5, 1e-3);  // volume always comes first
    EXPECT_NEAR(heard({{"FMOD Distortion", {{0, 0.5}}}, {"Volume", {{0, 0.5}}}}), 0.5, 1e-3);
    EXPECT_NEAR(heard({{"FMOD Echo", {{0, 100}, {1, 0}}}}), 1.0, 1e-3);
    EXPECT_NEAR(heard({{"FMOD Echo", {{0, 100}, {1, 0}}}}, 700), 0.5, 1e-3);
    EXPECT_NEAR(heard({{"FMOD Echo", {{0, 100}, {1, 0}}}, {"FMOD Distortion", {{0, 0.5}}}}), 1.0, 1e-3);
    EXPECT_NEAR(heard({{"FMOD Distortion", {{0, 0.5}}}, {"FMOD Echo", {{0, 100}, {1, 0}}}}), 1.5, 1e-3);
    EXPECT_NEAR(heard({{"FMOD Highpass", {{0, 500}, {1, 1}}}}), 0, 1e-3);
    // Every unit but one can be heard, and the notes say which one cannot.
    for (const auto& t : fev_effect_types()) {
        const auto e = with(0, {{t.name, {}}});
        const QStringList missing = planEvent(*doc, e)->notPlayed;
        const std::string name = t.name;
        EXPECT_EQ(missing.isEmpty(), name != "SFX Reverb" && !name.starts_with("Reverb ")) << name << ": " << missing.join("; ").toStdString();
    }
}

TEST_F(Fmod, AnEchoGoesOnAfterItsSound) {
    const std::vector<Wanted> echo{{"FMOD Echo", {{0, 1500}, {1, 0.5}}}};
    FevEvent e = with(0, echo, FevSoundLoopMode::ONESHOT);
    auto p = playback(e);  // one second of sound
    auto v = take(*p, 20000);
    EXPECT_NEAR(v[10000], 0, 1e-4);
    EXPECT_NEAR(v[12500], 0.5, 1e-3);
    setWord(e.event_flags.raw, 0x80000);
    e.event_flags.oneshot = true;
    p = playback(e);
    v = take(*p, 20000);
    EXPECT_NEAR(v[4000], 0.5, 1e-3);
    EXPECT_NEAR(v[12500], 0, 1e-4);
    EXPECT_FALSE(p->playing());
}

TEST_F(Fmod, EffectsThatPlaceASound) {
    const auto both = [&](const std::vector<Wanted>& effects) {
        auto p = playback(with(0, effects));
        std::vector<float> v(400);
        p->render(v.data(), 200);
        return std::pair{v[398] * 2.0, v[399] * 2.0};
    };
    const auto near = [](std::pair<double, double> is, double left, double right, double by = 2e-3) {
        EXPECT_NEAR(is.first, left, by);
        EXPECT_NEAR(is.second, right, by);
    };
    // As heard from FMOD.
    near(both({{"Speaker Level", {}}}), 1.323, 1.323);
    near(both({{"Speaker Level", {{0, 0.5}, {1, 0}, {2, 0}}}}), 0.5, 0.5);
    near(both({{"Speaker Level", {{0, 0}, {1, 0.5}, {2, 0}}}}), 0.3535, 0.3535);
    near(both({{"Speaker Level", {{0, 0}, {1, 0}, {2, 0.5}}}}), 0.25, 0.25);
    near(both({{"Channel Mix", {{0, 0.5}}}}), 0.5, 0.5);
    near(both({{"Channel Mix", {{0, 0.5}}}, {"Channel Mix", {{0, 0.25}}}}), 0.125, 0.125);
    near(both({{"Reverb Balance", {{0, 0.25}, {1, 0.5}}}}), 0.5, 0.5);  // the first is for the reverb
    near(both({{"Surround pan", {}}}), 0.540, 0.540);
    near(both({{"Surround pan", {{0, 1}}}}), 0, 0.790);
    near(both({{"Surround pan", {{0, 0.5}}}}), 0.387, 0.674, 6e-3);
    near(both({{"Surround pan", {{0, -1}, {1, -1}}}}), 0.5, 0);
    near(both({{"Surround pan", {{1, 1}}}}), 0.707, 0.707);
    near(both({{"Surround pan", {{0, -0.75}, {1, 1}}}}), 0.955, 0.301);
    near(both({{"Surround pan", {{0, -1}, {1, 1}}}, {"Speaker Level", {{0, 0.5}, {1, 0}, {2, 0}}}}), 0.5, 0);
    near(both({{"Surround pan", {{0, 1}}}, {"Pan", {{0, 0.25}}}}), 0.5, 0.866);  // pan takes the place of both
}

TEST_F(Fmod, OscillatorsPlayAsLongAsTheyMay) {
    FevFile f = project();
    f.sound_definitions[0].waveforms[0] = fev_new_oscillator(FevOscillatorType::SQUARE, 441);
    f.sound_definitions[2].waveforms[0] = fev_new_oscillator(FevOscillatorType::SINE, 441);
    load(f);
    const auto turns = [&](FevEvent e, uint16_t definition) {
        e.layers[0].sound_instances[0].sound_definition_index = definition;
        plan = planEvent(*doc, e);
        EXPECT_TRUE(plan->notPlayed.isEmpty());
        EXPECT_EQ(plan->sounds, 1);
        EventPlayback p(plan, lists, 44100, half());
        take(p, 44100 * 5);  // a tone does not end
        const auto v = take(p, 44100);
        EXPECT_NEAR(peak(v), 1, 1e-3);
        int up = 0;
        for (size_t i = 1; i < v.size(); ++i) up += v[i - 1] < 0 && v[i] >= 0;
        EXPECT_EQ(p.state().sounds.size(), 1);
        return up;
    };
    FevEvent e = with(0, {}, FevSoundLoopMode::ONESHOT);
    EXPECT_NEAR(turns(e, 2), 441, 1);
    EXPECT_NEAR(turns(e, 0), 220, 1);  // FMOD's squares are an octave lower
    e.pitch = 0.25f;  // an octave
    EXPECT_NEAR(turns(e, 2), 882, 1);
    e.layers[0].sound_instances[0].loop_mode = FevSoundLoopMode::LOOP_AND_CUTOFF;
    EXPECT_NEAR(turns(e, 2), 882, 1);
    e.layers[0].sound_instances[0].length = 0.5f;
    auto p = playback(e);
    p->setParameter(0, 0.9);
    take(*p, 1000);
    EXPECT_EQ(peak(take(*p, 1000)), 0);
}

TEST_F(Fmod, TimeOffsetAndSpawnIntensity) {
    // The second sample is flat too and lasts a second: 260 ms are gone.
    const auto length = [&](const FevEvent& e) {
        auto p = playback(e);
        const auto v = take(*p, 9000);
        return std::count_if(v.begin(), v.end(), [](float x) { return x != 0; });
    };
    const auto whole = length(with(0, {}, FevSoundLoopMode::ONESHOT));
    EXPECT_NEAR(double(whole - length(with(0, {{"Time offset", {{0, 0.2598}}}}, FevSoundLoopMode::ONESHOT))), 2080, 1);

    const auto spawned = [&](double event, double effect) {
        FevEvent e = with(0, {{"Spawn Intensity", {{0, effect}}}}, FevSoundLoopMode::ONESHOT);
        e.spawn_intensity = float(event);
        auto p = playback(e);
        auto s = std::make_shared<EventPlan>(*plan);
        s->layers[0].sounds[0].spawnMin = s->layers[0].sounds[0].spawnMax = 0.25;
        s->layers[0].sounds[0].spawnVoices = 100;
        EventPlayback q(s, lists, 8000, half());
        // As many flat sounds lie over each other as begin in one second.
        return take(q, 24000)[23000] * 2;
    };
    EXPECT_NEAR(spawned(1, 1), 4, 0.01);
    EXPECT_NEAR(spawned(1, 2), 8, 1.01);
    EXPECT_NEAR(spawned(0.5, 1), 2, 0.01);
    EXPECT_NEAR(spawned(2, 0.5), 4, 0.01);
    EXPECT_EQ(spawned(1, 0), 0);  // only the first one
}

TEST_F(Fmod, ParameterStartsAndCutsSounds) {
    FevEvent e = event("Two");
    e.category.clear();
    e.event_flags = {};
    e.parameters.push_back(parameter("Speed", 100, 9));
    FevLayer l = layer(0);
    l.sound_instances.push_back(instance(0, FevSoundLoopMode::LOOP_AND_CUTOFF, 0, 0.5f));
    l.sound_instances.push_back(instance(1, FevSoundLoopMode::ONESHOT, 0.6f, 0.4f));
    e.layers.push_back(l);
    auto p = playback(e);
    EXPECT_NEAR(take(*p, 9000)[8500], 0.5f, 1e-4);  // over the loop's seam
    p->setParameter(0, 55);
    take(*p, 200);
    EXPECT_EQ(peak(take(*p, 800)), 0);
    EXPECT_TRUE(p->playing());
    EXPECT_TRUE(p->state().waiting);
    p->setParameter(0, 70);
    EXPECT_NEAR(take(*p, 1000)[500], 0.5f, 1e-4);
    EXPECT_DOUBLE_EQ(p->state().parameters[0], 70);
    take(*p, 8000);
    p->setParameter(0, 55);
    take(*p, 100);
    p->setParameter(0, 70);  // the next sound of the list
    EXPECT_NEAR(take(*p, 1000)[500], 0.25f, 1e-4);
}

TEST_F(Fmod, ParameterMovesByItself) {
    FevEvent e = event("Time");
    e.category.clear();
    e.event_flags = {};
    e.parameters.push_back(parameter("Time", 2, 3, 0.5f));  // two seconds, once
    FevLayer l = layer(0);
    l.sound_instances.push_back(instance(1, FevSoundLoopMode::ONESHOT, 0.5f, 0.1f));
    e.layers.push_back(l);
    auto p = playback(e);
    EXPECT_EQ(peak(take(*p, 7800)), 0);
    EXPECT_TRUE(p->playing());
    EXPECT_NEAR(take(*p, 1000)[600], 0.5f, 1e-4);
    take(*p, 9000);
    EXPECT_FALSE(p->playing());
    // The same, but the event ends with the parameter, and its last sound.
    setWord(e.parameters[0].flags.raw, 5);
    e.parameters[0].velocity = 0.8f;
    p = playback(e);
    take(*p, 12900);
    EXPECT_TRUE(p->playing());
    take(*p, 200);
    EXPECT_FALSE(p->playing());
    // In a loop, and waiting at a sustain point.
    setWord(e.parameters[0].flags.raw, 9);
    e.parameters[0].velocity = 1;
    e.parameters[0].sustain_points = {0.25f};
    p = playback(e);
    take(*p, 8000);
    EXPECT_TRUE(p->state().sustained);
    EXPECT_NEAR(p->state().parameters[0], 0.5, 1e-6);
    p->keyOff();
    take(*p, 2600);
    EXPECT_FALSE(p->state().sustained);
    EXPECT_EQ(p->state().sounds.size(), 1);
    take(*p, 9000);
    EXPECT_TRUE(p->state().sustained);  // around once
}

TEST_F(Fmod, OneshotEventEndsWhenNothingSounds) {
    FevEvent e = event("Once");
    e.category.clear();
    e.parameters.push_back(parameter("Time", 2, 3, 0.5f));
    FevLayer l = layer(0);
    l.sound_instances.push_back(instance(0, FevSoundLoopMode::ONESHOT, 0, 0.1f));
    l.sound_instances.push_back(instance(0, FevSoundLoopMode::ONESHOT, 0.75f, 0.1f));  // after 1.5 s
    e.layers.push_back(l);
    auto p = playback(e);
    take(*p, 7900);
    EXPECT_TRUE(p->playing());
    take(*p, 300);
    EXPECT_FALSE(p->playing());
    // It waits for a sound that has its turn later.
    FevFile f = project();
    f.sound_definition_configs[0].trigger_delay_min = f.sound_definition_configs[0].trigger_delay_max = 500;
    load(f);
    p = playback(e);
    EXPECT_EQ(peak(take(*p, 3900)), 0);
    EXPECT_TRUE(p->playing());
    EXPECT_NEAR(take(*p, 1000)[500], 0.5f, 1e-4);
}

TEST_F(Fmod, SeekSpeedLeadsToAValue) {
    FevEvent e = event("Seek");
    e.category.clear();
    e.event_flags = {};
    e.parameters.push_back(parameter("Speed", 10, 9));
    e.parameters[0].seek_speed = 0.5f;
    e.layers.push_back(layer(0));
    e.layers[0].sound_instances.push_back(instance(0, FevSoundLoopMode::LOOP_AND_CUTOFF));
    auto p = playback(e);
    p->setParameter(0, 2);  // before it plays: at once
    take(*p, 100);
    EXPECT_NEAR(p->state().parameters[0], 2, 1e-6);
    p->setParameter(0, 8);
    take(*p, 4000);
    EXPECT_NEAR(p->state().parameters[0], 4.5, 0.1);
    take(*p, 8000);
    EXPECT_NEAR(p->state().parameters[0], 8, 1e-6);
}

TEST_F(Fmod, FadesHaveTheirShapes) {
    FevEvent e = event("Fades");
    e.category.clear();
    e.event_flags = {};
    e.parameters.push_back(parameter("At", 1, 9));
    e.layers.push_back(layer(0));
    e.layers[0].sound_instances.push_back(instance(0, FevSoundLoopMode::LOOP_AND_CUTOFF));
    auto& i = e.layers[0].sound_instances[0];
    i.fade_in_length = i.fade_out_length = 0.4f;
    auto level = [&](double at) {
        auto p = playback(e);
        p->setParameter(0, at);
        return take(*p, 100)[50] / 0.5;
    };
    EXPECT_NEAR(level(0.1), std::sqrt(0.25), 1e-3);  // the same power
    EXPECT_NEAR(level(0.5), 1, 1e-4);
    EXPECT_NEAR(level(0.9), std::sqrt(0.25), 1e-3);
    i.fade_in_type = 4;  // slow at first when it comes, fast at first when it goes
    i.fade_out_type = 4;
    EXPECT_GT(level(0.2), 0);
    EXPECT_GT(std::abs(level(0.2) - level(0.8)), 0.2);
}

TEST_F(Fmod, ChanceStaysInItsRange) {
    FevFile f = project();
    f.sound_definition_configs[0].volume_randomization = 0.25f;
    f.sound_definition_configs[0].pitch_randomization = 0.25f;  // an octave
    load(f);
    FevEvent e = ev(0);
    e.category.clear();
    auto p = playback(e, [] { return 0.0; });
    EXPECT_NEAR(take(*p, 100)[50], 0.125f, 1e-4);
    take(*p, 15000);
    EXPECT_TRUE(p->playing());  // half the speed
    p = playback(e, [] { return 1.0; });
    EXPECT_NEAR(take(*p, 100)[50], 0.5f, 1e-4);
    take(*p, 4000);
    EXPECT_FALSE(p->playing());
    EXPECT_TRUE(plan->approximated.isEmpty()) << plan->approximated.join("; ").toStdString();
    // As a range instead of an amount.
    auto& c = f.sound_definition_configs[0];
    c.volume_rand_method = c.pitch_rand_method = 0;
    c.volume_random_min = 0.5f;
    c.volume_random_max = 0.75f;
    c.pitch_random_min = 0;
    c.pitch_random_max = 0.25f;
    load(f);
    p = playback(e, [] { return 0.0; });
    EXPECT_NEAR(take(*p, 100)[50], 0.25f, 1e-4);
    take(*p, 7000);
    EXPECT_TRUE(p->playing());
    p = playback(e, [] { return 1.0; });
    EXPECT_NEAR(take(*p, 100)[50], 0.375f, 1e-4);
    take(*p, 4000);
    EXPECT_FALSE(p->playing());
}

TEST_F(Fmod, PlayModesAndWeights) {
    FevFile f = project();
    auto& c = f.sound_definition_configs[0];
    auto& waves = f.sound_definitions[1].waveforms;
    waves[0].weight = 0;
    FevEvent e = event("Pick");
    e.category.clear();
    e.layers.push_back(layer());
    e.layers[0].sound_instances.push_back(instance(1, FevSoundLoopMode::ONESHOT));
    auto first = [&](Random r) { return take(*playback(e, std::move(r)), 100)[50]; };
    c.play_mode = FevPlayMode::RANDOM;
    load(f);
    for (double r : {0.0, 0.5, 0.99}) EXPECT_NEAR(first([r] { return r; }), 0.25f, 1e-4);
    waves[0].weight = 100;
    c.play_mode = FevPlayMode::RANDOM_NO_REPEAT;
    load(f);
    lists->clear();
    const float a = first(half()), b = first(half());
    EXPECT_NE(a, b);
    EXPECT_EQ(a, first(half()));
    c.play_mode = FevPlayMode::SEQUENTIAL;  // goes on at the next play
    load(f);
    lists->clear();
    EXPECT_NEAR(first(half()), 0.5f, 1e-4);
    EXPECT_NEAR(first(half()), 0.25f, 1e-4);
    c.play_mode = FevPlayMode::SEQUENTIAL_EVENT_RESTART;
    load(f);
    for (int i = 0; i < 2; ++i) EXPECT_NEAR(first(half()), 0.5f, 1e-4);
    c.play_mode = FevPlayMode::SHUFFLE;
    load(f);
    lists->clear();
    EXPECT_NE(first(half()), first(half()));
}

TEST_F(Fmod, SpawnsSounds) {
    FevFile f = project();
    auto& c = f.sound_definition_configs[0];
    c.spawn_time_min = c.spawn_time_max = 250;
    c.maximum_spawned_sounds = 2;
    c.spawn_count = 3;
    load(f);
    FevEvent e = event("Many");
    e.category.clear();
    e.layers.push_back(layer());
    e.layers[0].sound_instances.push_back(instance(0, FevSoundLoopMode::ONESHOT));
    auto p = playback(e);
    const auto v = take(*p, 6000);
    EXPECT_NEAR(v[1000], 0.5f, 1e-4);
    EXPECT_NEAR(v[3000], 1.0f, 1e-4);
    EXPECT_NEAR(v[5500], 1.0f, 1e-4);  // no more than two
    take(*p, 30000);
    EXPECT_FALSE(p->playing());
}

TEST_F(Fmod, SaysWhatIsMissing) {
    FevFile f = project();
    std::get<FevWavetableParams>(f.sound_definitions[0].waveforms[0].params).bank_name = "Gone";
    f.banks[0].name = "Gone";
    f.sound_definitions[2].waveforms[0] = fev_new_programmer_sound();
    f.sound_definitions[1].waveforms.clear();
    load(f);
    auto p = playback(ev(0));
    ASSERT_EQ(plan->problems.size(), 1);
    EXPECT_TRUE(plan->problems[0].contains("Gone.fsb"));
    EXPECT_EQ(plan->sounds, 0);
    take(*p, 200);
    EXPECT_FALSE(p->playing());
    p = playback(ev(1));
    EXPECT_TRUE(plan->notPlayed.contains("Programmer sound in /Tone: the game supplies it"));
}

TEST_F(Fmod, PlayerTakesAnEvent) {
    Player player;
    auto sound = doc->banks().sound("Test_Bank", 1);
    auto p = std::make_shared<EventPlayback>(planSample(sound, false), lists, Player::rate(), half());
    player.play(p);
    for (int i = 0; i < 100 && p->playing(); ++i) { player.poll(); QThread::msleep(30); }
    EXPECT_FALSE(p->playing());
    auto loop = std::make_shared<EventPlayback>(planSample(sound, true), lists, Player::rate(), half());
    player.play(loop);
    QThread::msleep(700);
    EXPECT_TRUE(loop->playing());
    player.stop();
}

// ── a client's own files ────────────────────────────────────────────────────

TEST_F(Fmod, UsualSettingsAreNotListed) {
    FevEvent e = ev(0);
    EXPECT_FALSE(planEvent(*doc, e)->notPlayed.contains("Chance of the spawn intensity"));
    e.spawn_intensity_randomization = 0.5f;
    EXPECT_TRUE(planEvent(*doc, e)->notPlayed.contains("Chance of the spawn intensity"));
    FevEvent hum = ev(1);
    hum.layers[0].effect_envelopes.push_back(curve(0x2004, 0, {{0, 0, FevCurveShape::LINEAR}, {1, 0, FevCurveShape::LINEAR}}));
    EXPECT_EQ(planEvent(*doc, hum)->position.filter("Occlusion").size(), 0);
    hum.layers[0].effect_envelopes.back().points[1].value = 1;
    EXPECT_EQ(planEvent(*doc, hum)->position.filter("Occlusion").size(), 1);
    // On a layer without sounds it changes nothing.
    hum.layers.push_back(layer(0));
    std::swap(hum.layers[0].effect_envelopes, hum.layers[1].effect_envelopes);
    EXPECT_EQ(planEvent(*doc, hum)->position.filter("Occlusion").size(), 0);
}

TEST_F(Fmod, PositionIsListedOnlyWhereItIsAudible) {
    auto lines = [&](const FevEvent& e, const char* word) { return planEvent(*doc, e)->position.filter(word).size(); };
    EXPECT_TRUE(planEvent(*doc, ev(0))->position.isEmpty());  // 2D
    FevEvent e = ev(1);
    e.threed_pan_level = 1;
    e.threed_doppler_factor = 1;
    EXPECT_EQ(lines(e, "Doppler"), 1);
    EXPECT_TRUE(planEvent(*doc, e)->notPlayed.filter("3D").isEmpty());
    e.threed_doppler_factor = 0;
    EXPECT_EQ(lines(e, "Doppler"), 0);
    e.threed_doppler_factor = 1;
    e.threed_speaker_spread = 90;
    EXPECT_EQ(lines(e, "spread"), 1);
    // With a pan level of 0 all along it is a 2D sound.
    e.layers[0].effect_envelopes.push_back(curve(0x404, 0, {{0, 1, FevCurveShape::LINEAR}}));
    EXPECT_EQ(lines(e, "spread"), 1);
    e.layers[0].effect_envelopes.back().points[0].value = 0;
    EXPECT_EQ(lines(e, "spread"), 0);
    EXPECT_EQ(lines(e, "Doppler"), 0);
    // Occlusion that begins where the sound has ended is not heard.
    e.layers[0].sound_instances[0].length = 0.5f;
    e.layers[0].effect_envelopes.push_back(curve(0x2004, 0, {{0, 0, FevCurveShape::LINEAR}, {0.6f, 0, FevCurveShape::LINEAR}, {1, 1, FevCurveShape::LINEAR}}));
    EXPECT_EQ(lines(e, "Occlusion"), 0);
    e.layers[0].sound_instances[0].length = 0.8f;
    EXPECT_EQ(lines(e, "Occlusion"), 1);
}

TEST_F(Fmod, SaysWhereTheFirstSoundStarts) {
    FevEvent e = ev(1);
    EXPECT_EQ(planEvent(*doc, e)->nearest, 0);
    e.layers[0].sound_instances[0].start_position = 0.2f;
    e.layers[0].sound_instances[0].length = 0.5f;
    EXPECT_NEAR(planEvent(*doc, e)->nearest, 10, 1e-3);  // of 50
}

TEST_F(Fmod, LookingDecodesNothingAndSaysTheSame) {
    for (size_t i = 0; i < 2; ++i) {
        const auto look = planEvent(*doc, ev(i), Sounds::Look), play = planEvent(*doc, ev(i));
        EXPECT_EQ(look->notPlayed, play->notPlayed);
        EXPECT_EQ(look->approximated, play->approximated);
        EXPECT_EQ(look->sounds, play->sounds);
        EXPECT_FALSE(look->layers[0].sounds[0].choices[0].sound);
    }
}

namespace {

QString value(const Property& p, const QString& name) {
    if (p.name == name) return p.value;
    for (const auto& c : p.children)
        if (const QString v = value(c, name); !v.isNull()) return v;
    return {};
}

class FmodWindow : public Fmod {
protected:
    void SetUp() override {
        qputenv("LU_AUDIO_OUTPUT", "none");
        Fmod::SetUp();
        w = std::make_unique<MainWindow>();
        w->showError = [this](const QString& t) { errors << t; };
        w->show();
        w->open(dir.filePath("Test.fev"));
        ASSERT_TRUE(dynamic_cast<FmodView*>(w->view()));
    }
    QTreeWidget* tree() { return static_cast<FmodView*>(w->view())->tree(); }
    template <class T> T* find(const char* name) { return w->view()->findChild<T*>(name); }
    // The first entry with this name under a top entry.
    QTreeWidgetItem* item(const QString& top, const QString& name) {
        std::function<QTreeWidgetItem*(QTreeWidgetItem*)> look = [&](QTreeWidgetItem* at) -> QTreeWidgetItem* {
            if (at->text(0) == name) return at;
            for (int i = 0; i < at->childCount(); ++i)
                if (auto* f = look(at->child(i))) return f;
            return nullptr;
        };
        for (int i = 0; i < tree()->topLevelItemCount(); ++i)
            if (tree()->topLevelItem(i)->text(0).startsWith(top)) return look(tree()->topLevelItem(i));
        return nullptr;
    }
    // The text of the first setting with this name.
    QString setting(const QString& name) {
        const auto found = find<QTreeWidget>("Properties")->findItems(name, Qt::MatchExactly | Qt::MatchRecursive);
        return found.isEmpty() ? QString() : found[0]->text(1);
    }
    bool wait(const std::function<bool()>& done) {
        for (int i = 0; i < 500 && !done(); ++i) { QThread::msleep(10); QApplication::processEvents(); }
        return done();
    }
    std::unique_ptr<MainWindow> w;
    QStringList errors;
};

} // namespace

TEST_F(Fmod, SettingsHaveDesignersUnits) {
    FevFile f = project();
    auto& e = f.event_groups[0].subgroups[0].events[0];
    e.volume = 0.5f;
    e.pitch = 0.25f;
    const auto tree = lu::assets::fmod_tree(f);
    std::function<const lu::assets::FmodNode*(const lu::assets::FmodNode&, const std::string&)> look =
        [&](const lu::assets::FmodNode& n, const std::string& name) -> const lu::assets::FmodNode* {
        if (n.name == name) return &n;
        for (const auto& c : n.children)
            if (const auto* r = look(c, name)) return r;
        return nullptr;
    };
    const auto* node = look(tree, "Bang");
    ASSERT_TRUE(node);
    const Property p = describe(*node);
    EXPECT_TRUE(value(p, "Volume").startsWith("-6.0206 dB")) << value(p, "Volume").toStdString();
    EXPECT_TRUE(value(p, "Pitch").contains("1 oct")) << value(p, "Pitch").toStdString();
}

TEST_F(FmodWindow, ShowsTheProject) {
    EXPECT_TRUE(item("Events", "Bang"));
    EXPECT_TRUE(item("Events", "Hum"));
    EXPECT_TRUE(item("Sound definitions", "Flat"));
    EXPECT_TRUE(item("Sound definitions", "Quiet.wav"));
    EXPECT_TRUE(item("Categories", "SFX"));
    EXPECT_TRUE(item("Banks", "Test_Bank (3)"));
    tree()->setCurrentItem(item("Banks", "Quiet"));
    EXPECT_EQ(setting("Length"), "0.50 s");
    EXPECT_EQ(setting("Frequency"), "8000 Hz");
    tree()->setCurrentItem(item("Events", "Bang"));
    EXPECT_FALSE(setting("Volume").isEmpty());
}

TEST_F(FmodWindow, Searches) {
    find<QLineEdit>("Search project")->setText("hum");
    EXPECT_FALSE(item("Events", "Hum")->isHidden());
    EXPECT_FALSE(item("Events", "Effects")->isHidden());
    EXPECT_TRUE(item("Events", "Bang")->isHidden());
    EXPECT_TRUE(item("Banks", "Test_Bank (3)")->isHidden());
    find<QLineEdit>("Search project")->clear();
    EXPECT_FALSE(item("Events", "Bang")->isHidden());
}

TEST_F(FmodWindow, SaysWhatIsNotPlayed) {
    FevFile f = project();
    f.event_groups[0].subgroups[0].events[1].layers[0].effect_envelopes[1].name = "SFX Reverb";
    put(dir.filePath("Echo.fev"), fev(f));
    w->open(dir.filePath("Echo.fev"));
    tree()->setCurrentItem(item("Events", "Hum"));
    const QString notes = find<QLabel>("Notes")->text();
    EXPECT_TRUE(notes.contains("Not played"));
    EXPECT_FALSE(notes.contains("Position in the world"));  // its pan level and Doppler are 0
    EXPECT_TRUE(notes.contains("SFX Reverb")) << notes.toStdString();
}

TEST_F(FmodWindow, PlaysAnEventAndASample) {
    auto* play = find<QPushButton>("Play");
    tree()->setCurrentItem(item("Events", "Hum"));
    ASSERT_TRUE(find<QSlider>("Distance"));
    play->click();
    EXPECT_TRUE(wait([&] { return find<QLabel>("State")->text().contains("Tone"); })) << find<QLabel>("State")->text().toStdString();
    find<QSlider>("Distance")->setValue(500);
    ASSERT_TRUE(find<QSlider>("Direction"));
    EXPECT_EQ(find<QSlider>("Direction")->value(), 500);  // in front
    find<QSlider>("Direction")->setValue(750);
    EXPECT_EQ(play->text(), "Stop");
    play->click();
    EXPECT_EQ(play->text(), "Stop now");  // it fades out
    EXPECT_TRUE(wait([&] { return play->text() == "Play"; }));
    tree()->setCurrentItem(item("Banks", "Quiet"));
    EXPECT_FALSE(find<QCheckBox>("Loop")->isHidden());
    play->click();
    EXPECT_EQ(play->text(), "Stop");
    EXPECT_TRUE(wait([&] { return play->text() == "Play"; }));  // ends by itself
    EXPECT_TRUE(errors.isEmpty());
}

TEST_F(FmodWindow, MissingBankIsShown) {
    ASSERT_TRUE(QFile::remove(dir.filePath("test_bank.fsb")));
    w = std::make_unique<MainWindow>();
    w->showError = [this](const QString& t) { errors << t; };
    w->show();
    w->open(dir.filePath("Test.fev"));
    EXPECT_TRUE(item("Banks", "Missing: Test_Bank"));
    tree()->setCurrentItem(item("Events", "Bang"));
    EXPECT_TRUE(find<QLabel>("Notes")->text().contains("Missing"));
    EXPECT_FALSE(find<QPushButton>("Play")->isEnabled());
}

TEST_F(FmodWindow, ListsAFolderOfProjects) {
    w = std::make_unique<MainWindow>();
    w->show();
    w->open(dir.path());
    ASSERT_EQ(w->list()->tree()->topLevelItemCount(), 1);
    EXPECT_TRUE(w->list()->tree()->topLevelItem(0)->text(0).contains("Test.fev"));
    w->list()->tree()->setCurrentItem(w->list()->tree()->topLevelItem(0));
    EXPECT_TRUE(dynamic_cast<FmodView*>(w->view()));
}

namespace {

// The files of this part. The largest go round first, so that the parts take about as long.
QStringList clientFiles(const char* pattern) {
    const QString root = qEnvironmentVariable("LU_FMOD_DIR");
    QList<QPair<qint64, QString>> all;
    QDirIterator it(root, {pattern}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString f = it.next();
        all.append({-QFileInfo(f).size(), f});
    }
    std::sort(all.begin(), all.end());
    const QStringList part = qEnvironmentVariable("LU_FMOD_PART", "1/1").split('/');
    QStringList mine;
    for (qsizetype i = 0; i < all.size(); ++i)
        if (i % part.value(1).toInt() == part[0].toInt() - 1) mine << all[i].second;
    return mine;
}

} // namespace

TEST(RealFmod, EverySampleDecodes) {
    if (!qEnvironmentVariableIsSet("LU_FMOD_DIR")) GTEST_SKIP() << "LU_FMOD_DIR is not set";
    int banks = 0, samples = 0, silent = 0, failed = 0;
    for (const QString& path : clientFiles("*.fsb")) {
        FsbBanks set(QFileInfo(path).absolutePath());
        const std::string name = QFileInfo(path).completeBaseName().toStdString();
        ++banks;
        try {
            const auto count = set.header(name).samples.size();
            for (uint32_t i = 0; i < count; ++i) {
                ++samples;
                try {
                    const auto s = set.sound(name, i);
                    float most = 0;
                    for (float v : s->pcm->samples) {
                        ASSERT_TRUE(std::isfinite(v));
                        most = std::max(most, std::abs(v));
                    }
                    if (most == 0) { ++silent; printf("  silent: %s %u %s\n", name.c_str(), i, qPrintable(s->name)); }
                } catch (const std::exception& e) {
                    ++failed;
                    printf("  failed: %s %u: %s\n", name.c_str(), i, e.what());
                }
            }
        } catch (const std::exception& e) {
            ++failed;
            printf("  failed: %s: %s\n", name.c_str(), e.what());
        }
    }
    printf("  SAMPLES banks %d samples %d silent %d failed %d\n", banks, samples, silent, failed);
    EXPECT_EQ(failed, 0);
}

TEST(RealFmod, EveryEventPlays) {
    if (!qEnvironmentVariableIsSet("LU_FMOD_DIR")) GTEST_SKIP() << "LU_FMOD_DIR is not set";
    QFile log(qEnvironmentVariable("LU_FMOD_LOG"));
    if (!log.fileName().isEmpty()) { ASSERT_TRUE(log.open(QIODevice::WriteOnly)); }
    int files = 0, events = 0, exact = 0, approximated = 0, parts = 0, silent = 0, empty = 0, broken = 0, segments = 0, noFile = 0, again = 0, silentSegments = 0, position = 0, farther = 0, byPlace = 0;
    std::map<std::string, int> reasons, kinds;
    std::mt19937 engine(1);
    const Random random = [&] { return std::uniform_real_distribution<double>(0, 1)(engine); };
    for (const QString& path : clientFiles("*.fev")) {
        ++files;
        auto doc = FmodDocument::open(path);
        EXPECT_EQ(doc->bytes(), readFile(path)) << path.toStdString();
        auto lists = std::make_shared<PlayLists>();
        std::vector<float> buffer(2 * 4800);
        // True once something is heard; nothing may be off the scale or endless.
        auto run = [&](EventPlayback& p, int blocks) {
            bool heard = false;
            for (int i = 0; i < blocks && p.playing(); ++i) {
                p.render(buffer.data(), 4800);
                for (float v : buffer) {
                    if (!std::isfinite(v) || std::abs(v) > 64) { ADD_FAILURE() << "bad number"; return heard; }
                    heard |= std::abs(v) > 1e-5f;
                }
            }
            return heard;
        };
        std::function<void(const FevEventGroup&, const QString&)> walk = [&](const FevEventGroup& g, const QString& at) {
            const QString here = at + "/" + QString::fromStdString(g.name);
            for (const auto& s : g.subgroups) walk(s, here);
            for (const auto& e : g.events) {
                ++events;
                SCOPED_TRACE((here + "/" + QString::fromStdString(e.name)).toStdString());
                const auto plan = planEvent(*doc, e);
                // Why nothing may be heard: a volume of 0, silent samples, or "don't play" picked by chance.
                bool loud = false, chance = false;
                for (const auto& l : plan->layers)
                    for (const auto& x : l.sounds)
                        for (const auto& c : x.choices) {
                            chance |= !c.sound && c.weight > 0;
                            if (c.sound && !loud) loud = std::any_of(c.sound->pcm->samples.begin(), c.sound->pcm->samples.end(), [](float v) { return std::abs(v) > 1e-4f; });
                        }
                bool heard = false, placed = false;
                int goes = 0;
                while (!heard && goes < (chance && loud && plan->volume > 0 ? 200 : 1)) {
                    ++goes;
                    EventPlayback p(plan, lists, 48000, random);
                    heard |= run(p, 30);
                    // A sound may sit further along the distance, or start with seconds of silence.
                    for (int step = 1; step <= 20 && !heard && loud && plan->farthest > 0; ++step) {
                        p.setDistance(plan->farthest * step / 20);
                        heard |= run(p, 15);
                    }
                    if (!heard && loud && !chance && plan->volume > 0) heard |= run(p, 300);
                    // Then as someone would try it: up close, where occlusion takes nothing away,
                    // every parameter from end to end.
                    p.setDistance(0);
                    for (int step = 0; step <= 10 && p.playing(); ++step) {
                        for (size_t i = 0; i < plan->parameters.size(); ++i) {
                            const auto& q = plan->parameters[i];
                            if (!q.distance) p.setParameter(int(i), q.minimum + (q.maximum - q.minimum) * step / 10);
                        }
                        p.keyOff();
                        heard |= run(p, 3);
                    }
                    p.setDistance(plan->farthest);
                    run(p, 2);
                    if (p.playing()) p.stop();
                    run(p, int(plan->fadeOut * 10) + 3);
                    EXPECT_FALSE(p.playing());
                }
                // Some sounds need a distance and a parameter at once, and a oneshot event ends if
                // nothing is there when it starts: start it under each sound and move the rest.
                for (const auto& l : plan->layers) {
                    if (heard || !loud || plan->volume <= 0 || l.parameter < 0 || !plan->parameters[size_t(l.parameter)].distance) continue;
                    const auto& d = plan->parameters[size_t(l.parameter)];
                    for (const auto& s : l.sounds)
                        for (int go = 0; go < (chance ? 200 : 1) && !heard; ++go) {
                            EventPlayback p(plan, lists, 48000, random);
                            p.setDistance(d.minimum + (s.from + s.to) / 2 * (d.maximum - d.minimum));
                            for (size_t i = 0; i < plan->parameters.size(); ++i)
                                if (!plan->parameters[i].distance && plan->parameters[i].velocity == 0) p.setParameter(int(i), plan->parameters[i].maximum);
                            heard |= run(p, 100);
                            placed |= heard;
                        }
                }
                byPlace += placed;
                if (goes > 1) ++again;
                if (!plan->position.isEmpty()) ++position;
                // Layers may each have a line of the same kind: count events.
                std::set<std::string> of;
                for (const QString& line : plan->position) of.insert(line.section(':', 0, 0).toStdString());
                for (const auto& kind : of) ++kinds[kind];
                if (plan->nearest > 0) ++farther;
                int sounds = 0;
                for (const auto& l : plan->layers) sounds += int(l.sounds.size());
                const char* why = plan->volume == 0 ? "volume 0" : !loud ? "silent samples" : "unexplained";
                if (sounds && !heard && plan->problems.isEmpty()) { ++reasons[why]; EXPECT_STRNE(why, "unexplained"); }
                const char* what = !plan->problems.isEmpty() ? "broken" : !sounds ? "empty" : !heard ? "silent"
                                   : !plan->notPlayed.isEmpty() ? "parts not played" : !plan->approximated.isEmpty() ? "approximated" : "exact";
                ++(!plan->problems.isEmpty() ? broken : !sounds ? empty : !heard ? silent
                   : !plan->notPlayed.isEmpty() ? parts : !plan->approximated.isEmpty() ? approximated : exact);
                if (log.isOpen())
                    log.write((QString(what) + "\t" + QFileInfo(path).fileName() + here + "/" + plan->name + "\t" + plan->problems.join(" | ") +
                               "\t" + plan->notPlayed.join(" | ") + "\t" + plan->approximated.join(" | ") + "\t" + (heard || !sounds ? "" : why) + "\t" + plan->position.join(" | ") + "\n").toUtf8());
            }
        };
        for (const auto& g : doc->fev().event_groups) walk(g, "");
        for (const auto& s : doc->music().segments) {
            ++segments;
            if (s.samples.empty()) ++noFile;
            for (const auto& f : s.samples) {
                try {
                    const auto sound = doc->banks().sound(f.bank_name, f.index);
                    const auto& all = sound->pcm->samples;
                    const bool loud = std::any_of(all.begin(), all.end(), [](float v) { return std::abs(v) > 1e-4f; });
                    silentSegments += !loud;
                    EventPlayback p(planSample(sound, false), lists, 48000, random);
                    const bool heard = run(p, 100000);
                    EXPECT_TRUE(heard || !loud);
                    EXPECT_FALSE(p.playing());
                } catch (const std::exception& e) {
                    ADD_FAILURE() << "segment " << s.sgmd.segment_id << ": " << e.what();
                }
            }
        }
    }
    printf("  EVENTS files %d events %d exact %d approximated %d parts-not-played %d silent %d empty %d broken %d; segments %d without-file %d silent-files %d; played again for chance %d\n",
           files, events, exact, approximated, parts, silent, empty, broken, segments, noFile, silentSegments, again);
    printf("  POSITION events %d; silent up close %d, heard only at the right distance %d\n", position, farther, byPlace);
    for (const auto& [what, n] : kinds) printf("  POSITION %s: %d\n", what.c_str(), n);
    for (const auto& [why, n] : reasons) printf("  SILENT %s: %d\n", why.c_str(), n);
    EXPECT_GT(files, 0);
}
